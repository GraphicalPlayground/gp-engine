// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "builder/RDGBuilder.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "commands/CommandTypes.hpp"
#include "console/IConsoleManager.hpp"
#include "console/IConsoleVariable.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "core/ClearValueBinding.hpp"
#include "core/ResourceDeletionQueue.hpp"
#include "core/ResourceTypes.hpp"
#include "device/DynamicRHI.hpp"
#include "device/IDynamicRHIModule.hpp"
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
#include "sync/RenderQuery.hpp"
#include "validation/ValidationRHI.hpp"
#include "validation/ValidationTypes.hpp"
#include <gtest/gtest.h>

namespace gp::rdg::tests
{

namespace
{

using rhi::command::RenderTargetLoadAction;
using rhi::command::RenderTargetStoreAction;
using rhi::sync::ResourceAccess;

constexpr gp::StringView kVulkanModuleName = "rhi/vulkan";
constexpr gp::Int32 kExtent = 16;

struct EmptyPassData
{};

/// @brief Counts error-level records the Vulkan backend logs, which is where validation-layer errors are routed.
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

void setConsoleVariable(const gp::StringView name, const gp::StringView value) noexcept
{
    gp::console::IConsoleVariable* const variable = gp::console::IConsoleManager::get().findConsoleVariable(name);
    if (variable != nullptr)
    {
        static_cast<void>(variable->setFromString(value));
    }
}

[[nodiscard]] rhi::resource::TextureDesc makeColorDesc(const gp::math::LinearColor& clearColor) noexcept
{
    return rhi::resource::TextureCreateDesc::create2D("Color", kExtent, kExtent, rhi::PixelFormat::R8G8B8A8_UNorm)
        .setFlags(
            rhi::resource::TextureCreateFlags::RenderTargetable | rhi::resource::TextureCreateFlags::ShaderResource |
            rhi::resource::TextureCreateFlags::UAV
        )
        .setClearValue(rhi::resource::ClearValueBinding(clearColor));
}

/// @brief Runs the RDG on a live `VulkanDynamicRHI` wrapped in `ValidationRHI`, once per render-pass path.
/// @details The parameter is `r.Vulkan.DynamicRendering`, latched by the Vulkan RHI at init, so each case boots its
///          own device. Hosts without a usable Vulkan driver skip.
class RDGExecuteVulkanTest : public ::testing::TestWithParam<gp::Int32>
{
protected:
    gp::modules::ModuleManager m_moduleManager{};
    alignas(64) gp::Byte m_arenaStorage[128 * 1024]{};
    gp::memory::LinearAllocator m_arena{ m_arenaStorage, sizeof(m_arenaStorage), "RDGExecuteVulkanTest" };
    RDGResourcePool m_pool;
    RDGBuilder m_builder;
    VulkanErrorCountingSink m_vulkanErrors;
    bool m_isRHIActive{ false };
    bool m_isSinkAttached{ false };

    virtual void SetUp() override
    {
        if (rhi::hasValidDynamicRHI())
        {
            rhi::rhiExit();
        }

        gp::modules::IModule* const module = m_moduleManager.loadModule(kVulkanModuleName);
        if (module == nullptr || module->getInterfaceTag() != rhi::IDynamicRHIModule::kInterfaceTag)
        {
            GTEST_SKIP() << "rhi/vulkan module unavailable on this host.";
        }
        rhi::IDynamicRHIModule* const vulkanModule = static_cast<rhi::IDynamicRHIModule*>(module);
        if (!vulkanModule->isSupported())
        {
            GTEST_SKIP() << "No usable Vulkan device on this host.";
        }

        // CVars are registered by the module's static initializers, so they are set after the load.
        setConsoleVariable("r.Vulkan.EnableValidation", "2");
        setConsoleVariable("r.Vulkan.DynamicRendering", (GetParam() != 0) ? "1" : "0");

        gp::log::Logger& logger = gp::log::Logger::instance();
        m_isSinkAttached = logger.addSink(&m_vulkanErrors) == gp::log::LogResult::Success;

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
        setConsoleVariable("r.Vulkan.DynamicRendering", "1");
        rhi::validation::clearValidationFailures();
    }

    /// @brief Creates a persistent readback target the graph imports as an external copy destination.
    [[nodiscard]] rhi::resource::TextureRef createReadbackTarget(const gp::StringView name) noexcept
    {
        rhi::resource::TextureCreateDesc desc =
            rhi::resource::TextureCreateDesc::create2D(name, kExtent, kExtent, rhi::PixelFormat::R8G8B8A8_UNorm)
                .setFlags(rhi::resource::TextureCreateFlags::ShaderResource);
        desc.initialState = ResourceAccess::CopySrc;
        return rhi::command::getImmediateCommandList().createTexture(desc);
    }

