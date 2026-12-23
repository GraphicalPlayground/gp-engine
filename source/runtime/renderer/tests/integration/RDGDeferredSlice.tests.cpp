// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "../support/RendererTestRHI.hpp"
#include "builder/RDGBuilder.hpp"
#include "deferred/DeferredRenderer.hpp"
#include "execution/RDGHost.hpp"
#include "hotreload/RDGPassRegistry.hpp"
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

constexpr gp::StringView kFeatureName = "renderer/deferred";

[[nodiscard]] gp::modules::IModule* createDeferredRenderer(
    gp::memory::Malloc* const hostMalloc, gp::memory::Malloc** const outBoundShadowMalloc
) noexcept
{
    if (outBoundShadowMalloc != nullptr)
    {
        *outBoundShadowMalloc = hostMalloc;
    }
    return new DeferredRenderer();
}

void destroyDeferredRenderer(gp::modules::IModule* const module) noexcept
{
    delete module;
}

/// @brief `DeferredRenderer` registered as a static feature module of an `RDGHost`, on the backend named by the
///        parameter. The null backend presents to a headless swapchain; Vulkan runs without a viewport.
class RDGDeferredSliceTest : public ::testing::TestWithParam<const char*>
{
protected:
    ValidationRHIScope m_rhi{};
    gp::rdg::RDGHost m_host;
    bool m_hasViewport{ false };

    virtual void SetUp() override
    {
        if (!m_rhi.initialize(GetParam()))
        {
            GTEST_SKIP() << GetParam() << " is unavailable on this host.";
        }
        m_hasViewport = gp::StringView(GetParam()) == rhi::kNullRHIModuleName;

        gp::rdg::RDGHostDesc desc{};
        desc.width = 320u;
        desc.height = 180u;
        desc.backBufferFormat = rhi::PixelFormat::B8G8R8A8_UNorm;
        desc.createViewport = m_hasViewport;
        ASSERT_TRUE(m_host.initialize(desc));
        ASSERT_TRUE(m_rhi.getModuleManager().registerStaticModule(
            kFeatureName, &createDeferredRenderer, &destroyDeferredRenderer
        ));
    }

    virtual void TearDown() override
    {
        m_host.shutdown();
        static_cast<void>(m_rhi.getModuleManager().unloadModule(kFeatureName, gp::modules::ModuleShutdownPhase::Exit));
        m_rhi.shutdown();
    }

    [[nodiscard]] DeferredRenderer* addRenderer() noexcept
    {
        return static_cast<DeferredRenderer*>(m_host.addFeatureModule(m_rhi.getModuleManager(), kFeatureName));
    }

    [[nodiscard]] static gp::rdg::RDGPassHandle findPass(const gp::rdg::RDGBuilder& builder, const char* const name)
    {
        for (gp::UInt32 i = 0u; i < builder.getPassCount(); ++i)
        {
            const gp::rdg::RDGPassHandle pass = gp::rdg::RDGPassHandle::make(i, builder.getGraphEpoch());
            if (builder.getPassNode(pass)->name == gp::Name(name))
            {
                return pass;
            }
        }
        return {};
    }
};

}   // namespace

