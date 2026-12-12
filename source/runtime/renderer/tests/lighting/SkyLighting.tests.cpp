// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "../support/RendererTestRHI.hpp"
#include "../support/ShaderProbe.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "maths/base/Arithmetic.hpp"
#include <cmath>
#include <gtest/gtest.h>

// Tests of `/Engine/RenderCore/lighting/SkyLighting.hlsli`: the octahedral sky mapping, the 2x2 roughness atlas, and
// the prefiltered lookup. The shipped HLSL runs through `SkyLightingProbe.hlsl`; the CPU functions below restate its
// formulas as the oracle.

namespace gp::renderer::tests
{

namespace
{

constexpr gp::UInt32 kInputsPerCase = 2u;
constexpr gp::UInt32 kResultsPerCase = 3u;
constexpr gp::UInt32 kQuadrantTexels = 4u;

/// @brief Constant radiance of each atlas quadrant (quadrant `q` sits at column `q & 1`, row `q >> 1`).
constexpr gp::Float32 kQuadrantColors[4][3] = {
    { 1.0f, 0.0f, 0.0f },
    { 0.0f, 2.0f, 0.0f },
    { 0.0f, 0.0f, 4.0f },
    { 8.0f, 8.0f, 8.0f },
};

/// @brief CPU oracle of `octahedralEncode`.
/// @param[in] n Unit direction.
/// @param[out] outUV Receives the octahedral UV.
void referenceOctahedralEncode(const gp::Float32 (&n)[3], gp::Float32 (&outUV)[2]) noexcept
{
    const gp::Float32 invL1 = 1.0f / gp::math::max(std::fabs(n[0]) + std::fabs(n[1]) + std::fabs(n[2]), 0.00001f);
    gp::Float32 px = n[0] * invL1;
    gp::Float32 py = n[2] * invL1;
    if (n[1] < 0.0f)
    {
        const gp::Float32 sx = px >= 0.0f ? 1.0f : -1.0f;
        const gp::Float32 sy = py >= 0.0f ? 1.0f : -1.0f;
        const gp::Float32 foldedX = (1.0f - std::fabs(py)) * sx;
        const gp::Float32 foldedY = (1.0f - std::fabs(px)) * sy;
        px = foldedX;
        py = foldedY;
    }
    outUV[0] = px * 0.5f + 0.5f;
    outUV[1] = py * 0.5f + 0.5f;
}

/// @brief CPU oracle of `octahedralDecode`.
/// @param[in] uv Octahedral UV.
/// @param[out] outDir Receives the unit direction.
void referenceOctahedralDecode(const gp::Float32 (&uv)[2], gp::Float32 (&outDir)[3]) noexcept
{
    const gp::Float32 fx = uv[0] * 2.0f - 1.0f;
    const gp::Float32 fy = uv[1] * 2.0f - 1.0f;
    gp::Float32 n[3] = { fx, 1.0f - std::fabs(fx) - std::fabs(fy), fy };
    if (n[1] < 0.0f)
    {
        const gp::Float32 sx = n[0] >= 0.0f ? 1.0f : -1.0f;
        const gp::Float32 sz = n[2] >= 0.0f ? 1.0f : -1.0f;
        const gp::Float32 foldedX = (1.0f - std::fabs(n[2])) * sx;
        const gp::Float32 foldedZ = (1.0f - std::fabs(n[0])) * sz;
        n[0] = foldedX;
        n[2] = foldedZ;
    }
    const gp::Float32 inverseLength = 1.0f / std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
    for (gp::UInt32 k = 0u; k < 3u; ++k)
    {
        outDir[k] = n[k] * inverseLength;
    }
}

/// @brief CPU oracle of `getIBLAtlasUV` for one axis.
/// @param[in] octCoord Octahedral coordinate on this axis.
/// @param[in] quadrantOrigin `0` or `0.5`.
/// @return Atlas coordinate.
[[nodiscard]] gp::Float32 referenceAtlasCoord(const gp::Float32 octCoord, const gp::Float32 quadrantOrigin) noexcept
{
    const gp::Float32 pad = 0.5f / static_cast<gp::Float32>(kQuadrantTexels);
    const gp::Float32 clamped = pad + (1.0f - 2.0f * pad) * gp::math::clamp(octCoord, 0.0f, 1.0f);
    return quadrantOrigin + clamped * 0.5f;
}

/// @brief Expected prefiltered radiance for `roughness` over the constant-color atlas.
/// @param[in] roughness Perceptual roughness.
/// @param[in] channel Color channel.
/// @return `lerp(lower, upper, t)` of the bracketing quadrants (bands 0.35 and 0.70).
[[nodiscard]] gp::Float32 referencePrefiltered(const gp::Float32 roughness, const gp::UInt32 channel) noexcept
{
    gp::UInt32 lower = 2u;
    gp::Float32 t = gp::math::clamp((roughness - 0.70f) / 0.30f, 0.0f, 1.0f);
    if (roughness <= 0.35f)
    {
        lower = 0u;
        t = gp::math::clamp(roughness / 0.35f, 0.0f, 1.0f);
    }
    else if (roughness <= 0.70f)
    {
        lower = 1u;
        t = gp::math::clamp((roughness - 0.35f) / 0.35f, 0.0f, 1.0f);
    }
    return kQuadrantColors[lower][channel] +
           (kQuadrantColors[lower + 1u][channel] - kQuadrantColors[lower][channel]) * t;
}

}   // namespace

/// @brief Encode, decode, atlas UV and the prefiltered lookup match the CPU oracle; decode inverts encode; the lookup
///        blends exactly the two quadrants that bracket the roughness, with no bleeding across quadrant edges.
TEST(SkyLightingTest, OctahedralAtlasAndPrefilteredLookupMatchCpuOracleOnVulkan)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(rhi::kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }

