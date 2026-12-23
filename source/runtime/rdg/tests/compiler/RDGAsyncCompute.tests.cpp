// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "builder/RDGBuilder.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "console/IConsoleManager.hpp"
#include "console/IConsoleVariable.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "core/ClearValueBinding.hpp"
#include "core/ResourceDeletionQueue.hpp"
#include "device/DynamicRHI.hpp"
#include "device/IDynamicRHIModule.hpp"
#include "device/RHIGlobals.hpp"
#include "device/RHIModuleDiscovery.hpp"
#include "logging/ILogSink.hpp"
#include "logging/Logger.hpp"
#include "maths/color/Color.hpp"
#include "maths/color/LinearColor.hpp"
#include "maths/vector/Vector4.hpp"
#include "memory/allocators/LinearAllocator.hpp"
#include "modules/ModuleManager.hpp"
#include "resources/RDGResourcePool.hpp"
#include "resources/RDGResourceResolver.hpp"
#include "resources/Texture.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "validation/ValidationRHI.hpp"
#include "validation/ValidationTypes.hpp"
#include <gtest/gtest.h>

namespace gp::rdg::tests
{

namespace
{

using rhi::command::RenderTargetLoadAction;
using rhi::command::RenderTargetStoreAction;
using rhi::sync::PipelineStage;
using rhi::sync::ResourceAccess;

constexpr gp::Int32 kExtent = 16;

/// @brief Pass data for passes that only declare accesses.
struct EmptyPassData
{};

void setConsoleVariable(const gp::StringView name, const gp::StringView value) noexcept
{
    gp::console::IConsoleVariable* const variable = gp::console::IConsoleManager::get().findConsoleVariable(name);
    if (variable != nullptr)
    {
        static_cast<void>(variable->setFromString(value));
    }
    // Compile reads the render-thread snapshot, which a frame boundary normally publishes.
    static_cast<void>(gp::console::IConsoleManager::get().syncRenderThreadValues());
}

[[nodiscard]] rhi::resource::TextureDesc makeTextureDesc(const gp::math::LinearColor& clearColor) noexcept
{
    return rhi::resource::TextureCreateDesc::create2D("Texture", kExtent, kExtent, rhi::PixelFormat::R8G8B8A8_UNorm)
        .setFlags(
            rhi::resource::TextureCreateFlags::RenderTargetable | rhi::resource::TextureCreateFlags::ShaderResource |
            rhi::resource::TextureCreateFlags::UAV
        )
        .setClearValue(rhi::resource::ClearValueBinding(clearColor));
}

/// @brief Counts the splits of `graph` crossing from `src` to `dst`.
[[nodiscard]] gp::UInt32
    countSplits(const RDGCompiledGraph& graph, const PipelineStage src, const PipelineStage dst) noexcept
{
    gp::UInt32 count = 0u;
    for (gp::UInt32 i = 0u; i < graph.splitTransitionCount; ++i)
    {
        count +=
            (graph.splitTransitions[i].srcPipeline == src && graph.splitTransitions[i].dstPipeline == dst) ? 1u : 0u;
    }
    return count;
}

/// @brief Shared graph-building helpers; the parameter is the `r.RDG.AsyncCompute` value.
class RDGAsyncComputeTestBase : public ::testing::TestWithParam<gp::Int32>
{
protected:
    gp::modules::ModuleManager m_moduleManager{};
    alignas(64) gp::Byte m_arenaStorage[256 * 1024]{};
    gp::memory::LinearAllocator m_arena{ m_arenaStorage, sizeof(m_arenaStorage), "RDGAsyncComputeTest" };
    RDGResourcePool m_pool;
    RDGBuilder m_builder;

    [[nodiscard]] bool isAsyncRequested() const noexcept
    {
        return GetParam() != 0;
    }

