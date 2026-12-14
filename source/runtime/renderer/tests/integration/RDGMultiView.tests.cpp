// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "../support/RendererTestRHI.hpp"
#include "builder/RDGBlackboard.hpp"
#include "builder/RDGBuilder.hpp"
#include "core/ClearValueBinding.hpp"
#include "maths/vector/Vector4.hpp"
#include "memory/allocators/LinearAllocator.hpp"
#include "resources/RDGResourcePool.hpp"
#include "resources/RDGResourceResolver.hpp"
#include "resources/RDGResources.hpp"
#include "resources/Texture.hpp"   // IWYU pragma: keep
#include "resources/TextureCreateDesc.hpp"
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

using rdg::RDGPassBuilder;
using rdg::RDGPassExecutionContext;
using rdg::RDGPassFlags;
using rdg::RDGTextureHandle;
using rhi::command::RenderTargetLoadAction;
using rhi::command::RenderTargetStoreAction;
using rhi::sync::ResourceAccess;

constexpr gp::UInt32 kCascadeCount = 4u;
constexpr gp::Int32 kShadowExtent = 32;
constexpr gp::Int32 kViewExtent = 16;

/// @brief The views rendered by one graph: the main view, a split-screen player, and a planar reflection.
constexpr rdg::RDGViewId kMainView = 0u;
constexpr rdg::RDGViewId kSplitScreenView = 1u;
constexpr rdg::RDGViewId kReflectionView = 2u;
constexpr gp::UInt32 kViewCount = 3u;

/// @brief Frame-global entry published by the shadow feature and consumed by every view.
struct ShadowCascades
{
    GP_RDG_BLACKBOARD_STRUCT(ShadowCascades);

    RDGTextureHandle cascades[kCascadeCount]{};
};

/// @brief Per-view entry: each view keeps its own scene targets under the same type key.
struct ViewTargets
{
    GP_RDG_BLACKBOARD_STRUCT(ViewTargets);

    RDGTextureHandle sceneColor{};
    RDGTextureHandle sceneDepth{};
    RDGTextureHandle bloom{};
    RDGTextureHandle tonemapped{};
};

struct EmptyPassData
{};

[[nodiscard]] rhi::resource::TextureDesc makeColorDesc() noexcept
{
    return rhi::resource::TextureCreateDesc::create2D(
               "Color", kViewExtent, kViewExtent, rhi::PixelFormat::R8G8B8A8_UNorm
    )
        .setFlags(
            rhi::resource::TextureCreateFlags::RenderTargetable | rhi::resource::TextureCreateFlags::ShaderResource |
            rhi::resource::TextureCreateFlags::UAV
        )
        .setClearValue(rhi::resource::ClearValueBinding::kBlack);
}

[[nodiscard]] rhi::resource::TextureDesc makeDepthDesc(const gp::Int32 extent) noexcept
{
    return rhi::resource::TextureCreateDesc::create2D("Depth", extent, extent, rhi::PixelFormat::D32_Float)
        .setFlags(
            rhi::resource::TextureCreateFlags::DepthStencilTargetable |
            rhi::resource::TextureCreateFlags::ShaderResource
        )
        .setClearValue(rhi::resource::ClearValueBinding::kDepthOne);
}

/// @brief One graph holding four shadow cascades plus three views, on the backend named by the parameter.
class RDGMultiViewTest : public ::testing::TestWithParam<const char*>
{
protected:
    ValidationRHIScope m_rhi{};
    alignas(64) gp::Byte m_arenaStorage[256 * 1024]{};
    gp::memory::LinearAllocator m_arena{ m_arenaStorage, sizeof(m_arenaStorage), "RDGMultiViewTest" };
    rdg::RDGResourcePool m_pool;
    rdg::RDGBuilder m_builder;
    rhi::resource::TextureRef m_outputs[kViewCount]{};