    // 2x2 atlas of 4x4-texel quadrants, each one constant color.
    constexpr gp::UInt32 kAtlasSize = kQuadrantTexels * 2u;
    gp::Vector<gp::Float32> texels{};
    for (gp::UInt32 y = 0u; y < kAtlasSize; ++y)
    {
        for (gp::UInt32 x = 0u; x < kAtlasSize; ++x)
        {
            const gp::UInt32 quadrant = (x / kQuadrantTexels) + 2u * (y / kQuadrantTexels);
            appendFloat4(
                texels, kQuadrantColors[quadrant][0], kQuadrantColors[quadrant][1], kQuadrantColors[quadrant][2], 1.0f
            );
        }
    }
    const rhi::resource::TextureRef atlas =
        createShaderProbeTexture("ProbeSkyIBL", kAtlasSize, kAtlasSize, rhi::PixelFormat::R32G32B32A32_Float, texels);
    ASSERT_TRUE(atlas.isValid());
    const rhi::pipeline::SamplerStateRef linearClamp = rhi::getDynamicRHI()->createSamplerState(
        rhi::pipeline::SamplerStateDesc(
            rhi::pipeline::SamplerFilter::Bilinear,
            rhi::pipeline::SamplerAddressMode::Clamp,
            rhi::pipeline::SamplerAddressMode::Clamp,
            rhi::pipeline::SamplerAddressMode::Clamp
        )
    );
    ASSERT_TRUE(linearClamp.isValid());

    const gp::Float32 directions[6][3] = {
        {   0.0f,   1.0f,   0.0f }, // Zenith: the atlas center.
        {   0.0f,  -1.0f,   0.0f }, // Nadir: folded to the corners.
        {   0.6f,   0.0f,   0.8f }, // Horizon.
        { -0.48f,   0.6f, -0.64f }, // Upper hemisphere.
        {  0.36f, -0.48f,  -0.8f }, // Lower hemisphere, folded.
        {  -0.8f, -0.36f,  0.48f }, // Lower hemisphere, folded.
    };
    const gp::Float32 roughnessValues[6] = { 0.0f, 0.35f, 0.5f, 0.7f, 0.85f, 1.0f };
    gp::Vector<gp::Float32> inputs{};
    gp::Float32 encoded[6][2] = {};
    for (gp::UInt32 i = 0u; i < 6u; ++i)
    {
        referenceOctahedralEncode(directions[i], encoded[i]);
        appendFloat4(inputs, directions[i][0], directions[i][1], directions[i][2], roughnessValues[i]);
        appendFloat4(inputs, encoded[i][0], encoded[i][1], static_cast<gp::Float32>(i % 4u), kQuadrantTexels);
    }
    rhi::resource::Texture* const textures[1] = { atlas.get() };
    ShaderProbeDesc desc{};
    desc.path = "/Engine/RendererTests/lighting/SkyLightingProbe.hlsl";
    desc.caseCount = 6u;
    desc.inputsPerCase = kInputsPerCase;
    desc.resultsPerCase = kResultsPerCase;
    desc.textures = gp::ConstVectorView<rhi::resource::Texture*>(textures, 1u);
    desc.sampler = linearClamp.get();
    gp::Vector<gp::Float32> results{};
    ASSERT_TRUE(runShaderProbe(desc, inputs, results));

    for (gp::UInt32 i = 0u; i < desc.caseCount; ++i)
    {
        const gp::Float32* const r = &results[static_cast<gp::USize>(i) * kResultsPerCase * 4u];
        EXPECT_NEAR(r[0], encoded[i][0], 1.0e-6f) << "octahedralEncode.x, case " << i;
        EXPECT_NEAR(r[1], encoded[i][1], 1.0e-6f) << "octahedralEncode.y, case " << i;

        const gp::UInt32 quadrant = i % 4u;
        EXPECT_NEAR(r[2], referenceAtlasCoord(encoded[i][0], 0.5f * static_cast<gp::Float32>(quadrant & 1u)), 1.0e-6f)
            << "getIBLAtlasUV.x, case " << i;
        EXPECT_NEAR(r[3], referenceAtlasCoord(encoded[i][1], 0.5f * static_cast<gp::Float32>(quadrant >> 1u)), 1.0e-6f)
            << "getIBLAtlasUV.y, case " << i;

        gp::Float32 decoded[3] = {};
        referenceOctahedralDecode(encoded[i], decoded);
        for (gp::UInt32 k = 0u; k < 3u; ++k)
        {
            EXPECT_NEAR(r[4u + k], decoded[k], 1.0e-5f) << "octahedralDecode, case " << i;
            EXPECT_NEAR(r[4u + k], directions[i][k], 1.0e-5f) << "decode must invert encode, case " << i;
        }
        for (gp::UInt32 ch = 0u; ch < 3u; ++ch)
        {
            EXPECT_NEAR(r[8u + ch], referencePrefiltered(roughnessValues[i], ch), 1.0e-4f)
                << "samplePrefilteredIBL channel " << ch << ", roughness " << roughnessValues[i];
        }
    }
}

}   // namespace gp::renderer::tests
