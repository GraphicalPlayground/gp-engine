// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "gi/tracing/GiRayLights.hpp"
#include "../../support/ComputeTestBuffers.hpp"
#include "../../support/RendererTestRHI.hpp"
#include "containers/arrays/Vector.hpp"
#include "maths/base/Arithmetic.hpp"           // IWYU pragma: keep
#include "pipeline/ComputePipelineState.hpp"   // IWYU pragma: keep
#include "scene/GpuLight.hpp"
#include "shaders/ShaderParameters.hpp"
#include <cmath>
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

/// @brief `$Globals` of `GiRayLocalLightsProbe.hlsl`.
struct GiRayLocalLightsProbeParams
{
    gp::UInt32 sampleCount;
    gp::UInt32 firstLight;
    gp::UInt32 lightCount;
    gp::UInt32 pad;
};

static_assert(sizeof(GiRayLocalLightsProbeParams) == 16u);

constexpr gp::UInt32 kSampleCount = 65536u;

/// @brief Averages `kSampleCount` light samples drawn on the GPU at the origin, facing up.
/// @param[in] lights Light buffer, directional lights first.
/// @param[in] firstLight First local light.
/// @param[out] outMean Receives the mean irradiance.
/// @return True when every resource was created and read back.
[[nodiscard]] bool
    averageSampledIrradiance(const gp::Vector<GpuLight>& lights, const gp::UInt32 firstLight, gp::Float32 (&outMean)[3])
{
    const rhi::shader::ComputeShaderRef probeCS =
        createComputeTestShader("/Engine/RendererTests/gi/tracing/GiRayLocalLightsProbe.hlsl", "mainCS");
    if (!probeCS.isValid())
    {
        return false;
    }
    const rhi::pipeline::ComputePipelineStateRef probePso =
        rhi::getDynamicRHI()->createComputePipelineState(probeCS.get());
    const gp::UInt32 lightCount = static_cast<gp::UInt32>(lights.size());
    const rhi::sync::ResourceAccess kUav = rhi::sync::ResourceAccess::UAVCompute;
    const rhi::resource::BufferRef lightBuffer = createComputeTestBuffer(
        "ProbeLights",
        lightCount * static_cast<gp::UInt32>(sizeof(GpuLight)),
        sizeof(GpuLight),
        lights.data(),
        rhi::sync::ResourceAccess::SRVCompute
    );
    const rhi::resource::BufferRef outBuffer =
        createComputeTestBuffer("ProbeSamples", kSampleCount * 16u, 16u, nullptr, kUav);
    if (!probePso.isValid() || !lightBuffer.isValid() || !outBuffer.isValid())
    {
        return false;
    }
    const rhi::view::ShaderResourceViewRef lightSrv =
        createComputeTestSrv(lightBuffer.get(), sizeof(GpuLight), lightCount);
    const rhi::view::UnorderedAccessViewRef outUav = createComputeTestUav(outBuffer.get(), 16u, kSampleCount);

    const GiRayLocalLightsProbeParams params{ kSampleCount, firstLight, lightCount - firstLight, 0u };
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    cmdList.setComputePipelineState(probePso.get());
    rhi::shader::BatchedShaderParameters& p = cmdList.getScratchShaderParameters();
    p.setShaderParameter(0u, 0u, sizeof(params), &params);
    p.setShaderResourceViewParameter(1u, lightSrv.get());
    p.setUAVParameter(2u, outUav.get());
    cmdList.setBatchedShaderParameters(probeCS.get(), p);
    cmdList.dispatchComputeShader(kSampleCount / 64u, 1u, 1u);
    const rhi::sync::TransitionInfo toRead(outBuffer.get(), kUav, rhi::sync::ResourceAccess::CopySrc);
    cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&toRead, 1u));
    cmdList.blockUntilGPUIdle(true);

    gp::Vector<gp::Float32> samples{};
    samples.resize(kSampleCount * 4u);
    if (!readComputeTestBuffer(outBuffer.get(), samples.data(), kSampleCount * 16u))
    {
        return false;
    }
    gp::Float64 sums[3]{};
    for (gp::UInt32 i = 0u; i < kSampleCount * 4u; ++i)
    {
        if (i % 4u < 3u)
        {
            sums[i % 4u] += static_cast<gp::Float64>(samples[i]);
        }
    }
    for (gp::UInt32 channel = 0u; channel < 3u; ++channel)
    {
        outMean[channel] = static_cast<gp::Float32>(sums[channel] / kSampleCount);
    }
    return true;
}

}   // namespace

