// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "../support/RendererTestRHI.hpp"
#include "../support/ShaderProbe.hpp"
#include "containers/arrays/Vector.hpp"
#include "maths/base/Arithmetic.hpp"
#include <cmath>
#include <gtest/gtest.h>

// Tests of `/Engine/RenderCore/lighting/ShadowSampling.hlsli`, the cascaded sun shadow lookup of every raster shading
// pass. The shipped HLSL runs through `ShadowSamplingProbe.hlsl` over four hand-built 8x8 cascades; the CPU functions
// below restate its formulas as the oracle.
//
// Light: orthographic, looking down -Y. Cascade `c` maps world `(x, z)` to NDC `(x, z) * s_c` with
// `s_c = 1 / (4 * 2^c)`, and depth to `0.5 + 0.1 * y` (Reverse-Z: higher is nearer the light).

namespace gp::renderer::tests
{

namespace
{

constexpr gp::UInt32 kCascadeCount = 4u;
constexpr gp::UInt32 kMapSize = 8u;
constexpr gp::UInt32 kInputsPerCase = 5u + 4u * kCascadeCount;
constexpr gp::UInt32 kResultsPerCase = 2u;
constexpr gp::Float32 kSplits[4] = { 4.0f, 8.0f, 16.0f, 32.0f };
constexpr gp::Float32 kOccluderDepth = 0.9f;   // An occluder at y = 4.
constexpr gp::Float32 kEmptyDepth = 0.0f;      // Far plane: nothing occludes.

/// @brief Depth texel of the test cascades: cascade 0 occluded on its left half, cascade 1 fully occluded, cascade 2
///        empty, cascade 3 a mid occluder at y = 2.
/// @param[in] cascade Cascade index.
/// @param[in] x Texel column.
/// @return Reverse-Z depth.
[[nodiscard]] gp::Float32 cascadeDepth(const gp::UInt32 cascade, const gp::Int32 x) noexcept
{
    switch (cascade)
    {
    case 0u:
        return x < static_cast<gp::Int32>(kMapSize / 2u) ? kOccluderDepth : kEmptyDepth;
    case 1u:
        return kOccluderDepth;
    case 2u:
        return kEmptyDepth;
    default:
        return 0.7f;
    }
}

/// @brief Light view-projection scale of cascade `c`.
/// @param[in] cascade Cascade index.
/// @return `1 / (4 * 2^c)`.
[[nodiscard]] gp::Float32 cascadeScale(const gp::UInt32 cascade) noexcept
{
    return 1.0f / (4.0f * static_cast<gp::Float32>(1u << cascade));
}

/// @brief One shadow probe case.
struct ShadowCase
{
    gp::Float32 position[3];
    gp::Float32 cameraDist;
    gp::Float32 normal[3];
    gp::UInt32 cascadeIndex;
    gp::Float32 params[4];   // Texel size, normal bias, depth bias, unused.
};

/// @brief CPU oracle of `selectShadowCascade`.
/// @param[in] cameraDist Distance to the camera.
/// @return Cascade index.
[[nodiscard]] gp::UInt32 referenceSelectCascade(const gp::Float32 cameraDist) noexcept
{
    for (gp::UInt32 c = 0u; c < 3u; ++c)
    {
        if (cameraDist < kSplits[c])
        {
            return c;
        }
    }
    return 3u;
}

/// @brief CPU oracle of `computeShadowFade`.
/// @param[in] cameraDist Distance to the camera.
/// @return Blend toward lit.
[[nodiscard]] gp::Float32 referenceFade(const gp::Float32 cameraDist) noexcept
{
    const gp::Float32 fadeStart = kSplits[3] * 0.88f;
    return gp::math::clamp((cameraDist - fadeStart) / gp::math::max(kSplits[3] - fadeStart, 0.001f), 0.0f, 1.0f);
}

/// @brief CPU oracle of `sampleShadowCascade`.
/// @param[in] c Case.
/// @param[in] cascade Cascade to filter.
/// @return 3x3 PCF visibility.
[[nodiscard]] gp::Float32 referenceSampleCascade(const ShadowCase& c, const gp::UInt32 cascade) noexcept
{
    const gp::Float32 normalBias = c.params[1] * (1.0f + static_cast<gp::Float32>(cascade) * 0.75f);
    const gp::Float32 x = c.position[0] + c.normal[0] * normalBias;
    const gp::Float32 y = c.position[1] + c.normal[1] * normalBias;
    const gp::Float32 z = c.position[2] + c.normal[2] * normalBias;
    const gp::Float32 s = cascadeScale(cascade);
    const gp::Float32 ndcZ = 0.5f + 0.1f * y;
    const gp::Float32 u = x * s * 0.5f + 0.5f;
    const gp::Float32 v = 0.5f - z * s * 0.5f;
    if (u <= 0.001f || v <= 0.001f || u >= 0.999f || v >= 0.999f || ndcZ <= 0.0f || ndcZ >= 1.0f)
    {
        return 1.0f;
    }
    const gp::Int32 mapSize = static_cast<gp::Int32>(std::round(1.0f / gp::math::max(c.params[0], 0.0001f)));
    const gp::Int32 centerX = gp::math::clamp(static_cast<gp::Int32>(u * mapSize), 0, mapSize - 1);
    const gp::Float32 compareDepth = ndcZ + c.params[2];
    gp::Float32 lit = 0.0f;
    for (gp::Int32 dy = -1; dy <= 1; ++dy)
    {
        for (gp::Int32 dx = -1; dx <= 1; ++dx)
        {
            const gp::Int32 tapX = gp::math::clamp(centerX + dx, 0, mapSize - 1);
            lit += compareDepth >= cascadeDepth(cascade, tapX) ? 1.0f : 0.0f;
        }
    }
    return lit / 9.0f;
}

/// @brief CPU oracle of `evaluateCascadedShadow`.
/// @param[in] c Case.
/// @return Sun visibility.
[[nodiscard]] gp::Float32 referenceEvaluate(const ShadowCase& c) noexcept
{
    if (c.cameraDist >= kSplits[3] || c.params[0] <= 0.0f)
    {
        return 1.0f;
    }
    const gp::Float32 visibility = referenceSampleCascade(c, referenceSelectCascade(c.cameraDist));
    const gp::Float32 fade = referenceFade(c.cameraDist);
    return visibility + (1.0f - visibility) * fade;
}

/// @brief Returns a case with the default texel size and no biases.
/// @param[in] x World X.
/// @param[in] y World Y.
/// @param[in] cameraDist Distance to the camera.
/// @param[in] cascadeIndex Cascade the direct `sampleShadowCascade` call filters.
/// @return Case.
[[nodiscard]] ShadowCase makeCase(
    const gp::Float32 x, const gp::Float32 y, const gp::Float32 cameraDist, const gp::UInt32 cascadeIndex
) noexcept
{
    ShadowCase c{};
    c.position[0] = x;
    c.position[1] = y;
    c.cameraDist = cameraDist;
    c.normal[1] = 1.0f;
    c.cascadeIndex = cascadeIndex;
    c.params[0] = 1.0f / static_cast<gp::Float32>(kMapSize);
    return c;
}

}   // namespace

/// @brief Cascade selection, fade, texel loads, PCF and the full sun lookup match the CPU oracle, and hit the expected
///        hand-computed values: shadowed, lit, a 6/9 PCF edge, each cascade's content, the far fade, and the three
///        "always lit" exits (past the last split, shadows disabled, outside the light frustum).
TEST(ShadowSamplingTest, CascadeLookupMatchesCpuOracleOnVulkan)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(rhi::kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }

