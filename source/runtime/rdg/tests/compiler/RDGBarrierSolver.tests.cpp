// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "compiler/RDGBarrierSolver.hpp"   // IWYU pragma: keep
#include "builder/RDGBuilder.hpp"
#include "commands/CommandListExecutor.hpp"
#include "core/Resource.hpp"
#include "core/ResourceDeletionQueue.hpp"
#include "device/DynamicRHI.hpp"
#include "device/RHIModuleDiscovery.hpp"
#include "memory/allocators/LinearAllocator.hpp"
#include "modules/ModuleManager.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "resources/RDGResourcePool.hpp"
#include "resources/TextureCreateDesc.hpp"
#include <gtest/gtest.h>

namespace gp::rdg::tests
{

namespace
{

using rhi::command::RenderTargetLoadAction;
using rhi::command::RenderTargetStoreAction;
using rhi::sync::ResourceAccess;
using rhi::sync::SubresourceRange;
using rhi::sync::TransitionInfo;

struct EmptyPassData
{};

const auto kNoopExecute = [](const RDGPassExecutionContext&, const EmptyPassData&) -> void
{
};

[[nodiscard]] rhi::resource::TextureDesc makeTextureDesc(const gp::UInt8 numMips = 1u) noexcept
{
    rhi::resource::TextureDesc desc =
        rhi::resource::TextureCreateDesc::create2D("Texture", 64, 64, rhi::PixelFormat::R8G8B8A8_UNorm)
            .setFlags(
                rhi::resource::TextureCreateFlags::RenderTargetable |
                rhi::resource::TextureCreateFlags::ShaderResource | rhi::resource::TextureCreateFlags::UAV
            );
    desc.numMips = numMips;
    return desc;
}

[[nodiscard]] rhi::resource::BufferCreateDesc makeBufferCreateDesc(const gp::StringView debugName) noexcept
{
    return rhi::resource::BufferCreateDesc::create(
        debugName,
        4096u,
        16u,
        rhi::resource::BufferUsageFlags::StructuredBuffer | rhi::resource::BufferUsageFlags::ShaderResource |
            rhi::resource::BufferUsageFlags::UnorderedAccess
    );
}

[[nodiscard]] rhi::view::ViewDesc makeTextureSRVDesc() noexcept
{
    return rhi::view::ViewDesc::createTextureSRV()
        .setDimension(rhi::resource::TextureDimension::Texture2D)
        .asViewDesc();
}

[[nodiscard]] rhi::view::ViewDesc makeTextureUAVDesc() noexcept
{
    return rhi::view::ViewDesc::createTextureUAV()
        .setDimension(rhi::resource::TextureDimension::Texture2D)
        .asViewDesc();
}

/// @brief Asserts the RDG contract that a compiled barrier never names an `Unknown` state.
void expectNoUnknown(const gp::ConstVectorView<TransitionInfo> infos) noexcept
{
    for (const TransitionInfo& info: infos)
    {
        EXPECT_NE(info.accessBefore, ResourceAccess::Unknown);
        EXPECT_NE(info.accessAfter, ResourceAccess::Unknown);
    }
}

class RDGBarrierSolverTest : public ::testing::Test
{
protected:
    gp::modules::ModuleManager m_moduleManager{};
    gp::USize m_baselineTrackedResources{ 0u };
    alignas(64) gp::Byte m_arenaStorage[256 * 1024]{};
    gp::memory::LinearAllocator m_arena{ m_arenaStorage, sizeof(m_arenaStorage), "RDGBarrierSolverTest" };
    RDGResourcePool m_pool;
    RDGBuilder m_builder;

    virtual void SetUp() override
    {
        if (rhi::hasValidDynamicRHI())
        {
            rhi::rhiExit();
        }
        ASSERT_TRUE(rhi::initNullRHI(m_moduleManager));

        rhi::resource::ResourceDeletionQueue::flushPendingDeletes(true);
#if GP_RHI_ENABLE_RESOURCE_INFO
        rhi::resource::Resource::startTrackingAllResources();
        m_baselineTrackedResources = rhi::resource::Resource::getTrackedResourceCount();
#endif
        m_pool.beginFrame(0ULL);
        m_builder.beginGraph(m_arena, 0ULL);
    }

