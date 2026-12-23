// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "../support/RendererTestRHI.hpp"
#include "../support/ShaderProbe.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "maths/vector/Vector3.hpp"
#include <gtest/gtest.h>

// Tests of the normal rules every shading pass shares: `transformTangentFrame` (`RenderCoreLayouts.hlsli`) and
// `materials/ShadingNormal.hlsli`, run through `ShadingNormalProbe.hlsl`.

namespace gp::renderer::tests
{

TEST(ShadingNormalTest, FramesSurviveMirrorsUnevenScalesAndBackFacesOnVulkan)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(rhi::kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }

    // Rows of: identity, mirror in X, turned with an uneven scale, the same mirrored in Z.
    const math::Vector3F rows[4][3]{
        {  { 1.0f, 0.0f, 0.0f },  { 0.0f, 1.0f, 0.0f },   { 0.0f, 0.0f, 1.0f } },
        { { -1.0f, 0.0f, 0.0f },  { 0.0f, 1.0f, 0.0f },   { 0.0f, 0.0f, 1.0f } },
        {  { 2.0f, 0.0f, 0.6f },  { 0.0f, 0.5f, 0.3f },  { -1.0f, 0.2f, 1.0f } },
        { { 2.0f, 0.0f, -0.6f }, { 0.0f, 0.5f, -0.3f }, { -1.0f, 0.2f, -1.0f } },
    };
    gp::Vector<Float32> inputs{};
    for (const math::Vector3F(&transform)[3]: rows)
    {
        for (const math::Vector3F& row: transform)
        {
            appendFloat4(inputs, row.x, row.y, row.z, 5.0f);
        }
    }
    ShaderProbeDesc desc{};
    desc.path = "/Engine/RendererTests/materials/ShadingNormalProbe.hlsl";
    desc.caseCount = 4u;
    desc.inputsPerCase = 3u;
    desc.resultsPerCase = 3u;
    gp::Vector<Float32> results{};
    ASSERT_TRUE(runShaderProbe(desc, inputs, results));

    for (UInt32 i = 0u; i < desc.caseCount; ++i)
    {
        SCOPED_TRACE(i);
        const Float32* const r = &results[static_cast<USize>(i) * 12u];
        const math::Vector3F(&m)[3] = rows[i];
        const math::Vector3F tangent(m[0].x, m[1].x, m[2].x);
        const math::Vector3F bitangent(m[0].y, m[1].y, m[2].y);
        const math::Vector3F outward(m[0].z, m[1].z, m[2].z);
        const math::Vector3F normal(r[0], r[1], r[2]);

        EXPECT_NEAR(normal.length(), 1.0f, 1.0e-4f);
        EXPECT_NEAR(normal.dot(tangent), 0.0f, 1.0e-4f);
        EXPECT_NEAR(normal.dot(bitangent), 0.0f, 1.0e-4f);
        EXPECT_GT(normal.dot(outward), 0.0f);
        // The shaders rebuild the bitangent as `cross(N, T) * sign`: it must follow the surface's own +V direction.
        EXPECT_GT(normal.cross(tangent).dot(bitangent) * r[3], 0.0f);

        // From behind, the whole normal turns over, whatever the winding.
        EXPECT_NEAR(math::Vector3F(r[4], r[5], r[6]).dot(normal), -1.0f, 1.0e-4f);
        EXPECT_FLOAT_EQ(r[7], 1.0f);

        EXPECT_FLOAT_EQ(r[8], 0.0f);
        EXPECT_FLOAT_EQ(r[9], 1.0f);
        EXPECT_FLOAT_EQ(r[10], 1.0f);
        EXPECT_FLOAT_EQ(r[11], 1.0f);
    }
}

}   // namespace gp::renderer::tests
