// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "../support/RendererTestRHI.hpp"
#include "../support/ShaderProbe.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "maths/base/Arithmetic.hpp"
#include <cmath>
#include <gtest/gtest.h>

// Tests of `/Engine/RenderCore/lighting/BRDF.hlsli`, the metallic-roughness BRDF of every raster shading path. The
// shipped HLSL runs through `BRDFProbe.hlsl`; the CPU functions below restate its formulas as the oracle.

namespace gp::renderer::tests
{

namespace
{

constexpr gp::Float32 kPi = 3.14159265f;
constexpr gp::Float32 kDielectricF0 = 0.04f;
constexpr gp::Float32 kMinGgxAlpha = 0.002f;
constexpr gp::UInt32 kInputsPerCase = 6u;
constexpr gp::UInt32 kResultsPerCase = 3u;

/// @brief Minimal float3 for the CPU oracle.
struct Float3
{
    gp::Float32 x;
    gp::Float32 y;
    gp::Float32 z;
};

/// @brief Dot product.
/// @param[in] a First vector.
/// @param[in] b Second vector.
/// @return `a . b`.
[[nodiscard]] gp::Float32 dot3(const Float3& a, const Float3& b) noexcept
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

/// @brief Returns `v / |v|`.
/// @param[in] v Non-zero vector.
/// @return Unit vector.
[[nodiscard]] Float3 normalize3(const Float3& v) noexcept
{
    const gp::Float32 inverseLength = 1.0f / std::sqrt(dot3(v, v));
    return Float3{ v.x * inverseLength, v.y * inverseLength, v.z * inverseLength };
}

/// @brief CPU oracle of `distributionGGX`.
/// @param[in] NoH Cosine between normal and half vector.
/// @param[in] alpha GGX alpha.
/// @return `D(h)`.
[[nodiscard]] gp::Float32 referenceDistributionGGX(const gp::Float32 NoH, const gp::Float32 alpha) noexcept
{
    const gp::Float32 alphaSquared = alpha * alpha;
    const gp::Float32 denominator = NoH * NoH * (alphaSquared - 1.0f) + 1.0f;
    return alphaSquared / (kPi * denominator * denominator);
}

/// @brief CPU oracle of `visibilitySmithGGXCorrelated`.
/// @param[in] NoV Cosine between normal and view.
/// @param[in] NoL Cosine between normal and light.
/// @param[in] alpha GGX alpha.
/// @return `G / (4 NoL NoV)`.
[[nodiscard]] gp::Float32
    referenceVisibility(const gp::Float32 NoV, const gp::Float32 NoL, const gp::Float32 alpha) noexcept
{
    const gp::Float32 alphaSquared = alpha * alpha;
    const gp::Float32 lambdaV = NoL * std::sqrt(NoV * NoV * (1.0f - alphaSquared) + alphaSquared);
    const gp::Float32 lambdaL = NoV * std::sqrt(NoL * NoL * (1.0f - alphaSquared) + alphaSquared);
    return 0.5f / gp::math::max(lambdaV + lambdaL, 0.0001f);
}

/// @brief CPU oracle of `fresnelSchlick` for one channel.
/// @param[in] VoH Cosine between view and half vector.
/// @param[in] f0 Reflectance at normal incidence.
/// @return Fresnel reflectance.
[[nodiscard]] gp::Float32 referenceFresnel(const gp::Float32 VoH, const gp::Float32 f0) noexcept
{
    return f0 + (1.0f - f0) * std::pow(1.0f - VoH, 5.0f);
}

/// @brief CPU oracle of `envBRDFApprox` for one channel.
/// @param[in] f0 Reflectance at normal incidence.
/// @param[in] roughness Perceptual roughness.
/// @param[in] NoV Cosine between normal and view.
/// @return Split-sum environment reflectance.
[[nodiscard]] gp::Float32
    referenceEnvBRDF(const gp::Float32 f0, const gp::Float32 roughness, const gp::Float32 NoV) noexcept
{
    const gp::Float32 rx = roughness * -1.0f + 1.0f;
    const gp::Float32 ry = roughness * -0.0275f + 0.0425f;
    const gp::Float32 rz = roughness * -0.572f + 1.04f;
    const gp::Float32 rw = roughness * 0.022f - 0.04f;
    const gp::Float32 a004 = gp::math::min(rx * rx, std::exp2(-9.28f * NoV)) * rx + ry;
    return f0 * (-1.04f * a004 + rz) + (1.04f * a004 + rw);
}

/// @brief CPU oracle of `computeSpecularAO`.
/// @param[in] NoV Cosine between normal and view.
/// @param[in] ao Diffuse ambient occlusion.
/// @param[in] roughness Perceptual roughness.
/// @return Specular occlusion in `[0, 1]`.
[[nodiscard]] gp::Float32
    referenceSpecularAO(const gp::Float32 NoV, const gp::Float32 ao, const gp::Float32 roughness) noexcept
{
    const gp::Float32 value = std::pow(NoV + ao, std::exp2(-16.0f * roughness - 1.0f)) - 1.0f + ao;
    return gp::math::clamp(value, 0.0f, 1.0f);
}

/// @brief One BRDF probe case.
struct BrdfCase
{
    gp::Float32 NoH;
    gp::Float32 NoV;
    gp::Float32 NoL;
    gp::Float32 VoH;
    gp::Float32 roughness;
    gp::Float32 metallic;
    gp::Float32 ao;
    gp::Float32 f0;
    Float3 N;
    Float3 V;
    Float3 L;
    Float3 albedo;
    Float3 lightColor;
};

/// @brief CPU oracle of `evaluateBRDF`.
/// @param[in] c Case whose `N`, `V`, `L`, `albedo`, `metallic`, `roughness` and `lightColor` are read.
/// @return Reflected radiance toward `V`.
[[nodiscard]] Float3 referenceEvaluateBRDF(const BrdfCase& c) noexcept
{
    const gp::Float32 NoL = gp::math::clamp(dot3(c.N, c.L), 0.0f, 1.0f);
    if (NoL <= 0.0f)
    {
        return Float3{ 0.0f, 0.0f, 0.0f };
    }
    const Float3 H = normalize3(Float3{ c.V.x + c.L.x, c.V.y + c.L.y, c.V.z + c.L.z });
    const gp::Float32 NoV = gp::math::max(dot3(c.N, c.V), 0.0001f);
    const gp::Float32 NoH = gp::math::clamp(dot3(c.N, H), 0.0f, 1.0f);
    const gp::Float32 VoH = gp::math::clamp(dot3(c.V, H), 0.0f, 1.0f);
    const gp::Float32 alpha = gp::math::max(c.roughness * c.roughness, kMinGgxAlpha);
    const gp::Float32 dv = referenceDistributionGGX(NoH, alpha) * referenceVisibility(NoV, NoL, alpha);

    const gp::Float32 albedo[3] = { c.albedo.x, c.albedo.y, c.albedo.z };
    const gp::Float32 light[3] = { c.lightColor.x, c.lightColor.y, c.lightColor.z };
    gp::Float32 out[3] = {};
    for (gp::UInt32 ch = 0u; ch < 3u; ++ch)
    {
        const gp::Float32 f0 = kDielectricF0 + (albedo[ch] - kDielectricF0) * c.metallic;
        const gp::Float32 F = referenceFresnel(VoH, f0);
        const gp::Float32 diffuse = (1.0f - F) * (1.0f - c.metallic) * albedo[ch] / kPi;
        out[ch] = (diffuse + dv * F) * light[ch] * NoL;
    }
    return Float3{ out[0], out[1], out[2] };
}

/// @brief Builds the case table: smooth to rough, dielectric to metal, normal to grazing, and a light behind.
/// @return Cases.
[[nodiscard]] gp::Vector<BrdfCase> makeCases()
{
    gp::Vector<BrdfCase> cases{};
    const gp::Float32 roughnessValues[4] = { 0.05f, 0.3f, 0.6f, 1.0f };
    const gp::Float32 metallicValues[2] = { 0.0f, 1.0f };
    const Float3 lights[3] = {
        normalize3(Float3{ 0.3f, 0.2f, 1.0f }),
        normalize3(Float3{ -0.9f, 0.1f, 0.2f }),   // Grazing.
        normalize3(Float3{ 0.0f, 0.3f, -1.0f }),   // Behind the surface: no light.
    };
    for (const gp::Float32 roughness: roughnessValues)
    {
        for (const gp::Float32 metallic: metallicValues)
        {
            for (const Float3& L: lights)
            {
                BrdfCase c{};
                c.NoH = 0.2f + 0.7f * roughness;
                c.NoV = 0.9f - 0.6f * roughness;
                c.NoL = 0.4f + 0.5f * metallic;
                c.VoH = 0.25f * roughness;
                c.roughness = roughness;
                c.metallic = metallic;
                c.ao = 0.3f + 0.5f * metallic;
                c.f0 = metallic > 0.5f ? 0.9f : kDielectricF0;
                c.N = Float3{ 0.0f, 0.0f, 1.0f };
                c.V = normalize3(Float3{ -0.2f, 0.4f, 1.0f });
                c.L = L;
                c.albedo = Float3{ 0.8f, 0.5f, 0.2f };
                c.lightColor = Float3{ 1.0f, 2.0f, 3.0f };
                cases.pushBack(c);
            }
        }
    }
    return cases;
}

}   // namespace

/// @brief Every BRDF term of the probe matches its CPU oracle on a sweep of roughness, metalness and light directions.
TEST(BRDFTest, EveryTermMatchesCpuOracleOnVulkan)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(rhi::kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }

