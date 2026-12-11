// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "../support/ComputeTestBuffers.hpp"
#include "../support/RendererTestRHI.hpp"
#include "containers/arrays/Vector.hpp"
#include "maths/base/Arithmetic.hpp"
#include "pipeline/ComputePipelineState.hpp"   // IWYU pragma: keep
#include "scene/GpuLight.hpp"
#include "shaders/ShaderParameters.hpp"
#include <cmath>
#include <gtest/gtest.h>

// Tests of `/Engine/RenderCore/lighting/LightEvaluation.hlsli`, the light math every raster shading pass shares. The
// shipped HLSL runs through `LightEvaluationProbe.hlsl`; the CPU functions below restate its formulas as the oracle.

namespace gp::renderer::tests
{

namespace
{

/// @brief `$Globals` of `LightEvaluationProbe.hlsl`.
struct LightEvaluationProbeParams
{
    gp::UInt32 sampleCount;
    gp::UInt32 pad[3];
};

static_assert(sizeof(LightEvaluationProbeParams) == 16u);

/// @brief One probe result.
struct LightEvaluationSample
{
    gp::Float32 irradiance[4];   //<! `xyz` irradiance, `w` unused.
    gp::Float32 toLight[4];      //<! `xyz` unit direction toward the light, `w` unused.
};

static_assert(sizeof(LightEvaluationSample) == 32u);

/// @brief CPU oracle of `computeLightDistanceFalloff`.
/// @param[in] distanceSquared Squared distance to the light.
/// @param[in] range Light range.
/// @return Windowed inverse-square falloff.
[[nodiscard]] gp::Float32 referenceDistanceFalloff(const gp::Float32 distanceSquared, const gp::Float32 range) noexcept
{
    const gp::Float32 ratio = distanceSquared / (range * range);
    const gp::Float32 window = gp::math::clamp(1.0f - ratio * ratio, 0.0f, 1.0f);
    return (window * window) / gp::math::max(distanceSquared, 0.0001f);
}

/// @brief CPU oracle of `computeSpotConeFalloff`.
/// @param[in] cosAngle Cosine between the spot axis and the light-to-surface direction.
/// @param[in] cosOuter Outer cone cosine.
/// @param[in] cosInner Inner cone cosine.
/// @return Squared smooth ramp, 1 inside the inner cone and 0 outside the outer cone.
[[nodiscard]] gp::Float32
    referenceConeFalloff(const gp::Float32 cosAngle, const gp::Float32 cosOuter, const gp::Float32 cosInner) noexcept
{
    const gp::Float32 ramp = gp::math::clamp((cosAngle - cosOuter) / (cosInner - cosOuter), 0.0f, 1.0f);
    return ramp * ramp;
}

/// @brief Runs `LightEvaluationProbe.hlsl` for `light` at every position.
/// @param[in] light Light to evaluate.
/// @param[in] positions World positions (`xyz`, `w` unused).
/// @param[out] outSamples Receives one sample per position.
/// @return True when every resource was created and read back.
[[nodiscard]] bool evaluateLightOnGpu(
    const GpuLight& light, const gp::Vector<gp::Float32>& positions, gp::Vector<LightEvaluationSample>& outSamples
)
{
    const rhi::shader::ComputeShaderRef probeCS =
        createComputeTestShader("/Engine/RendererTests/lighting/LightEvaluationProbe.hlsl", "mainCS");
    if (!probeCS.isValid())
    {
        return false;
    }
    const rhi::pipeline::ComputePipelineStateRef probePso =
        rhi::getDynamicRHI()->createComputePipelineState(probeCS.get());
    const gp::UInt32 sampleCount = static_cast<gp::UInt32>(positions.size() / 4u);
    const rhi::sync::ResourceAccess kSrv = rhi::sync::ResourceAccess::SRVCompute;
    const rhi::sync::ResourceAccess kUav = rhi::sync::ResourceAccess::UAVCompute;
    const rhi::resource::BufferRef lightBuffer =
        createComputeTestBuffer("ProbeLight", sizeof(GpuLight), sizeof(GpuLight), &light, kSrv);
    const rhi::resource::BufferRef positionBuffer =
        createComputeTestBuffer("ProbePositions", sampleCount * 16u, 16u, positions.data(), kSrv);
    const rhi::resource::BufferRef outBuffer =
        createComputeTestBuffer("ProbeSamples", sampleCount * 32u, 16u, nullptr, kUav);
    if (!probePso.isValid() || !lightBuffer.isValid() || !positionBuffer.isValid() || !outBuffer.isValid())
    {
        return false;
    }
    const rhi::view::ShaderResourceViewRef lightSrv = createComputeTestSrv(lightBuffer.get(), sizeof(GpuLight), 1u);
    const rhi::view::ShaderResourceViewRef positionSrv = createComputeTestSrv(positionBuffer.get(), 16u, sampleCount);
    const rhi::view::UnorderedAccessViewRef outUav = createComputeTestUav(outBuffer.get(), 16u, sampleCount * 2u);

    LightEvaluationProbeParams params{};
    params.sampleCount = sampleCount;
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    cmdList.setComputePipelineState(probePso.get());
    rhi::shader::BatchedShaderParameters& p = cmdList.getScratchShaderParameters();
    p.setShaderParameter(0u, 0u, sizeof(params), &params);
    p.setShaderResourceViewParameter(1u, lightSrv.get());
    p.setShaderResourceViewParameter(2u, positionSrv.get());
    p.setUAVParameter(3u, outUav.get());
    cmdList.setBatchedShaderParameters(probeCS.get(), p);
    cmdList.dispatchComputeShader(gp::math::divideAndRoundUp(sampleCount, 64u), 1u, 1u);
    const rhi::sync::TransitionInfo toRead(outBuffer.get(), kUav, rhi::sync::ResourceAccess::CopySrc);
    cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&toRead, 1u));
    cmdList.blockUntilGPUIdle(true);