    virtual void TearDown() override
    {
        // Ending the graph retires unexecuted transitions and drops view references before the pool is emptied.
        m_builder.endGraph();
        static_cast<void>(m_pool.endFrame());
        m_pool.shutdown();
        rhi::resource::ResourceDeletionQueue::flushPendingDeletes(true);
#if GP_RHI_ENABLE_RESOURCE_INFO
        EXPECT_EQ(rhi::resource::Resource::getTrackedResourceCount(), m_baselineTrackedResources);
        rhi::resource::Resource::stopTrackingAllResources();
#endif
        if (rhi::hasValidDynamicRHI())
        {
            rhi::rhiExit();
        }
    }

    /// @brief Adds a pass whose setup is `setupFn(RDGPassBuilder&)`.
    template <typename InSetupFn>
    RDGPassHandle addPass(const gp::Name name, const RDGPassFlags flags, InSetupFn setupFn) noexcept
    {
        return m_builder.addPass<EmptyPassData>(
            name,
            flags,
            [setupFn](RDGPassBuilder& builder, EmptyPassData&) -> void
        {
            setupFn(builder);
        },
            kNoopExecute
        );
    }

    [[nodiscard]] RDGCompileResult compileFull() noexcept
    {
        return m_builder.compile(m_pool, rhi::command::getImmediateCommandList());
    }

    [[nodiscard]] const RDGPassNode& node(const RDGPassHandle pass) const noexcept
    {
        const RDGPassNode* const result = m_builder.getPassNode(pass);
        EXPECT_NE(result, nullptr);
        return *result;
    }