    /// @brief Adds a never-culled compute pass writing `written` as UAV (cleared to `color`) and reading `read`.
    RDGPassHandle addComputePass(
        const char* const name,
        const RDGPassFlags extraFlags,
        const RDGTextureHandle written,
        const RDGUAVHandle writtenUAV,
        const RDGTextureHandle read,
        const gp::math::Vector4<gp::Float32> color = gp::math::Vector4<gp::Float32>(0.0f, 1.0f, 0.0f, 1.0f)
    )
    {
        return m_builder.addPass<EmptyPassData>(
            name,
            RDGPassFlags::Compute | RDGPassFlags::NeverCull | extraFlags,
            [written, read](RDGPassBuilder& builder, EmptyPassData&) -> void
        {
            if (written.isValid())
            {
                EXPECT_TRUE(builder.writeTexture(written, ResourceAccess::UAVCompute));
            }
            if (read.isValid())
            {
                EXPECT_TRUE(builder.readTexture(read, ResourceAccess::SRVCompute));
            }
        },
            [writtenUAV, color](const RDGPassExecutionContext& ctx, const EmptyPassData&) -> void
        {
            if (writtenUAV.isValid())
            {
                ctx.cmdList.clearUAVFloat(ctx.resources.getUAV(writtenUAV), color);
            }
        }
        );
    }

    /// @brief Adds a never-culled raster pass clearing `target` to its bound clear color.
    RDGPassHandle addClearPass(const char* const name, const RDGTextureHandle target, const RDGPassFlags extraFlags)
    {
        return m_builder.addPass<EmptyPassData>(
            name,
            RDGPassFlags::Raster | RDGPassFlags::NeverCull | extraFlags,
            [target](RDGPassBuilder& builder, EmptyPassData&) -> void
        {
            EXPECT_TRUE(
                builder.writeRenderTarget(0u, target, RenderTargetLoadAction::Clear, RenderTargetStoreAction::Store)
            );
        },
            [](const RDGPassExecutionContext&, const EmptyPassData&) -> void
        {
        }
        );
    }

    [[nodiscard]] RDGUAVHandle createUAV(const RDGTextureHandle texture) noexcept
    {
        return m_builder.createUAV(
            texture,
            rhi::view::ViewDesc::createTextureUAV()
                .setDimension(rhi::resource::TextureDimension::Texture2D)
                .asViewDesc()
        );
    }

    [[nodiscard]] const RDGPassNode& node(const RDGPassHandle pass) const noexcept
    {
        const RDGPassNode* const result = m_builder.getPassNode(pass);
        EXPECT_NE(result, nullptr);
        return *result;
    }
};

/// @brief Null RHI wrapped by `ValidationRHI`, advertising async compute so the compiled schedule can be inspected.
/// @note The null RHI has no compute queue (its async context is the graphics one), so forced-async graphs are only
///       compiled here; `RDGAsyncComputeVulkanTest` executes them on a real compute queue.
class RDGAsyncComputeTest : public RDGAsyncComputeTestBase
{
protected:
    virtual void SetUp() override
    {
        if (rhi::hasValidDynamicRHI())
        {
            rhi::rhiExit();
        }
        gp::modules::IModule* const module = m_moduleManager.loadModule(rhi::kNullRHIModuleName);
        ASSERT_NE(module, nullptr);
        ASSERT_EQ(module->getInterfaceTag(), rhi::IDynamicRHIModule::kInterfaceTag);
        rhi::DynamicRHI* const nullRHI = static_cast<rhi::IDynamicRHIModule*>(module)->createRHI();
        ASSERT_NE(nullRHI, nullptr);

        rhi::validation::g_rhiValidationBreakOnError = false;
        rhi::validation::g_rhiValidationDeduplicateErrors = false;
        rhi::validation::clearValidationFailures();
        rhi::rhiInit(new rhi::ValidationRHI(nullRHI));
        rhi::rhiPostInit();
        rhi::getRHIGlobals().supportsAsyncCompute = true;
        setConsoleVariable("r.RDG.AsyncCompute", isAsyncRequested() ? "1" : "0");

        m_pool.beginFrame(0ULL);
        m_builder.beginGraph(m_arena, 0ULL);
    }

    virtual void TearDown() override
    {
        m_builder.endGraph();
        static_cast<void>(m_pool.endFrame());
        m_pool.shutdown();
        if (rhi::hasValidDynamicRHI())
        {
            rhi::command::getImmediateCommandList().immediateFlush();
            rhi::resource::ResourceDeletionQueue::flushPendingDeletes(true);
            rhi::rhiExit();
        }
        setConsoleVariable("r.RDG.AsyncCompute", "1");
        rhi::validation::clearValidationFailures();
    }