    outSamples.resize(sampleCount);
    return readComputeTestBuffer(outBuffer.get(), outSamples.data(), sampleCount * 32u);
}

/// @brief Appends one `xyz` position (with `w = 1`) to a probe position list.
/// @param[in,out] positions Position list.
/// @param[in] x World X.
/// @param[in] y World Y.
/// @param[in] z World Z.
void appendPosition(gp::Vector<gp::Float32>& positions, const gp::Float32 x, const gp::Float32 y, const gp::Float32 z)
{
    positions.pushBack(x);
    positions.pushBack(y);
    positions.pushBack(z);
    positions.pushBack(1.0f);
}

}   // namespace

/// @brief Pixel probe: a spot light at the origin aimed down `-Z` lights a disc on the plane `z = -5`. Every pixel of a
///        32 x 32 grid matches the CPU oracle: full inside the inner cone, black outside the outer cone, a smooth
///        penumbra in between, falling off from the center outward.
TEST(LightEvaluationTest, SpotLightLightsAConeOnAPlaneOnVulkan)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(rhi::kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }

    constexpr gp::UInt32 kGrid = 32u;
    constexpr gp::Float32 kPlaneDepth = 5.0f;
    constexpr gp::Float32 kHalfExtent = 5.0f;
    GpuLight spot{};
    spot.type = GpuLightType::Spot;
    spot.range = 50.0f;
    spot.direction[0] = 0.0f;
    spot.direction[1] = 0.0f;
    spot.direction[2] = -1.0f;
    spot.color[0] = 100.0f;
    spot.color[1] = 50.0f;
    spot.color[2] = 25.0f;
    spot.spotCosInner = std::cos(20.0f * 3.14159265f / 180.0f);
    spot.spotCosOuter = std::cos(30.0f * 3.14159265f / 180.0f);

    gp::Vector<gp::Float32> positions{};
    for (gp::UInt32 y = 0u; y < kGrid; ++y)
    {
        for (gp::UInt32 x = 0u; x < kGrid; ++x)
        {
            const gp::Float32 u = ((static_cast<gp::Float32>(x) + 0.5f) / kGrid * 2.0f - 1.0f) * kHalfExtent;
            const gp::Float32 v = ((static_cast<gp::Float32>(y) + 0.5f) / kGrid * 2.0f - 1.0f) * kHalfExtent;
            appendPosition(positions, u, v, -kPlaneDepth);
        }
    }
    gp::Vector<LightEvaluationSample> samples{};
    ASSERT_TRUE(evaluateLightOnGpu(spot, positions, samples));

    gp::UInt32 fullyLit = 0u;
    gp::UInt32 penumbra = 0u;
    gp::UInt32 unlit = 0u;
    for (gp::UInt32 i = 0u; i < kGrid * kGrid; ++i)
    {
        const gp::Float32* const p = &positions[static_cast<gp::USize>(i) * 4u];
        const gp::Float32 distanceSquared = p[0] * p[0] + p[1] * p[1] + p[2] * p[2];
        const gp::Float32 cosAngle = -p[2] / std::sqrt(distanceSquared);
        const gp::Float32 cone = referenceConeFalloff(cosAngle, spot.spotCosOuter, spot.spotCosInner);
        const gp::Float32 attenuation = referenceDistanceFalloff(distanceSquared, spot.range) * cone;
        for (gp::UInt32 channel = 0u; channel < 3u; ++channel)
        {
            const gp::Float32 expected = spot.color[channel] * attenuation;
            EXPECT_NEAR(samples[i].irradiance[channel], expected, 1.0e-3f * spot.color[channel]) << "pixel " << i;
        }
        fullyLit += cone >= 1.0f ? 1u : 0u;
        penumbra += (cone > 0.0f && cone < 1.0f) ? 1u : 0u;
        unlit += cone <= 0.0f ? 1u : 0u;
        if (cosAngle < spot.spotCosOuter - 1.0e-3f)
        {
            EXPECT_FLOAT_EQ(samples[i].irradiance[0], 0.0f) << "pixel " << i << " lies outside the outer cone";
        }
    }
    EXPECT_GT(fullyLit, 0u);
    EXPECT_GT(penumbra, 0u);
    EXPECT_GT(unlit, 0u);

    // Along the middle row, irradiance never rises walking from the center toward the edge.
    const gp::UInt32 row = kGrid / 2u;
    for (gp::UInt32 x = kGrid / 2u; x + 1u < kGrid; ++x)
    {
        EXPECT_LE(samples[row * kGrid + x + 1u].irradiance[0], samples[row * kGrid + x].irradiance[0] + 1.0e-5f);
    }

    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