    /// @brief Reads every texel of `texture` and checks it equals `expected`.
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

TEST_P(RDGExecuteVulkanTest, ClearComputeAndCopyFrameReadsBackExpectedPixels)
{
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    rhi::resource::TextureRef sceneReadback = createReadbackTarget("SceneReadback");
    rhi::resource::TextureRef postReadback = createReadbackTarget("PostReadback");
    ASSERT_TRUE(sceneReadback.isValid());
    ASSERT_TRUE(postReadback.isValid());

    const RDGTextureHandle scene =
        m_builder.createTexture("SceneColor", makeColorDesc(gp::math::LinearColor(1.0f, 0.0f, 0.0f, 1.0f)));
    const RDGTextureHandle post =
        m_builder.createTexture("PostColor", makeColorDesc(gp::math::LinearColor(0.0f, 0.0f, 0.0f, 0.0f)));
    const RDGUAVHandle postUAV = m_builder.createUAV(
        post,
        rhi::view::ViewDesc::createTextureUAV().setDimension(rhi::resource::TextureDimension::Texture2D).asViewDesc()
    );
    const RDGTextureHandle sceneOut = m_builder.importExternalTexture(
        "SceneReadback", sceneReadback.get(), ResourceAccess::CopySrc, ResourceAccess::CopySrc
    );
    const RDGTextureHandle postOut = m_builder.importExternalTexture(
        "PostReadback", postReadback.get(), ResourceAccess::CopySrc, ResourceAccess::CopySrc
    );

    // Pass 1: the render pass load action clears the scene to its bound clear color.
    static_cast<void>(m_builder.addPass<EmptyPassData>(
        "SceneClear",
        RDGPassFlags::Raster,
        [scene](RDGPassBuilder& builder, EmptyPassData&) -> void
    {
        EXPECT_TRUE(
            builder.writeRenderTarget(0u, scene, RenderTargetLoadAction::Clear, RenderTargetStoreAction::Store)
        );
    },
        [](const RDGPassExecutionContext&, const EmptyPassData&) -> void
    {
    }
    ));
    // Pass 2: compute post-process consumes the scene and writes its output through a UAV.
    static_cast<void>(m_builder.addPass<EmptyPassData>(
        "PostProcess",
        RDGPassFlags::Compute,
        [scene, post](RDGPassBuilder& builder, EmptyPassData&) -> void
    {
        EXPECT_TRUE(builder.readTexture(scene, ResourceAccess::SRVCompute));
        EXPECT_TRUE(builder.writeTexture(post, ResourceAccess::UAVCompute));
    },
        [postUAV](const RDGPassExecutionContext& ctx, const EmptyPassData&) -> void
    {
        ctx.cmdList.clearUAVFloat(
            ctx.resources.getUAV(postUAV), gp::math::Vector4<gp::Float32>(0.0f, 1.0f, 0.0f, 1.0f)
        );
    }
    ));
    // Pass 3: copy both results into CPU-readable external targets.
    static_cast<void>(m_builder.addPass<EmptyPassData>(
        "Readback",
        RDGPassFlags::Copy | RDGPassFlags::Readback,
        [scene, post, sceneOut, postOut](RDGPassBuilder& builder, EmptyPassData&) -> void
    {
        EXPECT_TRUE(builder.readTexture(scene, ResourceAccess::CopySrc));
        EXPECT_TRUE(builder.readTexture(post, ResourceAccess::CopySrc));
        EXPECT_TRUE(builder.writeTexture(sceneOut, ResourceAccess::CopyDest));
        EXPECT_TRUE(builder.writeTexture(postOut, ResourceAccess::CopyDest));
    },
        [scene, post, sceneOut, postOut](const RDGPassExecutionContext& ctx, const EmptyPassData&) -> void
    {
        ctx.cmdList.copyTexture(
            ctx.resources.getTexture(scene), ctx.resources.getTexture(sceneOut), rhi::command::CopyTextureInfo{}
        );
        ctx.cmdList.copyTexture(
            ctx.resources.getTexture(post), ctx.resources.getTexture(postOut), rhi::command::CopyTextureInfo{}
        );
    }
    ));

    ASSERT_EQ(m_builder.compile(m_pool, cmdList).status, RDGCompileStatus::Success);
    ASSERT_TRUE(m_builder.execute(cmdList));
    cmdList.blockUntilGPUIdle();

    expectUniformColor(sceneReadback.get(), gp::math::Color(255u, 0u, 0u, 255u));
    expectUniformColor(postReadback.get(), gp::math::Color(0u, 255u, 0u, 255u));
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
    EXPECT_EQ(m_vulkanErrors.m_errorCount, 0u) << m_vulkanErrors.m_lastMessage.data();
}

TEST_P(RDGExecuteVulkanTest, PassTimestampQueriesBracketEachPassInExecutionOrder)
{
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    rhi::resource::TextureRef sceneReadback = createReadbackTarget("SceneReadback");
    ASSERT_TRUE(sceneReadback.isValid());

    const RDGTextureHandle scene =
        m_builder.createTexture("SceneColor", makeColorDesc(gp::math::LinearColor(1.0f, 0.0f, 0.0f, 1.0f)));
    const RDGTextureHandle sceneOut = m_builder.importExternalTexture(
        "SceneReadback", sceneReadback.get(), ResourceAccess::CopySrc, ResourceAccess::CopySrc
    );
    // Raster pass: its timestamps land inside the render pass.
    static_cast<void>(m_builder.addPass<EmptyPassData>(
        "SceneClear",
        RDGPassFlags::Raster,
        [scene](RDGPassBuilder& builder, EmptyPassData&) -> void
    {
        EXPECT_TRUE(
            builder.writeRenderTarget(0u, scene, RenderTargetLoadAction::Clear, RenderTargetStoreAction::Store)
        );
    },
        [](const RDGPassExecutionContext&, const EmptyPassData&) -> void
    {
    }
    ));
    static_cast<void>(m_builder.addPass<EmptyPassData>(
        "Readback",
        RDGPassFlags::Copy | RDGPassFlags::Readback,
        [scene, sceneOut](RDGPassBuilder& builder, EmptyPassData&) -> void
    {
        EXPECT_TRUE(builder.readTexture(scene, ResourceAccess::CopySrc));
        EXPECT_TRUE(builder.writeTexture(sceneOut, ResourceAccess::CopyDest));
    },
        [scene, sceneOut](const RDGPassExecutionContext& ctx, const EmptyPassData&) -> void
    {
        ctx.cmdList.copyTexture(
            ctx.resources.getTexture(scene), ctx.resources.getTexture(sceneOut), rhi::command::CopyTextureInfo{}
        );
    }
    ));
    ASSERT_EQ(m_builder.compile(m_pool, cmdList).status, RDGCompileStatus::Success);
    ASSERT_EQ(m_builder.getCompiledGraph().livePassCount, 2u);

    constexpr gp::UInt32 kQueryCount = 4u;
    rhi::sync::RenderQueryRef queries[kQueryCount]{};
    rhi::sync::RenderQuery* queryPointers[kQueryCount]{};
    for (gp::UInt32 i = 0u; i < kQueryCount; ++i)
    {
        queries[i] = rhi::getDynamicRHI()->createRenderQuery(rhi::sync::RenderQueryType::AbsoluteTime);
        ASSERT_TRUE(queries[i].isValid());
        queryPointers[i] = queries[i].get();
    }
    m_builder.setPassTimestampQueries(queryPointers);
    ASSERT_TRUE(m_builder.execute(cmdList));
    cmdList.blockUntilGPUIdle();

    // Before/after pairs of both passes, written in execution order on one queue: the times never go backwards.
    gp::UInt64 previousMicroseconds = 0ULL;
    gp::UInt64 previousRawTicks = 0ULL;
    EXPECT_GT(rhi::getDynamicRHI()->getTimestampPeriodNanoseconds(), 0.0);
    for (gp::UInt32 i = 0u; i < kQueryCount; ++i)
    {
        gp::UInt64 microseconds = 0ULL;
        gp::UInt64 rawTicks = 0ULL;
        ASSERT_TRUE(rhi::getDynamicRHI()->getRenderQueryResult(queryPointers[i], microseconds, true)) << i;
        ASSERT_TRUE(rhi::getDynamicRHI()->getRenderQueryRawResult(queryPointers[i], rawTicks, false)) << i;
        EXPECT_GE(microseconds, previousMicroseconds) << i;
        EXPECT_GE(rawTicks, previousRawTicks) << i;
        previousMicroseconds = microseconds;
        previousRawTicks = rawTicks;
    }
    EXPECT_GT(previousMicroseconds, 0ULL);
    EXPECT_GT(previousRawTicks, 0ULL);
    EXPECT_EQ(m_builder.findTextureByName("SceneColor"), scene);
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
    EXPECT_EQ(m_vulkanErrors.m_errorCount, 0u) << m_vulkanErrors.m_lastMessage.data();
}

INSTANTIATE_TEST_SUITE_P(RDGExecuteVulkan, RDGExecuteVulkanTest, ::testing::Values(0, 1));

}   // namespace gp::rdg::tests