    [[nodiscard]] rhi::resource::Texture* physical(const RDGTextureHandle texture) const noexcept
    {
        return m_builder.getTextureNode(texture)->physicalTexture;
    }
};

}   // namespace

TEST_F(RDGBarrierSolverTest, ReadAfterWriteEmitsExactAccessTransitions)
{
    const RDGTextureHandle t0 = m_builder.createTexture("T0", makeTextureDesc());
    const RDGPassHandle writer = addPass(
        "Writer",
        RDGPassFlags::Compute,
        [t0](RDGPassBuilder& builder) -> void
    {
        EXPECT_TRUE(builder.writeTexture(t0, ResourceAccess::UAVCompute));
    }
    );
    const RDGPassHandle reader = addPass(
        "Reader",
        RDGPassFlags::Compute | RDGPassFlags::NeverCull,
        [t0](RDGPassBuilder& builder) -> void
    {
        EXPECT_TRUE(builder.readTexture(t0, ResourceAccess::SRVCompute));
    }
    );

    const RDGCompileResult result = compileFull();
    ASSERT_EQ(result.status, RDGCompileStatus::Success);
    EXPECT_EQ(result.transitionCount, 2u);

    rhi::resource::Texture* const texture = physical(t0);
    ASSERT_NE(texture, nullptr);
    const ResourceAccess pooledInitial = m_builder.getTextureNode(t0)->initialAccess;
    EXPECT_NE(pooledInitial, ResourceAccess::Unknown);

    const RDGPassNode& writerNode = node(writer);
    ASSERT_EQ(writerNode.prologueTransitionInfos.size(), 1u);
    EXPECT_NE(writerNode.prologueTransition, nullptr);
    EXPECT_EQ(writerNode.prologueTransitionInfos[0].texture, texture);
    EXPECT_EQ(writerNode.prologueTransitionInfos[0].accessBefore, pooledInitial);
    EXPECT_EQ(writerNode.prologueTransitionInfos[0].accessAfter, ResourceAccess::UAVCompute);

    const RDGPassNode& readerNode = node(reader);
    ASSERT_EQ(readerNode.prologueTransitionInfos.size(), 1u);
    EXPECT_EQ(readerNode.prologueTransitionInfos[0].accessBefore, ResourceAccess::UAVCompute);
    EXPECT_EQ(readerNode.prologueTransitionInfos[0].accessAfter, ResourceAccess::SRVCompute);

    expectNoUnknown(writerNode.prologueTransitionInfos);
    expectNoUnknown(readerNode.prologueTransitionInfos);
    EXPECT_EQ(m_builder.getCompiledGraph().epilogueTransition, nullptr);
}

TEST_F(RDGBarrierSolverTest, ConsecutiveReadsCoalesceIntoOneBarrier)
{
    const RDGTextureHandle t0 = m_builder.createTexture("T0", makeTextureDesc());
    const RDGPassFlags liveCompute = RDGPassFlags::Compute | RDGPassFlags::NeverCull;
    static_cast<void>(addPass(
        "Write0",
        RDGPassFlags::Compute,
        [t0](RDGPassBuilder& builder) -> void
    {
        EXPECT_TRUE(builder.writeTexture(t0));
    }
    ));
    const RDGPassHandle pixelRead = addPass(
        "PixelRead",
        liveCompute,
        [t0](RDGPassBuilder& builder) -> void
    {
        EXPECT_TRUE(builder.readTexture(t0, ResourceAccess::SRVGraphicsPixel));
    }
    );
    const RDGPassHandle computeRead0 = addPass(
        "ComputeRead0",
        liveCompute,
        [t0](RDGPassBuilder& builder) -> void
    {
        EXPECT_TRUE(builder.readTexture(t0, ResourceAccess::SRVCompute));
    }
    );
    const RDGPassHandle computeRead1 = addPass(
        "ComputeRead1",
        liveCompute,
        [t0](RDGPassBuilder& builder) -> void
    {
        EXPECT_TRUE(builder.readTexture(t0, ResourceAccess::SRVCompute));
    }
    );
    const RDGPassHandle rewrite = addPass(
        "Rewrite",
        liveCompute,
        [t0](RDGPassBuilder& builder) -> void
    {
        EXPECT_TRUE(builder.writeTexture(t0));
    }
    );
    const RDGPassHandle lateRead = addPass(
        "LateRead",
        liveCompute,
        [t0](RDGPassBuilder& builder) -> void
    {
        EXPECT_TRUE(builder.readTexture(t0, ResourceAccess::SRVCompute));
    }
    );

    ASSERT_EQ(compileFull().status, RDGCompileStatus::Success);

    // The first reader transitions once to the union of the whole read run; later readers need nothing.
    const ResourceAccess readUnion = ResourceAccess::SRVGraphicsPixel | ResourceAccess::SRVCompute;
    ASSERT_EQ(node(pixelRead).prologueTransitionInfos.size(), 1u);
    EXPECT_EQ(node(pixelRead).prologueTransitionInfos[0].accessBefore, ResourceAccess::UAVCompute);
    EXPECT_EQ(node(pixelRead).prologueTransitionInfos[0].accessAfter, readUnion);
    EXPECT_EQ(node(computeRead0).prologueTransition, nullptr);
    EXPECT_TRUE(node(computeRead0).prologueTransitionInfos.isEmpty());
    EXPECT_EQ(node(computeRead1).prologueTransition, nullptr);

    // A write ends the run; the next read starts a fresh one.
    ASSERT_EQ(node(rewrite).prologueTransitionInfos.size(), 1u);
    EXPECT_EQ(node(rewrite).prologueTransitionInfos[0].accessBefore, readUnion);
    EXPECT_EQ(node(rewrite).prologueTransitionInfos[0].accessAfter, ResourceAccess::UAVCompute);
    ASSERT_EQ(node(lateRead).prologueTransitionInfos.size(), 1u);
    EXPECT_EQ(node(lateRead).prologueTransitionInfos[0].accessAfter, ResourceAccess::SRVCompute);
}

TEST_F(RDGBarrierSolverTest, NonShaderReadsAreNotCoalesced)
{
    const RDGTextureHandle t0 = m_builder.createTexture("T0", makeTextureDesc());
    const RDGPassFlags liveCompute = RDGPassFlags::Compute | RDGPassFlags::NeverCull;
    static_cast<void>(addPass(
        "Write",
        RDGPassFlags::Compute,
        [t0](RDGPassBuilder& builder) -> void
    {
        EXPECT_TRUE(builder.writeTexture(t0));
    }
    ));
    const RDGPassHandle shaderRead = addPass(
        "ShaderRead",
        liveCompute,
        [t0](RDGPassBuilder& builder) -> void
    {
        EXPECT_TRUE(builder.readTexture(t0, ResourceAccess::SRVCompute));
    }
    );
    const RDGPassHandle copyRead = addPass(
        "CopyRead",
        liveCompute,
        [t0](RDGPassBuilder& builder) -> void
    {
        EXPECT_TRUE(builder.readTexture(t0, ResourceAccess::CopySrc));
    }
    );

    ASSERT_EQ(compileFull().status, RDGCompileStatus::Success);

    // Copy reads need their own layout on explicit APIs, so the shader read must not absorb them.
    ASSERT_EQ(node(shaderRead).prologueTransitionInfos.size(), 1u);
    EXPECT_EQ(node(shaderRead).prologueTransitionInfos[0].accessAfter, ResourceAccess::SRVCompute);
    ASSERT_EQ(node(copyRead).prologueTransitionInfos.size(), 1u);
    EXPECT_EQ(node(copyRead).prologueTransitionInfos[0].accessBefore, ResourceAccess::SRVCompute);
    EXPECT_EQ(node(copyRead).prologueTransitionInfos[0].accessAfter, ResourceAccess::CopySrc);
}

TEST_F(RDGBarrierSolverTest, ExternalAndExtractedResourcesReachFinalStates)
{
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    RDGPooledTextureHandle backbufferLease{};
    rhi::resource::Texture* const backbuffer = m_pool.acquireTexture(
        cmdList,
        rhi::resource::TextureCreateDesc(makeTextureDesc(), ResourceAccess::Present, "Backbuffer"),
        backbufferLease
    );
    ASSERT_NE(backbuffer, nullptr);

    const RDGTextureHandle backbufferHandle =
        m_builder.importExternalTexture("Backbuffer", backbuffer, ResourceAccess::Present, ResourceAccess::Present);
    const RDGBufferHandle history = m_builder.createBuffer("History", makeBufferCreateDesc("History"));
    RDGPooledBufferHandle historyLease{};
    m_builder.queueBufferExtraction(history, &historyLease, ResourceAccess::SRVGraphics);

    const RDGPassHandle draw = addPass(
        "Draw",
        RDGPassFlags::Raster,
        [backbufferHandle, history](RDGPassBuilder& builder) -> void
    {
        EXPECT_TRUE(builder.writeRenderTarget(
            0u, backbufferHandle, RenderTargetLoadAction::Clear, RenderTargetStoreAction::Store
        ));
        EXPECT_TRUE(builder.writeBuffer(history, ResourceAccess::UAVGraphics));
    }
    );

    ASSERT_EQ(compileFull().status, RDGCompileStatus::Success);

    const RDGPassNode& drawNode = node(draw);
    EXPECT_EQ(drawNode.renderPassInfo.colorRenderTargets[0].renderTarget, backbuffer);
    rhi::resource::Buffer* const historyBuffer = m_builder.getBufferNode(history)->physicalBuffer;
    ASSERT_NE(historyBuffer, nullptr);

    bool sawBackbuffer = false;
    for (const TransitionInfo& info: drawNode.prologueTransitionInfos)
    {
        if (info.type == rhi::sync::TransitionResourceType::Texture)
        {
            sawBackbuffer = true;
            EXPECT_EQ(info.texture, backbuffer);
            EXPECT_EQ(info.accessBefore, ResourceAccess::Present);
            EXPECT_EQ(info.accessAfter, ResourceAccess::RTV);
        }
    }
    EXPECT_TRUE(sawBackbuffer);
    expectNoUnknown(drawNode.prologueTransitionInfos);

    const RDGCompiledGraph& graph = m_builder.getCompiledGraph();
    EXPECT_NE(graph.epilogueTransition, nullptr);
    ASSERT_EQ(graph.epilogueTransitionInfos.size(), 2u);
    for (const TransitionInfo& info: graph.epilogueTransitionInfos)
    {
        if (info.type == rhi::sync::TransitionResourceType::Texture)
        {
            EXPECT_EQ(info.texture, backbuffer);
            EXPECT_EQ(info.accessBefore, ResourceAccess::RTV);
            EXPECT_EQ(info.accessAfter, ResourceAccess::Present);
        }
        else
        {
            EXPECT_EQ(info.buffer, historyBuffer);
            EXPECT_EQ(info.accessBefore, ResourceAccess::UAVGraphics);
            EXPECT_EQ(info.accessAfter, ResourceAccess::SRVGraphics);
        }
    }
    expectNoUnknown(graph.epilogueTransitionInfos);

    const RDGPooledBufferHandle historyPoolHandle = m_builder.getBufferNode(history)->pooledHandle;
    EXPECT_EQ(m_pool.getBufferPool().getLastAccess(historyPoolHandle), ResourceAccess::SRVGraphics);
}

TEST_F(RDGBarrierSolverTest, OnlyLiveResourcesGetPhysicalMemoryAndViews)
{
    const RDGTextureHandle live = m_builder.createTexture("Live", makeTextureDesc());
    const RDGTextureHandle dead = m_builder.createTexture("Dead", makeTextureDesc());
    const RDGSRVHandle liveSRV = m_builder.createSRV(live, makeTextureSRVDesc());
    const RDGUAVHandle liveUAV = m_builder.createUAV(live, makeTextureUAVDesc());
    const RDGSRVHandle deadSRV = m_builder.createSRV(dead, makeTextureSRVDesc());

    const RDGPassHandle culled = addPass(
        "Culled",
        RDGPassFlags::Compute,
        [dead](RDGPassBuilder& builder) -> void
    {
        EXPECT_TRUE(builder.writeTexture(dead));
    }
    );
    static_cast<void>(addPass(
        "Kept",
        RDGPassFlags::Compute | RDGPassFlags::NeverCull,
        [live](RDGPassBuilder& builder) -> void
    {
        EXPECT_TRUE(builder.writeTexture(live));
    }
    ));

    const RDGCompileResult result = compileFull();
    ASSERT_EQ(result.status, RDGCompileStatus::Success);
    EXPECT_EQ(result.culledPassCount, 1u);

    EXPECT_NE(physical(live), nullptr);
    EXPECT_EQ(physical(dead), nullptr);
    EXPECT_FALSE(m_builder.getTextureNode(dead)->pooledHandle.isValid());
    EXPECT_NE(m_builder.getViewNode(liveSRV)->physicalSRV, nullptr);
    EXPECT_NE(m_builder.getViewNode(liveUAV)->physicalUAV, nullptr);
    EXPECT_EQ(m_builder.getViewNode(deadSRV)->physicalSRV, nullptr);
    EXPECT_EQ(node(culled).prologueTransition, nullptr);
    EXPECT_EQ(m_pool.getStats().activeTextureCount, 1u);
}

TEST_F(RDGBarrierSolverTest, PooledStateCarriesAcrossFrames)
{
    const RDGTextureHandle frame0Texture = m_builder.createTexture("Scratch", makeTextureDesc());
    static_cast<void>(addPass(
        "Write",
        RDGPassFlags::Compute,
        [frame0Texture](RDGPassBuilder& builder) -> void
    {
        EXPECT_TRUE(builder.writeTexture(frame0Texture));
    }
    ));
    static_cast<void>(addPass(
        "Read",
        RDGPassFlags::Compute | RDGPassFlags::NeverCull,
        [frame0Texture](RDGPassBuilder& builder) -> void
    {
        EXPECT_TRUE(builder.readTexture(frame0Texture, ResourceAccess::SRVCompute));
    }
    ));
    ASSERT_EQ(compileFull().status, RDGCompileStatus::Success);
    rhi::resource::Texture* const frame0Physical = physical(frame0Texture);
    m_builder.endGraph();
    static_cast<void>(m_pool.endFrame());

    alignas(64) static gp::Byte s_frame1Storage[64 * 1024]{};
    gp::memory::LinearAllocator frame1Arena(s_frame1Storage, sizeof(s_frame1Storage), "Frame1");
    m_pool.beginFrame(1ULL);
    m_builder.beginGraph(frame1Arena, 1ULL);

    const RDGTextureHandle frame1Texture = m_builder.createTexture("Scratch", makeTextureDesc());
    const RDGPassHandle write = addPass(
        "Write",
        RDGPassFlags::Compute | RDGPassFlags::NeverCull,
        [frame1Texture](RDGPassBuilder& builder) -> void
    {
        EXPECT_TRUE(builder.writeTexture(frame1Texture));
    }
    );
    ASSERT_EQ(compileFull().status, RDGCompileStatus::Success);

    // Same physical texture, and the first barrier synchronizes against last frame's final read.
    EXPECT_EQ(physical(frame1Texture), frame0Physical);
    ASSERT_EQ(node(write).prologueTransitionInfos.size(), 1u);
    EXPECT_EQ(node(write).prologueTransitionInfos[0].accessBefore, ResourceAccess::SRVCompute);
    EXPECT_EQ(node(write).prologueTransitionInfos[0].accessAfter, ResourceAccess::UAVCompute);
    m_builder.endGraph();
}

TEST_F(RDGBarrierSolverTest, SplitSubresourcesAreReunifiedInEpilogue)
{
    const RDGTextureHandle mipped = m_builder.createTexture("Mipped", makeTextureDesc(2u));
    static_cast<void>(addPass(
        "WriteAll",
        RDGPassFlags::Compute,
        [mipped](RDGPassBuilder& builder) -> void
    {
        EXPECT_TRUE(builder.writeTexture(mipped));
    }
    ));
    const RDGPassHandle readMip1 = addPass(
        "ReadMip1",
        RDGPassFlags::Compute | RDGPassFlags::NeverCull,
        [mipped](RDGPassBuilder& builder) -> void
    {
        EXPECT_TRUE(builder.readTexture(mipped, ResourceAccess::SRVCompute, SubresourceRange(1u, 0u, 0u)));
    }
    );

    ASSERT_EQ(compileFull().status, RDGCompileStatus::Success);

    ASSERT_EQ(node(readMip1).prologueTransitionInfos.size(), 1u);
    EXPECT_EQ(node(readMip1).prologueTransitionInfos[0].mipIndex, 1u);
    EXPECT_EQ(node(readMip1).prologueTransitionInfos[0].accessBefore, ResourceAccess::UAVCompute);
    EXPECT_EQ(node(readMip1).prologueTransitionInfos[0].accessAfter, ResourceAccess::SRVCompute);

    // The pool tracks one state per texture, so the split mip is brought back to mip 0's state.
    const RDGCompiledGraph& graph = m_builder.getCompiledGraph();
    ASSERT_EQ(graph.epilogueTransitionInfos.size(), 1u);
    EXPECT_EQ(graph.epilogueTransitionInfos[0].mipIndex, 1u);
    EXPECT_EQ(graph.epilogueTransitionInfos[0].accessBefore, ResourceAccess::SRVCompute);
    EXPECT_EQ(graph.epilogueTransitionInfos[0].accessAfter, ResourceAccess::UAVCompute);
    EXPECT_EQ(
        m_pool.getTexturePool().getLastAccess(m_builder.getTextureNode(mipped)->pooledHandle),
        ResourceAccess::UAVCompute
    );
}

TEST_F(RDGBarrierSolverTest, RecompileReusesLeasesAndRebuildsBarriers)
{
    const RDGTextureHandle t0 = m_builder.createTexture("T0", makeTextureDesc());
    const RDGPassHandle pass = addPass(
        "Write",
        RDGPassFlags::Compute | RDGPassFlags::NeverCull,
        [t0](RDGPassBuilder& builder) -> void
    {
        EXPECT_TRUE(builder.writeTexture(t0));
    }
    );

    ASSERT_EQ(compileFull().status, RDGCompileStatus::Success);
    rhi::resource::Texture* const firstPhysical = physical(t0);
    const ResourceAccess firstBefore = node(pass).prologueTransitionInfos[0].accessBefore;

    // Recompiling retires the first transition and replays from the same leased resource and initial state.
    ASSERT_EQ(compileFull().status, RDGCompileStatus::Success);
    EXPECT_EQ(physical(t0), firstPhysical);
    ASSERT_EQ(node(pass).prologueTransitionInfos.size(), 1u);
    EXPECT_EQ(node(pass).prologueTransitionInfos[0].accessBefore, firstBefore);
    EXPECT_EQ(m_pool.getStats().activeTextureCount, 1u);
}

TEST_F(RDGBarrierSolverTest, ImportWithoutKnownInitialStateFailsValidation)
{
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    RDGPooledTextureHandle lease{};
    rhi::resource::Texture* const texture = m_pool.acquireTexture(
        cmdList, rhi::resource::TextureCreateDesc(makeTextureDesc(), ResourceAccess::SRVGraphics, "Imported"), lease
    );
    ASSERT_NE(texture, nullptr);

    const RDGTextureHandle imported = m_builder.importExternalTexture("Imported", texture, ResourceAccess::Unknown);
    static_cast<void>(addPass(
        "Write",
        RDGPassFlags::Compute,
        [imported](RDGPassBuilder& builder) -> void
    {
        EXPECT_TRUE(builder.writeTexture(imported));
    }
    ));

    EXPECT_EQ(compileFull().status, RDGCompileStatus::ValidationFailed);
}

}   // namespace gp::rdg::tests