/// @brief The mean of the samples is the sum over every local light, each once, whether all of them are compared (3) or
///        only 8 of 21; the directional light in front of the list never enters.
TEST(GiRayLightsTest, SampledLocalLightsAverageToTheirExactSumOnVulkan)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(rhi::kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }

    for (const gp::UInt32 localCount: { 3u, 21u })
    {
        gp::Vector<GpuLight> lights{};
        GpuLight sun{};
        sun.type = GpuLightType::Directional;
        sun.direction[1] = -1.0f;
        sun.color[0] = sun.color[1] = sun.color[2] = 1.0e5f;
        lights.pushBack(sun);

        gp::Float32 expected[3]{};
        for (gp::UInt32 i = 0u; i < localCount; ++i)
        {
            GpuLight point{};
            point.type = GpuLightType::Point;
            point.range = 100.0f;
            point.position[0] = static_cast<gp::Float32>(i % 5u) - 2.0f;
            point.position[1] = 1.5f + 0.25f * static_cast<gp::Float32>(i % 3u);
            point.position[2] = static_cast<gp::Float32>(i % 7u) - 3.0f;
            point.color[0] = 10.0f;
            point.color[1] = 5.0f + static_cast<gp::Float32>(i);
            point.color[2] = 2.0f;
            lights.pushBack(point);

            const gp::Float32 distanceSquared = point.position[0] * point.position[0] +
                                                point.position[1] * point.position[1] +
                                                point.position[2] * point.position[2];
            const gp::Float32 ratio = distanceSquared / (point.range * point.range);
            const gp::Float32 window = 1.0f - ratio * ratio;
            const gp::Float32 cosine = point.position[1] / std::sqrt(distanceSquared);
            for (gp::UInt32 channel = 0u; channel < 3u; ++channel)
            {
                expected[channel] += point.color[channel] * window * window * cosine / distanceSquared;
            }
        }

        gp::Float32 mean[3]{};
        ASSERT_TRUE(averageSampledIrradiance(lights, 1u, mean));
        for (gp::UInt32 channel = 0u; channel < 3u; ++channel)
        {
            EXPECT_NEAR(mean[channel], expected[channel], 0.01f * expected[channel])
                << localCount << " lights, channel " << channel;
        }
    }
}

/// @brief Powers become probabilities that add up to one, and the running sum ends at exactly one.
TEST(GiRayLightsTest, EmissiveDrawsArePickedInProportionToTheirPower)
{
    gp::Vector<GiEmissiveDraw> draws{};
    for (const gp::Float32 power: { 1.0f, 2.0f, 5.0f })
    {
        GiEmissiveDraw draw{};
        draw.probability = power;
        draws.pushBack(draw);
    }
    normalizeGiEmissiveDraws(draws);
    EXPECT_FLOAT_EQ(draws[0].probability, 0.125f);
    EXPECT_FLOAT_EQ(draws[1].cumulative, 0.375f);
    EXPECT_FLOAT_EQ(draws[2].probability, 0.625f);
    EXPECT_FLOAT_EQ(draws[2].cumulative, 1.0f);

    gp::Vector<GiEmissiveDraw> none{};
    normalizeGiEmissiveDraws(none);
    EXPECT_TRUE(none.isEmpty());
}

}   // namespace gp::renderer::tests