/// @brief A point light falls off as `1 / d^2` near the light, reaches exactly zero at its range, and `L` points at it.
TEST(LightEvaluationTest, PointLightFallsOffInverseSquareAndEndsAtRangeOnVulkan)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(rhi::kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }

    GpuLight point{};
    point.type = GpuLightType::Point;
    point.position[0] = 1.0f;
    point.position[1] = 2.0f;
    point.position[2] = 3.0f;
    point.range = 8.0f;
    point.color[0] = 4.0f;
    point.color[1] = 4.0f;
    point.color[2] = 4.0f;
    const gp::Float32 distances[5] = { 0.5f, 1.0f, 2.0f, 8.0f, 9.0f };
    gp::Vector<gp::Float32> positions{};
    for (const gp::Float32 distance: distances)
    {
        appendPosition(positions, 1.0f + distance, 2.0f, 3.0f);
    }
    gp::Vector<LightEvaluationSample> samples{};
    ASSERT_TRUE(evaluateLightOnGpu(point, positions, samples));

    for (gp::UInt32 i = 0u; i < 5u; ++i)
    {
        const gp::Float32 expected = 4.0f * referenceDistanceFalloff(distances[i] * distances[i], point.range);
        EXPECT_NEAR(samples[i].irradiance[0], expected, 1.0e-4f * gp::math::max(expected, 1.0f))
            << "d " << distances[i];
        EXPECT_NEAR(samples[i].toLight[0], -1.0f, 1.0e-5f);
        EXPECT_NEAR(samples[i].toLight[1], 0.0f, 1.0e-5f);
        EXPECT_NEAR(samples[i].toLight[2], 0.0f, 1.0e-5f);
    }
    // Near the light the window is ~1, so the ratio of two samples is the inverse-square ratio.
    EXPECT_NEAR(samples[0].irradiance[0] / samples[1].irradiance[0], 4.0f, 0.02f);
    EXPECT_FLOAT_EQ(samples[3].irradiance[0], 0.0f);
    EXPECT_FLOAT_EQ(samples[4].irradiance[0], 0.0f);

    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

/// @brief A directional light gives its color (lux) unchanged everywhere with `L` against its travel direction; an
///        area light gives nothing (the raster path does not evaluate area lights).
TEST(LightEvaluationTest, DirectionalIsUniformAndAreaIsZeroOnVulkan)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(rhi::kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }

    gp::Vector<gp::Float32> positions{};
    appendPosition(positions, 0.0f, 0.0f, 0.0f);
    appendPosition(positions, 100.0f, -50.0f, 7.0f);

    GpuLight sun{};
    sun.type = GpuLightType::Directional;
    sun.direction[0] = 0.0f;
    sun.direction[1] = -1.0f;
    sun.direction[2] = 0.0f;
    sun.color[0] = 3.0f;
    sun.color[1] = 2.0f;
    sun.color[2] = 1.0f;
    gp::Vector<LightEvaluationSample> samples{};
    ASSERT_TRUE(evaluateLightOnGpu(sun, positions, samples));
    for (const LightEvaluationSample& lightSample: samples)
    {
        EXPECT_FLOAT_EQ(lightSample.irradiance[0], 3.0f);
        EXPECT_FLOAT_EQ(lightSample.irradiance[1], 2.0f);
        EXPECT_FLOAT_EQ(lightSample.irradiance[2], 1.0f);
        EXPECT_FLOAT_EQ(lightSample.toLight[1], 1.0f);
    }

    GpuLight area = sun;
    area.type = GpuLightType::Area;
    ASSERT_TRUE(evaluateLightOnGpu(area, positions, samples));
    for (const LightEvaluationSample& lightSample: samples)
    {
        EXPECT_FLOAT_EQ(lightSample.irradiance[0], 0.0f);
    }

    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

}   // namespace gp::renderer::tests
