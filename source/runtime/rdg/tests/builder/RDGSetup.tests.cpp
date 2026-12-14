// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "builder/RDGBuilder.hpp"
#include "commands/CommandListExecutor.hpp"
#include "core/ResourceDeletionQueue.hpp"
#include "device/DynamicRHI.hpp"
#include "device/RHIModuleDiscovery.hpp"
#include "diagnostics/Assert.hpp"
#include "memory/allocators/LinearAllocator.hpp"
#include "modules/ModuleManager.hpp"
#include "resources/RDGResourcePool.hpp"
#include <gtest/gtest.h>

namespace gp::rdg::tests
{

namespace
{

/// @brief Redirects `GP_CHECKF` failures into a counter so misuse paths can be asserted without aborting.
struct ScopedAssertCapture final
{
    static inline gp::UInt32 s_hitCount{ 0u };

    gp::diagnostics::AssertHandlerFn m_previous{ nullptr };

    ScopedAssertCapture() noexcept
    {
        s_hitCount = 0u;
        m_previous = gp::diagnostics::setAssertHandler(&ScopedAssertCapture::handleAssert);
    }

    ~ScopedAssertCapture() noexcept
    {
        static_cast<void>(gp::diagnostics::setAssertHandler(m_previous));
    }

    static gp::diagnostics::AssertAction handleAssert(const gp::diagnostics::AssertContext&) noexcept
    {
        ++s_hitCount;
        return gp::diagnostics::AssertAction::Continue;
    }
};

[[nodiscard]] rhi::resource::TextureCreateDesc makeColorDesc(const gp::StringView debugName) noexcept
{
    return rhi::resource::TextureCreateDesc::create2D(debugName, 1280, 720, rhi::PixelFormat::R16G16B16A16_Float)
        .setFlags(
            rhi::resource::TextureCreateFlags::RenderTargetable | rhi::resource::TextureCreateFlags::ShaderResource |
            rhi::resource::TextureCreateFlags::UAV
        )
        .setInitialState(rhi::sync::ResourceAccess::RTV);
}

[[nodiscard]] rhi::resource::BufferCreateDesc makeStructuredDesc(const gp::StringView debugName) noexcept
{
    return rhi::resource::BufferCreateDesc::create(
               debugName,
               4096u,
               16u,
               rhi::resource::BufferUsageFlags::StructuredBuffer | rhi::resource::BufferUsageFlags::ShaderResource |
                   rhi::resource::BufferUsageFlags::UnorderedAccess
    )
        .setInitialState(rhi::sync::ResourceAccess::UAVCompute);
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

[[nodiscard]] rhi::view::ViewDesc makeBufferSRVDesc() noexcept
{
    return rhi::view::ViewDesc::createBufferSRV()
        .setType(rhi::view::BufferViewType::Structured)
        .setStride(16u)
        .setNumElements(256u)
        .asViewDesc();
}

[[nodiscard]] rhi::view::ViewDesc makeBufferUAVDesc() noexcept
{
    return rhi::view::ViewDesc::createBufferUAV()
        .setType(rhi::view::BufferViewType::Structured)
        .setStride(16u)
        .setNumElements(256u)
        .asViewDesc();
}

class RDGSetupTest : public ::testing::Test
{
protected:
    gp::modules::ModuleManager m_moduleManager{};

    virtual void SetUp() override
    {
        if (rhi::hasValidDynamicRHI())
        {
            rhi::rhiExit();
        }
        ASSERT_TRUE(rhi::initNullRHI(m_moduleManager));
    }

    virtual void TearDown() override
    {
        rhi::resource::ResourceDeletionQueue::flushPendingDeletes(true);
        if (rhi::hasValidDynamicRHI())
        {
            rhi::rhiExit();
        }
    }
};

}   // namespace

TEST(RDGSetupArenaTest, TransientRegistrationAllocatesOnlyFromFrameArena)
{
    alignas(64) gp::Byte arenaStorage[64 * 1024]{};
    gp::memory::LinearAllocator arena(arenaStorage, sizeof(arenaStorage), "RDGSetupTest");

    RDGBuilder builder;
    EXPECT_FALSE(builder.isGraphActive());

    builder.beginGraph(arena, 7ULL);
    ASSERT_TRUE(builder.isGraphActive());
    EXPECT_EQ(builder.getFrameIndex(), 7ULL);
    EXPECT_EQ(builder.getGraphEpoch(), 1u);
    EXPECT_TRUE(builder.getBlackboard().isInitialized());

    const gp::USize usedAfterBegin = arena.getUsedBytes();

    // Exceed the initial 32-node capacity to exercise arena-backed table growth.
    constexpr gp::UInt32 kTextureCount = 40u;
    RDGTextureHandle textures[kTextureCount]{};
    for (gp::UInt32 i = 0u; i < kTextureCount; ++i)
    {
        rhi::resource::TextureDesc desc = makeColorDesc("Transient");
        desc.extent = { static_cast<gp::Int32>(64u + i), 64 };
        textures[i] = builder.createTexture("Transient", desc);
        ASSERT_TRUE(textures[i].isValid());
        EXPECT_EQ(textures[i].getIndex(), i);
        EXPECT_EQ(textures[i].getGraphEpoch(), builder.getGraphEpoch());
    }

    const RDGBufferHandle buffer = builder.createBuffer("Particles", makeStructuredDesc("Particles"));
    ASSERT_TRUE(buffer.isValid());

    EXPECT_GT(arena.getUsedBytes(), usedAfterBegin);
    EXPECT_EQ(builder.getTextureCount(), kTextureCount);
    EXPECT_EQ(builder.getBufferCount(), 1u);

    // Nodes keep their descriptors across growth.
    for (gp::UInt32 i = 0u; i < kTextureCount; ++i)
    {
        const RDGTextureNode* const node = builder.getTextureNode(textures[i]);
        ASSERT_NE(node, nullptr);
        EXPECT_EQ(node->desc.extent.x, static_cast<gp::Int32>(64u + i));
        EXPECT_EQ(node->lifetime, RDGResourceLifetime::Transient);
        EXPECT_EQ(node->physicalTexture, nullptr);
        EXPECT_EQ(node->handle, textures[i]);
    }

    const RDGBufferNode* const bufferNode = builder.getBufferNode(buffer);
    ASSERT_NE(bufferNode, nullptr);
    EXPECT_EQ(bufferNode->desc.size, 4096u);
    EXPECT_EQ(bufferNode->lifetime, RDGResourceLifetime::Transient);

    builder.endGraph();
    EXPECT_FALSE(builder.isGraphActive());
    EXPECT_EQ(builder.getTextureCount(), 0u);
}

TEST(RDGSetupArenaTest, ArenaExhaustionAndInactiveGraphReturnInvalidHandles)
{
    ScopedAssertCapture capture;

    RDGBuilder builder;
    EXPECT_FALSE(builder.createTexture("NoGraph", rhi::resource::TextureDesc{}).isValid());
    EXPECT_EQ(ScopedAssertCapture::s_hitCount, 1u);

    alignas(64) gp::Byte tinyStorage[256]{};
    gp::memory::LinearAllocator tinyArena(tinyStorage, sizeof(tinyStorage), "RDGSetupTiny");
    builder.beginGraph(tinyArena, 0ULL);

    EXPECT_FALSE(builder.createTexture("TooBig", rhi::resource::TextureDesc{}).isValid());
    EXPECT_GE(ScopedAssertCapture::s_hitCount, 2u);
    EXPECT_EQ(builder.getTextureCount(), 0u);
    builder.endGraph();
}

TEST(RDGSetupArenaTest, StaleEpochHandlesAreRejected)
{
    alignas(64) gp::Byte arenaStorage[16 * 1024]{};
    gp::memory::LinearAllocator arena(arenaStorage, sizeof(arenaStorage), "RDGSetupEpoch");

    RDGBuilder builder;
    builder.beginGraph(arena, 0ULL);
    const RDGTextureHandle frame0Texture = builder.createTexture("History", rhi::resource::TextureDesc{});
    ASSERT_TRUE(frame0Texture.isValid());
    builder.endGraph();
    arena.reset();

    builder.beginGraph(arena, 1ULL);
    EXPECT_EQ(builder.getGraphEpoch(), 2u);
    const RDGTextureHandle frame1Texture = builder.createTexture("History", rhi::resource::TextureDesc{});
    ASSERT_TRUE(frame1Texture.isValid());

    // Same index, different epoch: frame 0's handle must not alias frame 1's node.
    EXPECT_EQ(frame0Texture.getIndex(), frame1Texture.getIndex());
    {
        ScopedAssertCapture capture;
        EXPECT_EQ(builder.getTextureNode(frame0Texture), nullptr);
        EXPECT_FALSE(builder.createSRV(frame0Texture, makeTextureSRVDesc()).isValid());
        RDGPooledTextureHandle extracted{};
        builder.queueTextureExtraction(frame0Texture, &extracted);
#if GP_ENABLE_RDG_VALIDATION
        EXPECT_EQ(ScopedAssertCapture::s_hitCount, 3u);
#endif
        EXPECT_FALSE(builder.createSRV(RDGTextureHandle::invalid(), makeTextureSRVDesc()).isValid());
    }

    EXPECT_NE(builder.getTextureNode(frame1Texture), nullptr);
    EXPECT_EQ(builder.getViewCount(), 0u);
    builder.endGraph();
}

TEST(RDGSetupArenaTest, ViewCreationValidatesDescriptorAndHandleKind)
{
    alignas(64) gp::Byte arenaStorage[16 * 1024]{};
    gp::memory::LinearAllocator arena(arenaStorage, sizeof(arenaStorage), "RDGSetupViews");

    RDGBuilder builder;
    builder.beginGraph(arena, 0ULL);

    const RDGTextureHandle texture = builder.createTexture("SceneColor", makeColorDesc("SceneColor"));
    const RDGBufferHandle buffer = builder.createBuffer("Particles", makeStructuredDesc("Particles"));

    const RDGSRVHandle textureSRV = builder.createSRV(texture, makeTextureSRVDesc());
    const RDGUAVHandle textureUAV = builder.createUAV(texture, makeTextureUAVDesc());
    const RDGSRVHandle bufferSRV = builder.createSRV(buffer, makeBufferSRVDesc());
    const RDGUAVHandle bufferUAV = builder.createUAV(buffer, makeBufferUAVDesc());
    ASSERT_TRUE(textureSRV.isValid());
    ASSERT_TRUE(textureUAV.isValid());
    ASSERT_TRUE(bufferSRV.isValid());
    ASSERT_TRUE(bufferUAV.isValid());
    EXPECT_EQ(builder.getViewCount(), 4u);

    const RDGViewNode* const textureSRVNode = builder.getViewNode(textureSRV);
    ASSERT_NE(textureSRVNode, nullptr);
    EXPECT_TRUE(textureSRVNode->desc.isTexture());
    EXPECT_TRUE(textureSRVNode->desc.isSRV());
    EXPECT_EQ(textureSRVNode->parentKind, RDGResourceKind::Texture);
    EXPECT_EQ(textureSRVNode->parentIndex, texture.getIndex());

    const RDGViewNode* const bufferUAVNode = builder.getViewNode(bufferUAV);
    ASSERT_NE(bufferUAVNode, nullptr);
    EXPECT_TRUE(bufferUAVNode->desc.isBuffer());
    EXPECT_TRUE(bufferUAVNode->desc.isUAV());
    EXPECT_EQ(bufferUAVNode->parentKind, RDGResourceKind::Buffer);
    EXPECT_EQ(bufferUAVNode->parentIndex, buffer.getIndex());

    {
        ScopedAssertCapture capture;

        // Descriptor kind/access mismatches are rejected without consuming a view slot.
        EXPECT_FALSE(builder.createSRV(texture, makeTextureUAVDesc()).isValid());
        EXPECT_FALSE(builder.createSRV(texture, makeBufferSRVDesc()).isValid());
        EXPECT_FALSE(builder.createUAV(buffer, makeBufferSRVDesc()).isValid());
        EXPECT_EQ(builder.getViewCount(), 4u);

        // An SRV index reinterpreted as a UAV handle must not resolve.
        const RDGUAVHandle aliasedUAV = RDGUAVHandle::make(textureSRV.getIndex(), builder.getGraphEpoch());
        EXPECT_EQ(builder.getViewNode(aliasedUAV), nullptr);
        EXPECT_EQ(ScopedAssertCapture::s_hitCount, 4u);
    }

    builder.endGraph();
}

TEST_F(RDGSetupTest, ExternalTransientAndExtractedLifetimes)
{
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    RDGResourcePool pool;
    pool.beginFrame(0ULL);

    RDGPooledTextureHandle backbufferPoolHandle{};
    rhi::resource::Texture* const backbuffer =
        pool.acquireTexture(cmdList, makeColorDesc("Backbuffer"), backbufferPoolHandle);
    ASSERT_NE(backbuffer, nullptr);
    RDGPooledBufferHandle assetPoolHandle{};
    rhi::resource::Buffer* const assetBuffer =
        pool.acquireBuffer(cmdList, makeStructuredDesc("AssetBuffer"), assetPoolHandle);
    ASSERT_NE(assetBuffer, nullptr);

    // Opaque, never-dereferenced stand-in: Phase 1 import only records the pointer.
    alignas(16) gp::Byte fakeTlasStorage[16]{};
    rhi::resource::RayTracingAccelerationStructure* const fakeTlas =
        reinterpret_cast<rhi::resource::RayTracingAccelerationStructure*>(fakeTlasStorage);

    alignas(64) gp::Byte arenaStorage[16 * 1024]{};
    gp::memory::LinearAllocator arena(arenaStorage, sizeof(arenaStorage), "RDGSetupLifetimes");

    RDGBuilder builder;
    builder.beginGraph(arena, 0ULL);

    const RDGTextureHandle importedTexture = builder.importExternalTexture(
        "Backbuffer", backbuffer, rhi::sync::ResourceAccess::Present, rhi::sync::ResourceAccess::Present
    );
    const RDGBufferHandle importedBuffer =
        builder.importExternalBuffer("AssetBuffer", assetBuffer, rhi::sync::ResourceAccess::SRVCompute);
    const RDGAccelStructHandle importedTlas =
        builder.importExternalAccelStruct("SceneTLAS", fakeTlas, rhi::sync::ResourceAccess::BVHRead);
    const RDGTextureHandle history = builder.createTexture("TAAHistory", makeColorDesc("TAAHistory"));
    const RDGBufferHandle histogram = builder.createBuffer("Histogram", makeStructuredDesc("Histogram"));
    ASSERT_TRUE(importedTexture.isValid());
    ASSERT_TRUE(importedBuffer.isValid());
    ASSERT_TRUE(importedTlas.isValid());
    ASSERT_TRUE(history.isValid());
    ASSERT_TRUE(histogram.isValid());

    const RDGTextureNode* const importedTextureNode = builder.getTextureNode(importedTexture);
    ASSERT_NE(importedTextureNode, nullptr);
    EXPECT_EQ(importedTextureNode->lifetime, RDGResourceLifetime::External);
    EXPECT_EQ(importedTextureNode->physicalTexture, backbuffer);
    EXPECT_EQ(importedTextureNode->desc.extent.x, 1280);
    EXPECT_EQ(importedTextureNode->initialAccess, rhi::sync::ResourceAccess::Present);
    EXPECT_EQ(importedTextureNode->finalAccess, rhi::sync::ResourceAccess::Present);

    const RDGBufferNode* const importedBufferNode = builder.getBufferNode(importedBuffer);
    ASSERT_NE(importedBufferNode, nullptr);
    EXPECT_EQ(importedBufferNode->lifetime, RDGResourceLifetime::External);
    EXPECT_EQ(importedBufferNode->physicalBuffer, assetBuffer);
    EXPECT_EQ(importedBufferNode->desc.size, 4096u);
    EXPECT_EQ(importedBufferNode->finalAccess, rhi::sync::ResourceAccess::Unknown);

    const RDGAccelStructNode* const tlasNode = builder.getAccelStructNode(importedTlas);
    ASSERT_NE(tlasNode, nullptr);
    EXPECT_EQ(tlasNode->lifetime, RDGResourceLifetime::External);
    EXPECT_EQ(tlasNode->physicalAccelStruct, fakeTlas);
    EXPECT_EQ(tlasNode->initialAccess, rhi::sync::ResourceAccess::BVHRead);

    RDGPooledTextureHandle extractedHistory{};
    RDGPooledBufferHandle extractedHistogram{};
    builder.queueTextureExtraction(history, &extractedHistory);
    builder.queueBufferExtraction(histogram, &extractedHistogram, rhi::sync::ResourceAccess::SRVCompute);

    const RDGTextureNode* const historyNode = builder.getTextureNode(history);
    ASSERT_NE(historyNode, nullptr);
    EXPECT_EQ(historyNode->lifetime, RDGResourceLifetime::Extracted);
    EXPECT_EQ(historyNode->extractionTarget, &extractedHistory);
    EXPECT_EQ(historyNode->finalAccess, rhi::sync::ResourceAccess::SRVGraphics);

    const RDGBufferNode* const histogramNode = builder.getBufferNode(histogram);
    ASSERT_NE(histogramNode, nullptr);
    EXPECT_EQ(histogramNode->lifetime, RDGResourceLifetime::Extracted);
    EXPECT_EQ(histogramNode->extractionTarget, &extractedHistogram);
    EXPECT_EQ(histogramNode->finalAccess, rhi::sync::ResourceAccess::SRVCompute);

    {
        ScopedAssertCapture capture;

        // External resources are already persistent and cannot be extracted; null inputs are rejected.
        RDGPooledTextureHandle rejected{};
        builder.queueTextureExtraction(importedTexture, &rejected);
        builder.queueTextureExtraction(history, nullptr);
        EXPECT_FALSE(builder.importExternalTexture("Null", nullptr, rhi::sync::ResourceAccess::SRVGraphics).isValid());
        EXPECT_EQ(ScopedAssertCapture::s_hitCount, 3u);
    }
    EXPECT_EQ(builder.getTextureNode(importedTexture)->lifetime, RDGResourceLifetime::External);
    EXPECT_EQ(builder.getTextureNode(history)->extractionTarget, &extractedHistory);

    // Views over imported resources reference the imported node index.
    const RDGSRVHandle backbufferSRV = builder.createSRV(importedTexture, makeTextureSRVDesc());
    ASSERT_TRUE(backbufferSRV.isValid());
    EXPECT_EQ(builder.getViewNode(backbufferSRV)->parentIndex, importedTexture.getIndex());

    builder.endGraph();
    pool.endFrame();
    pool.shutdown();
}

}   // namespace gp::rdg::tests