TEST_P(RDGDeferredSliceTest, DepthGBufferAsyncCullLightingTonemapReachTheSwapchain)
{
    DeferredRenderer* const renderer = addRenderer();
    ASSERT_NE(renderer, nullptr);
    renderer->getRendererSettings() = DeferredRendererSettings{ 64u, 48u };
    renderer->getRendererSettings().useVisibilityBuffer = false;   // Checks the legacy GBuffer passes by name.
    EXPECT_EQ(
        m_host.getPassRegistry().getPassCount(gp::rdg::RDGHost::makeFeatureId(kFeatureName)),
        DeferredRenderer::kFeatureStageCount
    );

    // `beginFrame()` runs the feature's callback; inspect the graph before the host compiles it for real.
    gp::rdg::RDGBuilder& builder = m_host.beginFrame();
    EXPECT_EQ(m_host.getBackBuffer().isValid(), m_hasViewport);
    ASSERT_EQ(builder.getPassCount(), DeferredRenderer::kPassCount);
    const gp::rdg::RDGCompileResult result = builder.compile();
    ASSERT_EQ(result.status, gp::rdg::RDGCompileStatus::Success);
    EXPECT_EQ(result.livePassCount, DeferredRenderer::kPassCount) << "The swapchain (or NeverCull) keeps every pass.";

    const gp::rdg::RDGPassHandle sceneUpload = findPass(builder, "SceneUpload");
    const gp::rdg::RDGPassHandle sceneScatter = findPass(builder, "SceneScatterUpload");
    const gp::rdg::RDGPassHandle instanceCull = findPass(builder, "InstanceCull");
    const gp::rdg::RDGPassHandle shadow0 = findPass(builder, "ShadowCascade0");
    const gp::rdg::RDGPassHandle shadow1 = findPass(builder, "ShadowCascade1");
    const gp::rdg::RDGPassHandle shadow2 = findPass(builder, "ShadowCascade2");
    const gp::rdg::RDGPassHandle shadow3 = findPass(builder, "ShadowCascade3");
    const gp::rdg::RDGPassHandle skyIBL = findPass(builder, "AtmosphereSkyCapture");
    const gp::rdg::RDGPassHandle depthPrePass = findPass(builder, "DepthPrePass");
    const gp::rdg::RDGPassHandle buildHzbPass1 = findPass(builder, "BuildHZBPass1");
    const gp::rdg::RDGPassHandle instanceCullPass2 = findPass(builder, "InstanceCullPass2");
    const gp::rdg::RDGPassHandle depthPrePass2 = findPass(builder, "DepthPrePassPass2");
    const gp::rdg::RDGPassHandle buildHzb = findPass(builder, "BuildHZB");
    const gp::rdg::RDGPassHandle gbuffer = findPass(builder, "GBuffer");
    const gp::rdg::RDGPassHandle velocity = findPass(builder, "Velocity");
    const gp::rdg::RDGPassHandle rasterLights = findPass(builder, "RasterLights");
    const gp::rdg::RDGPassHandle gridCount = findPass(builder, "LightGridCount");
    const gp::rdg::RDGPassHandle gridPrefixSum = findPass(builder, "LightGridPrefixSum");
    const gp::rdg::RDGPassHandle gridScatter = findPass(builder, "LightGridScatter");
    const gp::rdg::RDGPassHandle bentNormalAo = findPass(builder, "ScreenSpaceBentNormalAO");
    const gp::rdg::RDGPassHandle lighting = findPass(builder, "DeferredLighting");
    const gp::rdg::RDGPassHandle taa = findPass(builder, "TAA");
    const gp::rdg::RDGPassHandle histClear = findPass(builder, "ClearBufferUAV");
    const gp::rdg::RDGPassHandle hist = findPass(builder, "LuminanceHistogram");
    const gp::rdg::RDGPassHandle autoExposure = findPass(builder, "AutoExposure");
    const gp::rdg::RDGPassHandle bloomDown = findPass(builder, "BloomDownsample");
    const gp::rdg::RDGPassHandle bloomUp = findPass(builder, "BloomUpsample");
    const gp::rdg::RDGPassHandle localExposure = findPass(builder, "LocalExposureBlur");
    const gp::rdg::RDGPassHandle tonemap = findPass(builder, "Tonemap");
    ASSERT_TRUE(sceneUpload.isValid() && sceneScatter.isValid());
    ASSERT_TRUE(instanceCull.isValid() && buildHzbPass1.isValid() && instanceCullPass2.isValid());
    ASSERT_TRUE(depthPrePass2.isValid() && buildHzb.isValid());
    ASSERT_TRUE(shadow0.isValid() && shadow1.isValid() && shadow2.isValid() && shadow3.isValid());
    ASSERT_TRUE(skyIBL.isValid() && depthPrePass.isValid() && gbuffer.isValid() && velocity.isValid());
    ASSERT_TRUE(rasterLights.isValid() && gridCount.isValid() && gridPrefixSum.isValid() && gridScatter.isValid());
    ASSERT_TRUE(bentNormalAo.isValid() && lighting.isValid());
    ASSERT_TRUE(taa.isValid() && histClear.isValid() && hist.isValid() && autoExposure.isValid());
    ASSERT_TRUE(bloomDown.isValid() && bloomUp.isValid() && localExposure.isValid() && tonemap.isValid());

    const gp::rdg::RDGCompiledGraph& graph = builder.getCompiledGraph();
    EXPECT_EQ(graph.passOrder[DeferredRenderer::kPassCount - 1u], tonemap.getIndex());
    for (gp::UInt32 slot = 0u; slot < 4u; ++slot)
    {
        EXPECT_TRUE(builder.getPassNode(gbuffer)->colorTargets[slot].isValid()) << "G-buffer MRT slot " << slot;
    }

    // GPU Scene: the dirty-instance copy feeds the scatter, which writes the persistent buffers InstanceCull reads.
    EXPECT_EQ(builder.getPassNode(sceneUpload)->waveLevel, 0u);
    EXPECT_TRUE(builder.getPassDependents(sceneUpload).contains(sceneScatter.getIndex()));
    EXPECT_TRUE(builder.getPassDependents(sceneScatter).contains(instanceCull.getIndex()));

    // GPU-driven culling + Hi-Z pyramid: InstanceCull runs right after the scatter on AsyncCompute and feeds indirect
    // draw args to all shadow cascades, DepthPrePass, GBuffer, and Velocity; BuildHZB runs on AsyncCompute after
    // DepthPrePass.
    const gp::UInt32 cullWave = builder.getPassNode(instanceCull)->waveLevel;
    EXPECT_EQ(cullWave, builder.getPassNode(sceneScatter)->waveLevel + 1u);
    EXPECT_NE(
        builder.getPassNode(instanceCull)->flags & gp::rdg::RDGPassFlags::AsyncCompute, gp::rdg::RDGPassFlags::None
    );
    EXPECT_NE(builder.getPassNode(buildHzb)->flags & gp::rdg::RDGPassFlags::AsyncCompute, gp::rdg::RDGPassFlags::None);
    EXPECT_TRUE(builder.getPassDependents(instanceCull).contains(depthPrePass.getIndex()));
    EXPECT_TRUE(builder.getPassDependents(depthPrePass).contains(buildHzbPass1.getIndex()));
    EXPECT_TRUE(builder.getPassDependents(buildHzbPass1).contains(instanceCullPass2.getIndex()));
    EXPECT_TRUE(builder.getPassDependents(instanceCullPass2).contains(depthPrePass2.getIndex()));
    EXPECT_TRUE(builder.getPassDependents(depthPrePass2).contains(buildHzb.getIndex()));
    EXPECT_TRUE(builder.getPassDependents(depthPrePass2).contains(gbuffer.getIndex()));
    EXPECT_TRUE(builder.getPassDependents(depthPrePass2).contains(velocity.getIndex()));
    const gp::rdg::RDGTextureHandle hzbHandle = builder.findTextureByName("HZB");
    ASSERT_TRUE(hzbHandle.isValid());
    const gp::rdg::RDGTextureNode* const hzbNode = builder.getTextureNode(hzbHandle);
    ASSERT_NE(hzbNode, nullptr);
    EXPECT_EQ(hzbNode->desc.extent.x, static_cast<gp::Int32>(computeHzbExtent(64u)));
    EXPECT_EQ(hzbNode->desc.extent.y, static_cast<gp::Int32>(computeHzbExtent(48u)));
    EXPECT_EQ(hzbNode->desc.numMips, static_cast<gp::UInt8>(computeHzbMipCount(64u, 32u)));
    EXPECT_TRUE(builder.getPassDependents(sceneUpload).contains(buildHzbPass1.getIndex()));

    // Feature 1: All four shadow cascades are independent views one wave after InstanceCull, feeding lighting.
    for (const gp::rdg::RDGPassHandle cascade: { shadow0, shadow1, shadow2, shadow3 })
    {
        EXPECT_EQ(builder.getPassNode(cascade)->waveLevel, cullWave + 1u);
        EXPECT_TRUE(builder.getPassDependents(instanceCull).contains(cascade.getIndex()));
        EXPECT_TRUE(builder.getPassDependents(cascade).contains(lighting.getIndex()));
    }

    // Feature 2: Velocity runs after DepthPrePassPass2 and feeds TAA alongside DeferredLighting.
    EXPECT_TRUE(builder.getPassDependents(depthPrePass2).contains(velocity.getIndex()));
    EXPECT_TRUE(builder.getPassDependents(velocity).contains(taa.getIndex()));
    EXPECT_TRUE(builder.getPassDependents(lighting).contains(taa.getIndex()));

    // Feature 3: Async SkyIBL + ScreenSpaceBentNormalAO feed DeferredLighting; the froxel light grid overlaps GBuffer.
    EXPECT_NE(builder.getPassNode(skyIBL)->flags & gp::rdg::RDGPassFlags::AsyncCompute, gp::rdg::RDGPassFlags::None);
    for (const gp::rdg::RDGPassHandle gridPass: { gridCount, gridPrefixSum, gridScatter })
    {
        EXPECT_NE(
            builder.getPassNode(gridPass)->flags & gp::rdg::RDGPassFlags::AsyncCompute, gp::rdg::RDGPassFlags::None
        );
    }
    EXPECT_NE(
        builder.getPassNode(bentNormalAo)->flags & gp::rdg::RDGPassFlags::AsyncCompute, gp::rdg::RDGPassFlags::None
    );
    EXPECT_FALSE(builder.getPassDependents(gbuffer).contains(gridCount.getIndex()));
    EXPECT_FALSE(builder.getPassDependents(gridScatter).contains(gbuffer.getIndex()));
    EXPECT_TRUE(builder.getPassDependents(rasterLights).contains(gridCount.getIndex()));
    EXPECT_TRUE(builder.getPassDependents(gridCount).contains(gridPrefixSum.getIndex()));
    EXPECT_TRUE(builder.getPassDependents(gridPrefixSum).contains(gridScatter.getIndex()));
    EXPECT_TRUE(builder.getPassDependents(skyIBL).contains(lighting.getIndex()));
    EXPECT_TRUE(builder.getPassDependents(bentNormalAo).contains(lighting.getIndex()));
    EXPECT_TRUE(builder.getPassDependents(gbuffer).contains(lighting.getIndex()));
    EXPECT_TRUE(builder.getPassDependents(gridScatter).contains(lighting.getIndex()));
    EXPECT_TRUE(builder.getPassDependents(rasterLights).contains(lighting.getIndex()));

    // Histogram, auto-exposure, local exposure and bloom all run on the async compute queue and join into Tonemap.
    const gp::rdg::RDGPassHandle asyncPasses[3] = { bloomDown, bloomUp, localExposure };
    for (const gp::rdg::RDGPassHandle pass: asyncPasses)
    {
        EXPECT_NE(builder.getPassNode(pass)->flags & gp::rdg::RDGPassFlags::AsyncCompute, gp::rdg::RDGPassFlags::None);
    }
    EXPECT_TRUE(builder.getPassDependents(localExposure).contains(tonemap.getIndex()));
    EXPECT_NE(builder.getPassNode(histClear)->flags & gp::rdg::RDGPassFlags::AsyncCompute, gp::rdg::RDGPassFlags::None);
    EXPECT_NE(builder.getPassNode(hist)->flags & gp::rdg::RDGPassFlags::AsyncCompute, gp::rdg::RDGPassFlags::None);
    EXPECT_NE(
        builder.getPassNode(autoExposure)->flags & gp::rdg::RDGPassFlags::AsyncCompute, gp::rdg::RDGPassFlags::None
    );
    EXPECT_TRUE(builder.getPassDependents(histClear).contains(hist.getIndex()));
    EXPECT_TRUE(builder.getPassDependents(taa).contains(hist.getIndex()));
    EXPECT_TRUE(builder.getPassDependents(hist).contains(autoExposure.getIndex()));
    EXPECT_TRUE(builder.getPassDependents(autoExposure).contains(tonemap.getIndex()));
    EXPECT_TRUE(builder.getPassDependents(taa).contains(bloomDown.getIndex()));
    // Six levels down, five blends back up: the first downsample feeds the last blend, which feeds Tonemap.
    const gp::rdg::RDGPassHandle lastBloomUp =
        gp::rdg::RDGPassHandle::make(tonemap.getIndex() - 1u, builder.getGraphEpoch());
    EXPECT_TRUE(builder.getPassDependents(bloomDown).contains(lastBloomUp.getIndex()));
    EXPECT_TRUE(builder.getPassDependents(lastBloomUp).contains(tonemap.getIndex()));

    // Frame 0 executes and extracts TAA + exposure histories; frames 1..3 re-import and rotate them.
    EXPECT_TRUE(m_host.endFrame(nullptr, m_hasViewport));
    for (gp::UInt32 frame = 0u; frame < 3u; ++frame)
    {
        EXPECT_TRUE(m_host.renderFrame(nullptr, nullptr, nullptr, m_hasViewport)) << "frame " << frame;
    }
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

TEST_P(RDGDeferredSliceTest, ResolutionChangeInvalidatesAndRebuildsTaaHistory)
{
    DeferredRenderer* const renderer = addRenderer();
    ASSERT_NE(renderer, nullptr);
    renderer->getRendererSettings() = DeferredRendererSettings{ 64u, 48u };
    EXPECT_TRUE(m_host.renderFrame(nullptr, nullptr, nullptr, m_hasViewport));
    EXPECT_TRUE(m_host.renderFrame(nullptr, nullptr, nullptr, m_hasViewport));

    // Resize triggers history release and clean re-extraction at the new extent.
    renderer->getRendererSettings().renderWidth = 96u;
    renderer->getRendererSettings().renderHeight = 64u;
    EXPECT_TRUE(m_host.renderFrame(nullptr, nullptr, nullptr, m_hasViewport));
    EXPECT_TRUE(m_host.renderFrame(nullptr, nullptr, nullptr, m_hasViewport));
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

TEST_P(RDGDeferredSliceTest, HotReloadKeepsSettingsAndKeepsRendering)
{
    DeferredRenderer* const before = addRenderer();
    ASSERT_NE(before, nullptr);
    before->getRendererSettings() = DeferredRendererSettings{ 96u, 64u };
    EXPECT_TRUE(m_host.renderFrame(nullptr, nullptr, nullptr, m_hasViewport));

    DeferredRenderer* const after =
        static_cast<DeferredRenderer*>(m_host.reloadFeatureModule(m_rhi.getModuleManager(), kFeatureName));
    ASSERT_NE(after, nullptr);
    EXPECT_EQ(after->getRendererSettings().renderWidth, 96u);
    EXPECT_EQ(after->getRendererSettings().renderHeight, 64u);
    EXPECT_EQ(
        m_host.getPassRegistry().getPassCount(gp::rdg::RDGHost::makeFeatureId(kFeatureName)),
        DeferredRenderer::kFeatureStageCount
    );

    EXPECT_TRUE(m_host.renderFrame(nullptr, nullptr, nullptr, m_hasViewport));
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

INSTANTIATE_TEST_SUITE_P(
    Backends, RDGDeferredSliceTest, ::testing::Values(rhi::kNullRHIModuleName.data(), kVulkanRHIModuleName.data())
);

}   // namespace gp::renderer::tests
