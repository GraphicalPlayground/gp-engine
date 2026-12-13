// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "../support/DeferredFrameHarness.hpp"
#include "../support/GoldenImage.hpp"
#include "../support/RendererTestRHI.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "device/RHIGlobals.hpp"
#include "memory/pointers/UniquePtr.hpp"
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

/// @brief One golden case: a buffer view of the reference scene.
struct ProductionFrameCase
{
    /// @brief View the renderer outputs.
    BufferVisualization visualization{ BufferVisualization::Off };

    /// @brief Golden file stem.
    const char* name{ nullptr };

    /// @brief Fewest distinct colors a correct frame shows; a missing or garbage-bound input collapses the image.
    gp::UInt32 minDistinctColors{ 2u };

    /// @brief Graph texture shown by the texture inspector instead of the frame, or null.
    const char* inspectTexture{ nullptr };
    /// @brief True to replace the lit frame by the live path tracer (needs inline ray tracing).
    bool enablesPathTracing{ false };
    /// @brief True to run the shader print overlay passes on top of the output.
    bool enablesShaderPrint{ false };
    /// @brief Golden file stem when it differs from `name`, or null.
    const char* golden{ nullptr };
};

/// @brief Frames rendered before the readback: lets TAA and auto-exposure settle.
constexpr gp::UInt32 kSettleFrameCount = 8u;

/// @brief Renders the reference scene through the production `DeferredRenderer` with every shipped shader, on Vulkan.
/// @details The end-to-end check of the shader parameter migration (P2.6): each pass binds by the names its compiled
///          shader reflects, `ValidationRHI` checks every bind against the shader's validation data, and the pixels
///          are compared with goldens recorded from the previous build.
class DeferredProductionFrameTest : public ::testing::TestWithParam<ProductionFrameCase>
{
protected:
    ValidationRHIScope m_rhi{};

    /// @brief Created once the RHI is up: its resource manager allocates GPU buffers on construction.
    gp::UniquePtr<DeferredFrameHarness> m_harness{};

    virtual void SetUp() override
    {
        if (!m_rhi.initialize(kVulkanRHIModuleName))
        {
            GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
        }
        m_harness = gp::makeUnique<DeferredFrameHarness>();
        ASSERT_TRUE(m_harness->initialize(m_rhi.getModuleManager()));
        m_harness->buildReferenceScene();
    }

    virtual void TearDown() override
    {
        m_harness.reset();
        m_rhi.shutdown();
    }
};

}   // namespace

TEST_P(DeferredProductionFrameTest, MatchesGoldenWithoutValidationErrors)
{
    const ProductionFrameCase& frameCase = GetParam();
    RenderView& view = m_harness->getView();
    view.visualization = frameCase.visualization;
    if (frameCase.inspectTexture != nullptr)
    {
        view.debugInspectTexture = gp::Name(frameCase.inspectTexture);
    }
    if (frameCase.enablesPathTracing)
    {
        const gp::rhi::RHIGlobals& globals = gp::rhi::getRHIGlobals();
        if (!globals.rayTracing.supported || !globals.rayTracing.supportsInlineRayTracing)
        {
            GTEST_SKIP() << "Inline ray tracing unavailable on this device.";
        }
        m_harness->getSettings().enablePathTracing = true;
    }
    m_harness->getSettings().enableShaderPrint = frameCase.enablesShaderPrint;
    const char* const golden = (frameCase.golden != nullptr) ? frameCase.golden : frameCase.name;

    ASSERT_TRUE(m_harness->renderFrames(kSettleFrameCount));
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();

    gp::Vector<gp::UInt8> rgba{};
    ASSERT_TRUE(m_harness->readbackColor(rgba));
    const gp::ConstVectorView<gp::UInt8> pixels(rgba.data(), rgba.size());
    EXPECT_GE(countDistinctColors(pixels, frameCase.minDistinctColors), frameCase.minDistinctColors)
        << frameCase.name << " rendered a flat image.";

    GoldenComparison comparison{};
    ASSERT_TRUE(compareWithGolden(
        golden, pixels, DeferredFrameHarness::kWidth, DeferredFrameHarness::kHeight, GoldenTolerance{}, comparison
    ));
    if (comparison.isRecorded)
    {
        GTEST_LOG_(INFO) << "Recorded a new golden for " << frameCase.name << ".";
    }
    EXPECT_TRUE(comparison.isMatch) << frameCase.name << ": " << comparison.differingPixelCount
                                    << " pixels differ (max channel delta " << comparison.maxChannelDelta
                                    << "); see .cache/renderer-golden/" << golden << ".diff.png";
}

INSTANTIATE_TEST_SUITE_P(
    BufferViews,
    DeferredProductionFrameTest,
    ::testing::Values(
        ProductionFrameCase{ BufferVisualization::Off, "Lit", 64u },
        ProductionFrameCase{ BufferVisualization::Overview, "Overview", 64u },
        ProductionFrameCase{ BufferVisualization::BaseColor, "BaseColor", 4u },
        ProductionFrameCase{ BufferVisualization::WorldNormal, "WorldNormal", 4u },
        ProductionFrameCase{ BufferVisualization::SceneDepth, "SceneDepth", 16u },
        ProductionFrameCase{ BufferVisualization::MetallicRoughness, "MetallicRoughness", 3u },
        ProductionFrameCase{ BufferVisualization::LightTiles, "LightTiles", 2u },
        ProductionFrameCase{ BufferVisualization::SSAO, "SSAO", 8u },
        ProductionFrameCase{ BufferVisualization::Bloom, "Bloom", 2u },
        ProductionFrameCase{ BufferVisualization::ShadowMask, "ShadowMask", 2u },
        // shortcut: no selection-outline case, the mask resolves cluster IDs and harness meshes carry no meshlets;
        // add one once the harness uploads cooked meshes.
        ProductionFrameCase{ BufferVisualization::Off, "InspectSceneDepth", 8u, "SceneDepth" },
        ProductionFrameCase{ BufferVisualization::Off, "PathTracing", 64u, nullptr, true },
        // Nothing prints in production yet: the overlay passes run, bind and composite without changing a pixel.
        ProductionFrameCase{ BufferVisualization::Off, "ShaderPrintEmpty", 64u, nullptr, false, true, "Lit" }
    ),
    [](const ::testing::TestParamInfo<ProductionFrameCase>& info) -> std::string
{
    return info.param.name;
}
);

}   // namespace gp::renderer::tests
