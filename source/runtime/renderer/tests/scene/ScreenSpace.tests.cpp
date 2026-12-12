// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "../support/RendererTestRHI.hpp"
#include "../support/ShaderProbe.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include <gtest/gtest.h>

// Tests of `/Engine/RenderCore/scene/ScreenSpace.hlsli`, the flipped-Y NDC <-> framebuffer UV convention every pass
// projects through. The shipped HLSL runs through `ScreenSpaceProbe.hlsl`.

namespace gp::renderer::tests
{

/// @brief Corners map to the flipped-Y convention (`uv (0, 0)` is NDC `(-1, +1)`), and the two functions invert each
///        other at arbitrary points.
TEST(ScreenSpaceTest, UvAndNdcAreFlippedYInversesOnVulkan)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(rhi::kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }

    // (uv, ndc) inputs; expected (uvToNDC(uv), ndcToUV(ndc)).
    const gp::Float32 cases[5][8] = {
        {  0.0f,  0.0f, -1.0f,  1.0f, -1.0f,  1.0f,  0.0f,  0.0f }, // Top-left.
        {  1.0f,  1.0f,  1.0f, -1.0f,  1.0f, -1.0f,  1.0f,  1.0f }, // Bottom-right.
        {  0.5f,  0.5f,  0.0f,  0.0f,  0.0f,  0.0f,  0.5f,  0.5f }, // Center.
        { 0.25f, 0.75f,  0.5f,  0.5f, -0.5f, -0.5f, 0.75f, 0.25f }, // Off-center.
        {  0.1f,  0.3f, -0.8f,  0.4f, -0.8f,  0.4f,  0.1f,  0.3f }, // Round trip.
    };
    gp::Vector<gp::Float32> inputs{};
    for (const gp::Float32(&c)[8]: cases)
    {
        appendFloat4(inputs, c[0], c[1], c[2], c[3]);
    }
    ShaderProbeDesc desc{};
    desc.path = "/Engine/RendererTests/scene/ScreenSpaceProbe.hlsl";
    desc.caseCount = 5u;
    desc.inputsPerCase = 1u;
    desc.resultsPerCase = 1u;
    gp::Vector<gp::Float32> results{};
    ASSERT_TRUE(runShaderProbe(desc, inputs, results));

    for (gp::UInt32 i = 0u; i < desc.caseCount; ++i)
    {
        for (gp::UInt32 k = 0u; k < 4u; ++k)
        {
            EXPECT_NEAR(results[i * 4u + k], cases[i][4u + k], 1.0e-6f) << "case " << i << " component " << k;
        }
    }
}

}   // namespace gp::renderer::tests