    const gp::Vector<BrdfCase> cases = makeCases();
    gp::Vector<gp::Float32> inputs{};
    for (const BrdfCase& c: cases)
    {
        appendFloat4(inputs, c.NoH, c.NoV, c.NoL, c.roughness);
        appendFloat4(inputs, c.N.x, c.N.y, c.N.z, c.metallic);
        appendFloat4(inputs, c.V.x, c.V.y, c.V.z, c.ao);
        appendFloat4(inputs, c.L.x, c.L.y, c.L.z, c.VoH);
        appendFloat4(inputs, c.albedo.x, c.albedo.y, c.albedo.z, c.f0);
        appendFloat4(inputs, c.lightColor.x, c.lightColor.y, c.lightColor.z);
    }
    ShaderProbeDesc desc{};
    desc.path = "/Engine/RendererTests/lighting/BRDFProbe.hlsl";
    desc.caseCount = static_cast<gp::UInt32>(cases.size());
    desc.inputsPerCase = kInputsPerCase;
    desc.resultsPerCase = kResultsPerCase;
    gp::Vector<gp::Float32> results{};
    ASSERT_TRUE(runShaderProbe(desc, inputs, results));

    gp::UInt32 unlitCases = 0u;
    for (gp::UInt32 i = 0u; i < desc.caseCount; ++i)
    {
        const BrdfCase& c = cases[i];
        const gp::Float32* const r = &results[static_cast<gp::USize>(i) * kResultsPerCase * 4u];
        const gp::Float32 alpha = c.roughness * c.roughness;
        const gp::Float32 d = referenceDistributionGGX(c.NoH, alpha);
        EXPECT_NEAR(r[0], d, 1.0e-4f * gp::math::max(1.0f, d)) << "distributionGGX, case " << i;
        EXPECT_NEAR(r[1], referenceVisibility(c.NoV, c.NoL, alpha), 1.0e-4f) << "visibility, case " << i;
        EXPECT_NEAR(r[2], referenceFresnel(c.VoH, c.f0), 1.0e-5f) << "fresnelSchlick, case " << i;
        EXPECT_NEAR(r[3], referenceSpecularAO(c.NoV, c.ao, c.roughness), 1.0e-5f) << "specularAO, case " << i;
        const gp::Float32 env = referenceEnvBRDF(c.f0, c.roughness, c.NoV);
        EXPECT_NEAR(r[4], env, 1.0e-5f) << "envBRDFApprox, case " << i;
        EXPECT_FLOAT_EQ(r[4], r[5]) << "envBRDFApprox must be channel-uniform for a grey f0, case " << i;
        EXPECT_FLOAT_EQ(r[7], kPi);

        const Float3 expected = referenceEvaluateBRDF(c);
        EXPECT_NEAR(r[8], expected.x, 1.0e-4f * gp::math::max(1.0f, expected.x)) << "evaluateBRDF.r, case " << i;
        EXPECT_NEAR(r[9], expected.y, 1.0e-4f * gp::math::max(1.0f, expected.y)) << "evaluateBRDF.g, case " << i;
        EXPECT_NEAR(r[10], expected.z, 1.0e-4f * gp::math::max(1.0f, expected.z)) << "evaluateBRDF.b, case " << i;
        if (dot3(c.N, c.L) <= 0.0f)
        {
            EXPECT_EQ(r[8] + r[9] + r[10], 0.0f) << "a light behind the surface must contribute nothing, case " << i;
            ++unlitCases;
        }
    }
    EXPECT_GT(unlitCases, 0u);
}