    virtual void SetUp() override
    {
        if (!m_rhi.initialize(GetParam()))
        {
            GTEST_SKIP() << GetParam() << " is unavailable on this host.";
        }
        for (gp::UInt32 view = 0u; view < kViewCount; ++view)
        {
            rhi::resource::TextureCreateDesc desc =
                rhi::resource::TextureCreateDesc::create2D(
                    "ViewOutput", kViewExtent, kViewExtent, rhi::PixelFormat::R8G8B8A8_UNorm
                )
                    .setFlags(
                        rhi::resource::TextureCreateFlags::ShaderResource | rhi::resource::TextureCreateFlags::UAV
                    );
            desc.initialState = ResourceAccess::SRVGraphics;
            m_outputs[view] = rhi::command::getImmediateCommandList().createTexture(desc);
            ASSERT_NE(m_outputs[view].get(), nullptr);
        }
        m_pool.beginFrame(0ULL);
        m_builder.beginGraph(m_arena, 0ULL);
    }

    virtual void TearDown() override
    {
        m_builder.endGraph();
        static_cast<void>(m_pool.endFrame());
        m_pool.shutdown();
        for (rhi::resource::TextureRef& output: m_outputs)
        {
            output = nullptr;
        }
        m_rhi.shutdown();
    }

    /// @brief Shadow feature: renders each cascade in its own depth-only pass and publishes them globally.
    void addShadowCascades() noexcept
    {
        ShadowCascades& shadows = m_builder.getBlackboard().create<ShadowCascades>();
        for (gp::UInt32 cascade = 0u; cascade < kCascadeCount; ++cascade)
        {
            const RDGTextureHandle depth = m_builder.createTexture("ShadowCascade", makeDepthDesc(kShadowExtent));
            shadows.cascades[cascade] = depth;
            static_cast<void>(m_builder.addPass<EmptyPassData>(
                "ShadowDepth",
                RDGPassFlags::Raster,
                [depth](RDGPassBuilder& builder, EmptyPassData&) -> void
            {
                EXPECT_TRUE(builder.writeDepthStencil(
                    depth,
                    RenderTargetLoadAction::Clear,
                    RenderTargetStoreAction::Store,
                    RenderTargetLoadAction::NoAction,
                    RenderTargetStoreAction::NoAction,
                    rhi::resource::ExclusiveDepthStencil::kDepthWriteStencilNop
                ));
            },
                [](const RDGPassExecutionContext&, const EmptyPassData&) -> void
            {
            }
            ));
        }
    }

    /// @brief View feature: knows only its `viewId`, finds the cascades and its own targets through the blackboard.
    void addView(const rdg::RDGViewId viewId) noexcept
    {
        rdg::RDGBlackboard& blackboard = m_builder.getBlackboard();
        ViewTargets& targets = blackboard.createForView<ViewTargets>(viewId);
        targets.sceneColor = m_builder.createTexture("SceneColor", makeColorDesc());
        targets.sceneDepth = m_builder.createTexture("SceneDepth", makeDepthDesc(kViewExtent));
        targets.bloom = m_builder.createTexture("Bloom", makeColorDesc());
        targets.tonemapped = m_builder.createTexture("Tonemapped", makeColorDesc());

        const ShadowCascades shadows = blackboard.get<ShadowCascades>();
        const ViewTargets view = targets;
        static_cast<void>(m_builder.addPass<EmptyPassData>(
            "BasePass",
            RDGPassFlags::Raster,
            [view, shadows](RDGPassBuilder& builder, EmptyPassData&) -> void
        {
            EXPECT_TRUE(builder.writeRenderTarget(
                0u, view.sceneColor, RenderTargetLoadAction::Clear, RenderTargetStoreAction::Store
            ));
            EXPECT_TRUE(builder.writeDepthStencil(
                view.sceneDepth,
                RenderTargetLoadAction::Clear,
                RenderTargetStoreAction::NoAction,
                RenderTargetLoadAction::NoAction,
                RenderTargetStoreAction::NoAction,
                rhi::resource::ExclusiveDepthStencil::kDepthWriteStencilNop
            ));
            for (const RDGTextureHandle cascade: shadows.cascades)
            {
                EXPECT_TRUE(builder.readTexture(cascade, ResourceAccess::SRVGraphicsPixel));
            }
        },
            [](const RDGPassExecutionContext&, const EmptyPassData&) -> void
        {
        }
        ));
        addComputeStep("Bloom", view.sceneColor, view.bloom);
        addComputeStep("Tonemap", view.bloom, view.tonemapped);

        const RDGTextureHandle output =
            m_builder.importExternalTexture("ViewOutput", m_outputs[viewId].get(), ResourceAccess::SRVGraphics);
        addComputeStep("Composite", view.tonemapped, output);
    }