    void executeAndExpectNoValidationErrors()
    {
        rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
        ASSERT_TRUE(m_builder.execute(cmdList));
        cmdList.immediateFlush();
        EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
            << rhi::validation::getLastValidationFailureMessage().data();
        const RDGCompiledGraph& graph = m_builder.getCompiledGraph();
        for (gp::UInt32 i = 0u; i < graph.splitTransitionCount; ++i)
        {
            EXPECT_EQ(graph.splitTransitions[i].transition, nullptr) << "split " << i << " was never recorded";
        }
    }
};

/// @brief Live `VulkanDynamicRHI` under both validation layers; hosts without Vulkan skip.
class RDGAsyncComputeVulkanTest : public RDGAsyncComputeTestBase
{
protected:
    /// @brief Counts error-level records of the Vulkan backend, where validation-layer errors are routed.
    class VulkanErrorCountingSink final : public gp::log::ILogSink
    {
    public:
        VulkanErrorCountingSink() noexcept
            : ILogSink(gp::log::LogLevel::Error)
        {}

        virtual void write(const gp::log::LogRecordView& record) noexcept override
        {
            if (record.categoryName == "LogVulkanRHI")
            {
                ++m_errorCount;
                m_lastMessage = gp::String(record.message);
            }
        }

        virtual void flush() noexcept override
        {}

        gp::UInt32 m_errorCount{ 0u };
        gp::String m_lastMessage{};
    };

    VulkanErrorCountingSink m_vulkanErrors;
    bool m_isRHIActive{ false };
    bool m_isSinkAttached{ false };

    virtual void SetUp() override
    {
        if (rhi::hasValidDynamicRHI())
        {
            rhi::rhiExit();
        }
        gp::modules::IModule* const module = m_moduleManager.loadModule("rhi/vulkan");
        if (module == nullptr || module->getInterfaceTag() != rhi::IDynamicRHIModule::kInterfaceTag)
        {
            GTEST_SKIP() << "rhi/vulkan module unavailable on this host.";
        }
        rhi::IDynamicRHIModule* const vulkanModule = static_cast<rhi::IDynamicRHIModule*>(module);
        if (!vulkanModule->isSupported())
        {
            GTEST_SKIP() << "No usable Vulkan device on this host.";
        }

        setConsoleVariable("r.Vulkan.EnableValidation", "2");
        setConsoleVariable("r.RDG.AsyncCompute", isAsyncRequested() ? "1" : "0");
        m_isSinkAttached = gp::log::Logger::instance().addSink(&m_vulkanErrors) == gp::log::LogResult::Success;

        rhi::DynamicRHI* const vulkanRHI = vulkanModule->createRHI();
        if (vulkanRHI == nullptr)
        {
            GTEST_SKIP() << "Vulkan RHI creation failed on this host.";
        }
        rhi::validation::g_rhiValidationBreakOnError = false;
        rhi::validation::g_rhiValidationDeduplicateErrors = false;
        rhi::validation::clearValidationFailures();
        rhi::rhiInit(new rhi::ValidationRHI(vulkanRHI));
        m_isRHIActive = true;
        rhi::rhiPostInit();

        m_pool.beginFrame(0ULL);
        m_builder.beginGraph(m_arena, 0ULL);
    }

    virtual void TearDown() override
    {
        m_builder.endGraph();
        static_cast<void>(m_pool.endFrame());
        m_pool.shutdown();
        if (m_isRHIActive)
        {
            rhi::command::getImmediateCommandList().blockUntilGPUIdle(true);
            rhi::resource::ResourceDeletionQueue::flushPendingDeletes(true);
            rhi::rhiExit();
            m_isRHIActive = false;
        }
        if (m_isSinkAttached)
        {
            static_cast<void>(gp::log::Logger::instance().removeSink(&m_vulkanErrors));
        }
        setConsoleVariable("r.RDG.AsyncCompute", "1");
        rhi::validation::clearValidationFailures();
    }

    [[nodiscard]] rhi::resource::TextureRef createReadbackTarget(const gp::StringView name) noexcept
    {
        rhi::resource::TextureCreateDesc desc =
            rhi::resource::TextureCreateDesc::create2D(name, kExtent, kExtent, rhi::PixelFormat::R8G8B8A8_UNorm)
                .setFlags(rhi::resource::TextureCreateFlags::ShaderResource);
        desc.initialState = ResourceAccess::CopySrc;
        return rhi::command::getImmediateCommandList().createTexture(desc);
    }