/// @brief Fresnel is `f0` at normal incidence and white at grazing; specular AO is 1 with no occlusion.
TEST(BRDFTest, FresnelAndSpecularOcclusionLimitsOnVulkan)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(rhi::kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }

    // Case 0: VoH = 1 (normal incidence). Case 1: VoH = 0 (grazing). Both with ao = 1 (unoccluded).
    gp::Vector<gp::Float32> inputs{};
    for (gp::UInt32 i = 0u; i < 2u; ++i)
    {
        appendFloat4(inputs, 1.0f, 1.0f, 1.0f, 0.5f);
        appendFloat4(inputs, 0.0f, 0.0f, 1.0f, 0.0f);
        appendFloat4(inputs, 0.0f, 0.0f, 1.0f, 1.0f);
        appendFloat4(inputs, 0.0f, 0.0f, 1.0f, i == 0u ? 1.0f : 0.0f);
        appendFloat4(inputs, 0.5f, 0.5f, 0.5f, kDielectricF0);
        appendFloat4(inputs, 1.0f, 1.0f, 1.0f);
    }
    ShaderProbeDesc desc{};
    desc.path = "/Engine/RendererTests/lighting/BRDFProbe.hlsl";
    desc.caseCount = 2u;
    desc.inputsPerCase = kInputsPerCase;
    desc.resultsPerCase = kResultsPerCase;
    gp::Vector<gp::Float32> results{};
    ASSERT_TRUE(runShaderProbe(desc, inputs, results));

    const gp::USize stride = kResultsPerCase * 4u;
    EXPECT_NEAR(results[2], kDielectricF0, 1.0e-6f);
    EXPECT_NEAR(results[stride + 2u], 1.0f, 1.0e-6f);
    EXPECT_NEAR(results[3], 1.0f, 1.0e-6f);
    EXPECT_NEAR(results[stride + 3u], 1.0f, 1.0e-6f);
}

}   // namespace gp::renderer::tests