    /// @brief Adds a compute pass reading `source` and clearing `destination` through a UAV.
    void addComputeStep(const char* const name, const RDGTextureHandle source, const RDGTextureHandle destination)
    {
        const rdg::RDGUAVHandle uav = m_builder.createUAV(
            destination,
            rhi::view::ViewDesc::createTextureUAV()
                .setDimension(rhi::resource::TextureDimension::Texture2D)
                .asViewDesc()
        );
        static_cast<void>(m_builder.addPass<EmptyPassData>(
            name,
            RDGPassFlags::Compute,
            [source, destination](RDGPassBuilder& builder, EmptyPassData&) -> void
        {
            EXPECT_TRUE(builder.readTexture(source, ResourceAccess::SRVCompute));
            EXPECT_TRUE(builder.writeTexture(destination, ResourceAccess::UAVCompute));
        },
            [uav](const RDGPassExecutionContext& ctx, const EmptyPassData&) -> void
        {
            ctx.cmdList.clearUAVFloat(
                ctx.resources.getUAV(uav), gp::math::Vector4<gp::Float32>(0.0f, 0.0f, 0.0f, 1.0f)
            );
        }
        ));
    }
};

}   // namespace

TEST_P(RDGMultiViewTest, CascadesAndThreeViewsShareOneGraphWithIsolatedBlackboardKeysAndAliasing)
{
    addShadowCascades();
    for (const rdg::RDGViewId view: { kMainView, kSplitScreenView, kReflectionView })
    {
        addView(view);
    }

    // Per-view keys: the same type resolves to a different entry per view, and never to a frame-global one.
    const rdg::RDGBlackboard& blackboard = m_builder.getBlackboard();
    EXPECT_EQ(blackboard.tryGet<ViewTargets>(), nullptr);
    EXPECT_EQ(blackboard.tryGetForView<ShadowCascades>(kMainView), nullptr);
    const ViewTargets* const main = blackboard.tryGetForView<ViewTargets>(kMainView);
    const ViewTargets* const split = blackboard.tryGetForView<ViewTargets>(kSplitScreenView);
    const ViewTargets* const reflection = blackboard.tryGetForView<ViewTargets>(kReflectionView);
    ASSERT_NE(main, nullptr);
    ASSERT_NE(split, nullptr);
    ASSERT_NE(reflection, nullptr);
    EXPECT_NE(main->sceneColor, split->sceneColor);
    EXPECT_NE(split->sceneColor, reflection->sceneColor);
    EXPECT_NE(main->sceneDepth, reflection->sceneDepth);

    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    const rdg::RDGCompileResult result = m_builder.compile(m_pool, cmdList);
    ASSERT_EQ(result.status, rdg::RDGCompileStatus::Success);
    constexpr gp::UInt32 kPassesPerView = 4u;
    EXPECT_EQ(result.livePassCount, kCascadeCount + kViewCount * kPassesPerView) << "Nothing may be culled.";

    // Every cascade is shared by every view, so it stays physically distinct from the others.
    const ShadowCascades& shadows = blackboard.get<ShadowCascades>();
    for (gp::UInt32 lhs = 0u; lhs < kCascadeCount; ++lhs)
    {
        for (gp::UInt32 rhs = lhs + 1u; rhs < kCascadeCount; ++rhs)
        {
            EXPECT_NE(
                m_builder.getTextureNode(shadows.cascades[lhs])->physicalTexture,
                m_builder.getTextureNode(shadows.cascades[rhs])->physicalTexture
            );
        }
    }

    // A view's scene color is dead before its tonemapped target is born, so aliasing must reclaim memory.
    if (rhi::getRHIGlobals().supportsTransientResourceAliasing)
    {
        EXPECT_GT(result.transientRequestedBytes, 0ULL);
        EXPECT_LT(result.transientAliasedBytes, result.transientRequestedBytes);
    }
    else
    {
        EXPECT_EQ(result.transientRequestedBytes, 0ULL);
    }

    ASSERT_TRUE(m_builder.execute(cmdList));
    cmdList.immediateFlush();
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

INSTANTIATE_TEST_SUITE_P(
    Backends, RDGMultiViewTest, ::testing::Values(rhi::kNullRHIModuleName.data(), kVulkanRHIModuleName.data())
);

}   // namespace gp::renderer::tests