    rhi::resource::TextureRef cascades[kCascadeCount]{};
    rhi::resource::Texture* cascadeTextures[kCascadeCount] = {};
    for (gp::UInt32 c = 0u; c < kCascadeCount; ++c)
    {
        gp::Vector<gp::Float32> texels{};
        for (gp::UInt32 y = 0u; y < kMapSize; ++y)
        {
            for (gp::UInt32 x = 0u; x < kMapSize; ++x)
            {
                texels.pushBack(cascadeDepth(c, static_cast<gp::Int32>(x)));
            }
        }
        cascades[c] =
            createShaderProbeTexture("ProbeShadowCascade", kMapSize, kMapSize, rhi::PixelFormat::R32_Float, texels);
        ASSERT_TRUE(cascades[c].isValid());
        cascadeTextures[c] = cascades[c].get();
    }

    // Hand-computed expectations follow the cases (negative: checked against the oracle only).
    gp::Vector<ShadowCase> cases{};
    cases.pushBack(makeCase(-2.0f, 0.0f, 1.0f, 0u));    // 0: cascade 0, left half: shadowed.
    cases.pushBack(makeCase(2.0f, 0.0f, 1.0f, 0u));     // 1: cascade 0, right half: lit.
    cases.pushBack(makeCase(0.0f, 0.0f, 1.0f, 0u));     // 2: on the edge: 6 of 9 taps lit.
    cases.pushBack(makeCase(0.0f, 0.0f, 6.0f, 1u));     // 3: cascade 1: shadowed.
    cases.pushBack(makeCase(0.0f, 0.0f, 12.0f, 2u));    // 4: cascade 2: lit.
    cases.pushBack(makeCase(0.0f, 0.0f, 20.0f, 3u));    // 5: cascade 3, below its occluder: shadowed.
    cases.pushBack(makeCase(0.0f, 3.0f, 20.0f, 3u));    // 6: cascade 3, above its occluder: lit.
    cases.pushBack(makeCase(0.0f, 0.0f, 30.0f, 3u));    // 7: cascade 3 inside the far fade.
    cases.pushBack(makeCase(0.0f, 0.0f, 40.0f, 3u));    // 8: past the last split: lit.
    cases.pushBack(makeCase(-2.0f, 0.0f, 1.0f, 0u));    // 9: shadows disabled: lit.
    cases[9].params[0] = 0.0f;
    cases.pushBack(makeCase(100.0f, 0.0f, 1.0f, 0u));   // 10: outside the light frustum: lit.
    cases.pushBack(makeCase(-0.5f, 0.0f, 1.0f, 0u));    // 11: normal bias pushes the receiver across the edge.
    cases[11].normal[0] = 1.0f;
    cases[11].normal[1] = 0.0f;
    cases[11].params[1] = 1.0f;
    cases.pushBack(makeCase(-2.0f, 5.0f, 1.0f, 0u));   // 12: at the light's near plane (depth 1): lit.
    const gp::Float32 expectedSample[13] = { 0.0f, 1.0f, 6.0f / 9.0f, 0.0f, 1.0f,  0.0f, 1.0f,
                                             0.0f, 0.0f, -1.0f,       1.0f, -1.0f, 1.0f };
    const gp::Float32 expectedEvaluate[13] = { 0.0f,  1.0f, 6.0f / 9.0f, 0.0f, 1.0f,  0.0f, 1.0f,
                                               -1.0f, 1.0f, 1.0f,        1.0f, -1.0f, 1.0f };