    void expectUniformColor(rhi::resource::Texture* const texture, const gp::math::Color& expected) noexcept
    {
        gp::Vector<gp::math::Color> pixels{};
        rhi::command::getImmediateCommandList().readSurfaceData(
            texture, rhi::resource::IntRect({ 0, 0 }, { kExtent, kExtent }), pixels
        );
        ASSERT_EQ(pixels.size(), static_cast<gp::USize>(kExtent * kExtent));
        for (const gp::math::Color& pixel: pixels)
        {
            ASSERT_TRUE(
                pixel.r == expected.r && pixel.g == expected.g && pixel.b == expected.b && pixel.a == expected.a
            ) << "texel rgba = ("
              << static_cast<gp::UInt32>(pixel.r) << ", " << static_cast<gp::UInt32>(pixel.g) << ", "
              << static_cast<gp::UInt32>(pixel.b) << ", " << static_cast<gp::UInt32>(pixel.a) << ")";
        }
    }
};

}   // namespace

TEST_P(RDGAsyncComputeTest, ForksAfterProducerAndJoinsBeforeGraphicsConsumer)
{
    const RDGTextureHandle depth = m_builder.createTexture("Depth", makeTextureDesc({}));
    const RDGTextureHandle lightGrid = m_builder.createTexture("LightGrid", makeTextureDesc({}));
    const RDGTextureHandle shadow = m_builder.createTexture("Shadow", makeTextureDesc({}));
    const RDGPassHandle depthPass = addClearPass("DepthPrepass", depth, RDGPassFlags::None);
    const RDGPassHandle cullPass =
        addComputePass("LightCulling", RDGPassFlags::AsyncCompute, lightGrid, createUAV(lightGrid), depth);
    static_cast<void>(addClearPass("Shadows", shadow, RDGPassFlags::None));
    const RDGPassHandle lightingPass =
        addComputePass("Lighting", RDGPassFlags::None, shadow, createUAV(shadow), lightGrid);

    const RDGCompileResult result = m_builder.compile(m_pool, rhi::command::getImmediateCommandList());
    ASSERT_EQ(result.status, RDGCompileStatus::Success);
    const RDGCompiledGraph& graph = m_builder.getCompiledGraph();

    if (!isAsyncRequested())
    {
        // Fallback: identical single-queue schedule, no queue crossing anywhere.
        EXPECT_EQ(result.asyncComputePassCount, 0u);
        EXPECT_EQ(node(cullPass).pipeline, PipelineStage::Graphics);
        EXPECT_EQ(countSplits(graph, PipelineStage::Graphics, PipelineStage::AsyncCompute), 0u);
        EXPECT_EQ(countSplits(graph, PipelineStage::AsyncCompute, PipelineStage::Graphics), 0u);
        return;
    }

    EXPECT_EQ(result.asyncComputePassCount, 1u);
    EXPECT_EQ(node(cullPass).pipeline, PipelineStage::AsyncCompute);
    EXPECT_EQ(node(depthPass).pipeline, PipelineStage::Graphics);

    // Fork: depth leaves graphics right after the prepass and is waited on by light culling.
    bool hasFork = false;
    bool hasJoin = false;
    for (gp::UInt32 i = 0u; i < graph.splitTransitionCount; ++i)
    {
        const RDGSplitTransition& split = graph.splitTransitions[i];
        if (split.srcPipeline == PipelineStage::Graphics && split.dstPipeline == PipelineStage::AsyncCompute &&
            split.beginAfterOrder == node(depthPass).compiledOrder &&
            split.endBeforeOrder == node(cullPass).compiledOrder)
        {
            hasFork = true;
        }
        if (split.srcPipeline == PipelineStage::AsyncCompute && split.dstPipeline == PipelineStage::Graphics &&
            split.beginAfterOrder == node(cullPass).compiledOrder &&
            split.endBeforeOrder == node(lightingPass).compiledOrder)
        {
            hasJoin = true;
        }
    }
    EXPECT_TRUE(hasFork);
    EXPECT_TRUE(hasJoin);
    // Every crossing is a split, so no prologue mixes queues.
    EXPECT_EQ(node(cullPass).prologueTransition, nullptr);
}

TEST_P(RDGAsyncComputeTest, RasterPassFlaggedAsyncStaysOnGraphics)
{
    const RDGTextureHandle target = m_builder.createTexture("Target", makeTextureDesc({}));
    const RDGPassHandle pass = addClearPass("Raster", target, RDGPassFlags::AsyncCompute);

    const RDGCompileResult result = m_builder.compile(m_pool, rhi::command::getImmediateCommandList());
    ASSERT_EQ(result.status, RDGCompileStatus::Success);
    EXPECT_EQ(result.asyncComputePassCount, 0u);
    EXPECT_EQ(node(pass).pipeline, PipelineStage::Graphics);
}

TEST_P(RDGAsyncComputeTest, FirstUseOnAsyncQueueForksBeforeTheFirstPass)
{
    const RDGTextureHandle texture = m_builder.createTexture("AsyncOnly", makeTextureDesc({}));
    const RDGPassHandle pass =
        addComputePass("AsyncWriter", RDGPassFlags::AsyncCompute, texture, createUAV(texture), RDGTextureHandle{});

    ASSERT_EQ(m_builder.compile(m_pool, rhi::command::getImmediateCommandList()).status, RDGCompileStatus::Success);
    const RDGCompiledGraph& graph = m_builder.getCompiledGraph();
    if (!isAsyncRequested())
    {
        EXPECT_EQ(graph.splitTransitionCount, 0u);
        return;
    }

    // Fork before pass 0 (no producer in this graph) and join before the epilogue (no graphics consumer).
    ASSERT_EQ(graph.splitTransitionCount, 2u);
    EXPECT_EQ(graph.splitTransitions[0].beginAfterOrder, kInvalidPassOrder);
    EXPECT_EQ(graph.splitTransitions[0].endBeforeOrder, node(pass).compiledOrder);
    EXPECT_EQ(graph.splitTransitions[0].srcPipeline, PipelineStage::Graphics);
    EXPECT_EQ(graph.splitTransitions[0].dstPipeline, PipelineStage::AsyncCompute);
    EXPECT_EQ(graph.splitTransitions[1].beginAfterOrder, node(pass).compiledOrder);
    EXPECT_EQ(graph.splitTransitions[1].endBeforeOrder, graph.livePassCount);
    EXPECT_EQ(graph.splitTransitions[1].srcPipeline, PipelineStage::AsyncCompute);
    EXPECT_EQ(graph.splitTransitions[1].dstPipeline, PipelineStage::Graphics);
    EXPECT_EQ(graph.splitBeginOrder[0], 0u);
    EXPECT_EQ(graph.splitBeginOrder[1], 1u);

    // The epilogue join hands the resource back to graphics, which is what the pool records.
    const RDGTextureNode* const textureNode = m_builder.getTextureNode(texture);
    ASSERT_NE(textureNode, nullptr);
    EXPECT_EQ(m_pool.getTexturePool().getLastPipeline(textureNode->pooledHandle), PipelineStage::Graphics);
}

TEST_P(RDGAsyncComputeTest, ConsecutiveAsyncPassesStayOnTheComputeQueue)
{
    const RDGTextureHandle first = m_builder.createTexture("First", makeTextureDesc({}));
    const RDGTextureHandle second = m_builder.createTexture("Second", makeTextureDesc({}));
    const RDGPassHandle producer =
        addComputePass("AsyncProducer", RDGPassFlags::AsyncCompute, first, createUAV(first), RDGTextureHandle{});
    const RDGPassHandle consumer =
        addComputePass("AsyncConsumer", RDGPassFlags::AsyncCompute, second, createUAV(second), first);

    ASSERT_EQ(m_builder.compile(m_pool, rhi::command::getImmediateCommandList()).status, RDGCompileStatus::Success);
    if (isAsyncRequested())
    {
        // The UAV -> SRV hand-off stays inside the compute queue: a plain prologue, no fence.
        ASSERT_EQ(node(consumer).prologueTransitionInfos.size(), 1u);
        EXPECT_EQ(node(consumer).prologueTransitionInfos[0].accessBefore, ResourceAccess::UAVCompute);
        EXPECT_EQ(node(consumer).pipeline, PipelineStage::AsyncCompute);
        EXPECT_EQ(node(producer).pipeline, PipelineStage::AsyncCompute);
    }
}

// A graphics read after an async one must not leak its stages into the compute queue's barrier.
TEST_P(RDGAsyncComputeTest, ReadsDoNotCoalesceAcrossQueues)
{
    const RDGTextureHandle shared = m_builder.createTexture("Shared", makeTextureDesc({}));
    const RDGTextureHandle asyncOutput = m_builder.createTexture("AsyncOutput", makeTextureDesc({}));
    const RDGTextureHandle target = m_builder.createTexture("Target", makeTextureDesc({}));
    static_cast<void>(
        addComputePass("AsyncProducer", RDGPassFlags::AsyncCompute, shared, createUAV(shared), RDGTextureHandle{})
    );
    const RDGPassHandle asyncReader =
        addComputePass("AsyncReader", RDGPassFlags::AsyncCompute, asyncOutput, createUAV(asyncOutput), shared);
    static_cast<void>(m_builder.addPass<EmptyPassData>(
        "GraphicsReader",
        RDGPassFlags::Raster | RDGPassFlags::NeverCull,
        [target, shared](RDGPassBuilder& pass, EmptyPassData&) -> void
    {
        EXPECT_TRUE(pass.writeRenderTarget(0u, target, RenderTargetLoadAction::Clear, RenderTargetStoreAction::Store));
        static_cast<void>(pass.readTexture(shared, ResourceAccess::SRVGraphics));
    },
        [](const RDGPassExecutionContext&, const EmptyPassData&) -> void
    {
    }
    ));

    ASSERT_EQ(m_builder.compile(m_pool, rhi::command::getImmediateCommandList()).status, RDGCompileStatus::Success);
    gp::UInt32 sharedReadCount = 0u;
    for (const rhi::sync::TransitionInfo& info: node(asyncReader).prologueTransitionInfos)
    {
        // Only the shared texture was written before.
        if (info.accessBefore == ResourceAccess::UAVCompute)
        {
            ++sharedReadCount;
            EXPECT_EQ(
                info.accessAfter,
                isAsyncRequested() ? ResourceAccess::SRVCompute
                                   : (ResourceAccess::SRVCompute | ResourceAccess::SRVGraphics)
            );
        }
    }
    EXPECT_EQ(sharedReadCount, 1u);
}

TEST_P(RDGAsyncComputeTest, SingleQueueRHIRunsFlaggedPassesOnGraphics)
{
    // The null RHI's real capability: no async queue, so the CVar value must not change the schedule.
    rhi::getRHIGlobals().supportsAsyncCompute = false;
    const RDGTextureHandle depth = m_builder.createTexture("Depth", makeTextureDesc({}));
    const RDGTextureHandle lightGrid = m_builder.createTexture("LightGrid", makeTextureDesc({}));
    static_cast<void>(addClearPass("DepthPrepass", depth, RDGPassFlags::None));
    const RDGPassHandle cullPass =
        addComputePass("LightCulling", RDGPassFlags::AsyncCompute, lightGrid, createUAV(lightGrid), depth);
    static_cast<void>(addComputePass("Lighting", RDGPassFlags::None, RDGTextureHandle{}, RDGUAVHandle{}, lightGrid));

    const RDGCompileResult result = m_builder.compile(m_pool, rhi::command::getImmediateCommandList());
    ASSERT_EQ(result.status, RDGCompileStatus::Success);
    EXPECT_EQ(result.asyncComputePassCount, 0u);
    EXPECT_EQ(node(cullPass).pipeline, PipelineStage::Graphics);
    executeAndExpectNoValidationErrors();
}

TEST_P(RDGAsyncComputeVulkanTest, AsyncComputeFrameMatchesTheGraphicsOnlyFrame)
{
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    rhi::resource::TextureRef sceneReadback = createReadbackTarget("SceneReadback");
    rhi::resource::TextureRef postReadback = createReadbackTarget("PostReadback");
    rhi::resource::TextureRef shadowReadback = createReadbackTarget("ShadowReadback");
    ASSERT_TRUE(sceneReadback.isValid() && postReadback.isValid() && shadowReadback.isValid());

    const RDGTextureHandle scene =
        m_builder.createTexture("SceneColor", makeTextureDesc(gp::math::LinearColor(1.0f, 0.0f, 0.0f, 1.0f)));
    const RDGTextureHandle post = m_builder.createTexture("PostColor", makeTextureDesc({}));
    const RDGTextureHandle shadow =
        m_builder.createTexture("Shadow", makeTextureDesc(gp::math::LinearColor(0.0f, 0.0f, 1.0f, 1.0f)));
    const RDGTextureHandle sceneOut = m_builder.importExternalTexture(
        "SceneReadback", sceneReadback.get(), ResourceAccess::CopySrc, ResourceAccess::CopySrc
    );
    const RDGTextureHandle postOut = m_builder.importExternalTexture(
        "PostReadback", postReadback.get(), ResourceAccess::CopySrc, ResourceAccess::CopySrc
    );
    const RDGTextureHandle shadowOut = m_builder.importExternalTexture(
        "ShadowReadback", shadowReadback.get(), ResourceAccess::CopySrc, ResourceAccess::CopySrc
    );

    static_cast<void>(addClearPass("SceneClear", scene, RDGPassFlags::None));
    static_cast<void>(addComputePass("AsyncPost", RDGPassFlags::AsyncCompute, post, createUAV(post), scene));
    // Independent graphics work the async pass overlaps with.
    static_cast<void>(addClearPass("Shadows", shadow, RDGPassFlags::None));
    static_cast<void>(m_builder.addPass<EmptyPassData>(
        "Readback",
        RDGPassFlags::Copy | RDGPassFlags::Readback,
        [scene, post, shadow, sceneOut, postOut, shadowOut](RDGPassBuilder& builder, EmptyPassData&) -> void
    {
        EXPECT_TRUE(builder.readTexture(scene, ResourceAccess::CopySrc));
        EXPECT_TRUE(builder.readTexture(post, ResourceAccess::CopySrc));
        EXPECT_TRUE(builder.readTexture(shadow, ResourceAccess::CopySrc));
        EXPECT_TRUE(builder.writeTexture(sceneOut, ResourceAccess::CopyDest));
        EXPECT_TRUE(builder.writeTexture(postOut, ResourceAccess::CopyDest));
        EXPECT_TRUE(builder.writeTexture(shadowOut, ResourceAccess::CopyDest));
    },
        [scene, post, shadow, sceneOut, postOut, shadowOut](const RDGPassExecutionContext& ctx, const EmptyPassData&)
            -> void
    {
        const RDGResourceResolver& res = ctx.resources;
        ctx.cmdList.copyTexture(res.getTexture(scene), res.getTexture(sceneOut), rhi::command::CopyTextureInfo{});
        ctx.cmdList.copyTexture(res.getTexture(post), res.getTexture(postOut), rhi::command::CopyTextureInfo{});
        ctx.cmdList.copyTexture(res.getTexture(shadow), res.getTexture(shadowOut), rhi::command::CopyTextureInfo{});
    }
    ));

    const RDGCompileResult result = m_builder.compile(m_pool, cmdList);
    ASSERT_EQ(result.status, RDGCompileStatus::Success);
    const bool expectsAsync = isAsyncRequested() && rhi::getRHIGlobals().supportsAsyncCompute;
    EXPECT_EQ(result.asyncComputePassCount, expectsAsync ? 1u : 0u);
    ASSERT_TRUE(m_builder.execute(cmdList));
    cmdList.blockUntilGPUIdle();

    // Same pixels whichever queue ran the post pass.
    expectUniformColor(sceneReadback.get(), gp::math::Color(255u, 0u, 0u, 255u));
    expectUniformColor(postReadback.get(), gp::math::Color(0u, 255u, 0u, 255u));
    expectUniformColor(shadowReadback.get(), gp::math::Color(0u, 0u, 255u, 255u));
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
    EXPECT_EQ(m_vulkanErrors.m_errorCount, 0u) << m_vulkanErrors.m_lastMessage.data();
}

INSTANTIATE_TEST_SUITE_P(RDGAsyncCompute, RDGAsyncComputeTest, ::testing::Values(0, 1));
INSTANTIATE_TEST_SUITE_P(RDGAsyncCompute, RDGAsyncComputeVulkanTest, ::testing::Values(0, 1));

}   // namespace gp::rdg::tests