    gp::Vector<gp::Float32> inputs{};
    for (gp::UInt32 i = 0u; i < cases.size(); ++i)
    {
        const ShadowCase& c = cases[i];
        appendFloat4(inputs, c.position[0], c.position[1], c.position[2], c.cameraDist);
        appendFloat4(inputs, c.normal[0], c.normal[1], c.normal[2], static_cast<gp::Float32>(c.cascadeIndex));
        appendFloat4(inputs, static_cast<gp::Float32>(i % kMapSize), static_cast<gp::Float32>((i * 3u) % kMapSize));
        appendFloat4(inputs, kSplits[0], kSplits[1], kSplits[2], kSplits[3]);
        appendFloat4(inputs, c.params[0], c.params[1], c.params[2], c.params[3]);
        for (gp::UInt32 cascade = 0u; cascade < kCascadeCount; ++cascade)
        {
            const gp::Float32 s = cascadeScale(cascade);
            appendFloat4(inputs, s, 0.0f, 0.0f, 0.0f);
            appendFloat4(inputs, 0.0f, 0.0f, s, 0.0f);
            appendFloat4(inputs, 0.0f, 0.1f, 0.0f, 0.5f);
            appendFloat4(inputs, 0.0f, 0.0f, 0.0f, 1.0f);
        }
    }
    ShaderProbeDesc desc{};
    desc.path = "/Engine/RendererTests/shadows/ShadowSamplingProbe.hlsl";
    desc.caseCount = static_cast<gp::UInt32>(cases.size());
    desc.inputsPerCase = kInputsPerCase;
    desc.resultsPerCase = kResultsPerCase;
    desc.textures = gp::ConstVectorView<rhi::resource::Texture*>(cascadeTextures, kCascadeCount);
    gp::Vector<gp::Float32> results{};
    ASSERT_TRUE(runShaderProbe(desc, inputs, results));

    for (gp::UInt32 i = 0u; i < desc.caseCount; ++i)
    {
        const ShadowCase& c = cases[i];
        const gp::Float32* const r = &results[static_cast<gp::USize>(i) * kResultsPerCase * 4u];
        EXPECT_EQ(static_cast<gp::UInt32>(r[0]), referenceSelectCascade(c.cameraDist)) << "selectCascade, case " << i;
        EXPECT_NEAR(r[1], referenceFade(c.cameraDist), 1.0e-5f) << "fade, case " << i;
        EXPECT_FLOAT_EQ(r[2], cascadeDepth(c.cascadeIndex, static_cast<gp::Int32>(i % kMapSize)))
            << "loadShadowCascadeDepth, case " << i;
        // `sampleShadowCascade` is never called with shadows disabled (its map size would be meaningless).
        const bool shadowsEnabled = c.params[0] > 0.0f;
        if (shadowsEnabled)
        {
            EXPECT_NEAR(r[3], referenceSampleCascade(c, c.cascadeIndex), 1.0e-5f) << "sampleShadowCascade, case " << i;
        }
        EXPECT_NEAR(r[4], referenceEvaluate(c), 1.0e-5f) << "evaluateCascadedShadow, case " << i;
        if (shadowsEnabled && expectedSample[i] >= 0.0f)
        {
            EXPECT_NEAR(r[3], expectedSample[i], 1.0e-5f) << "hand-computed sampleShadowCascade, case " << i;
        }
        if (expectedEvaluate[i] >= 0.0f)
        {
            EXPECT_NEAR(r[4], expectedEvaluate[i], 1.0e-5f) << "hand-computed evaluateCascadedShadow, case " << i;
        }
    }
    // The far fade lies strictly between shadowed and lit, and the bias case lands off its unbiased value.
    EXPECT_GT(results[7u * 8u + 4u], 0.0f);
    EXPECT_LT(results[7u * 8u + 4u], 1.0f);
    EXPECT_NE(results[11u * 8u + 3u], referenceSampleCascade(makeCase(-0.5f, 0.0f, 1.0f, 0u), 0u));
}

}   // namespace gp::renderer::tests
