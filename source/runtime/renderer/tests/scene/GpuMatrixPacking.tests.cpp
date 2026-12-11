// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "scene/GpuMatrixPacking.hpp"
#include "../support/ComputeTestBuffers.hpp"
#include "../support/RendererTestRHI.hpp"
#include "containers/arrays/Vector.hpp"
#include "maths/matrix/Matrix3x4.hpp"
#include "maths/matrix/Matrix4x4.hpp"
#include "maths/vector/Vector3.hpp"
#include "maths/vector/Vector4.hpp"
#include "pipeline/ComputePipelineState.hpp"   // IWYU pragma: keep
#include "shaders/ShaderParameters.hpp"
#include <gtest/gtest.h>

// Mirror test of the CPU -> GPU matrix upload convention (`rendercore/public/scene/GpuMatrixPacking.hpp`): the same
// points go through the CPU math types and through a 1-thread compute shader that reads the uploaded data the way the
// scene vertex stages do. Any transpose mismatch shows up as a wrong point, not as a subtly wrong image.

namespace gp::renderer::tests
{

namespace
{

/// @brief `$Globals` of `GpuMatrixPackingProbe.hlsl`.
struct GpuMatrixPackingProbeParams
{
    gp::Float32 matrix[16];   //<! `toGpuColumnMajor` output.
    gp::UInt32 sampleCount;
    gp::UInt32 pad[3];
};

static_assert(sizeof(GpuMatrixPackingProbeParams) == 80u);

/// @brief One probe result.
struct GpuMatrixPackingSample
{
    gp::Float32 clip[4];          //<! `mul(uMatrix, float4(p, 1))`.
    gp::Float32 transformed[4];   //<! `xyz` = `transformPoint(gTransforms[0], p)`, `w` unused.
};

static_assert(sizeof(GpuMatrixPackingSample) == 32u);

/// @brief Runs `GpuMatrixPackingProbe.hlsl` over `points`.
/// @param[in] matrix 4x4 matrix uploaded through `toGpuColumnMajor`.
/// @param[in] transform Affine transform uploaded through `toPackedTransform`.
/// @param[in] points Sample points (`xyz`, `w` unused).
/// @param[out] outSamples Receives one sample per point.
/// @return True when every resource was created and read back.
[[nodiscard]] bool runProbeOnGpu(
    const math::Matrix4x4F& matrix,
    const math::Matrix3x4F& transform,
    const gp::Vector<gp::Float32>& points,
    gp::Vector<GpuMatrixPackingSample>& outSamples
)
{
    const rhi::shader::ComputeShaderRef probeCS =
        createComputeTestShader("/Engine/RendererTests/scene/GpuMatrixPackingProbe.hlsl", "mainCS");
    if (!probeCS.isValid())
    {
        return false;
    }
    const rhi::pipeline::ComputePipelineStateRef probePso =
        rhi::getDynamicRHI()->createComputePipelineState(probeCS.get());
    const gp::UInt32 sampleCount = static_cast<gp::UInt32>(points.size() / 4u);
    const rendercore::PackedTransform3x4 packed = rendercore::toPackedTransform(transform);
    const rhi::sync::ResourceAccess kSrv = rhi::sync::ResourceAccess::SRVCompute;
    const rhi::sync::ResourceAccess kUav = rhi::sync::ResourceAccess::UAVCompute;
    const rhi::resource::BufferRef transformBuffer =
        createComputeTestBuffer("ProbeTransform", sizeof(packed), sizeof(packed), &packed, kSrv);
    const rhi::resource::BufferRef pointBuffer =
        createComputeTestBuffer("ProbePoints", sampleCount * 16u, 16u, points.data(), kSrv);
    const rhi::resource::BufferRef outBuffer =
        createComputeTestBuffer("ProbeSamples", sampleCount * 32u, 16u, nullptr, kUav);
    if (!probePso.isValid() || !transformBuffer.isValid() || !pointBuffer.isValid() || !outBuffer.isValid())
    {
        return false;
    }
    const rhi::view::ShaderResourceViewRef transformSrv =
        createComputeTestSrv(transformBuffer.get(), sizeof(packed), 1u);
    const rhi::view::ShaderResourceViewRef pointSrv = createComputeTestSrv(pointBuffer.get(), 16u, sampleCount);
    const rhi::view::UnorderedAccessViewRef outUav = createComputeTestUav(outBuffer.get(), 16u, sampleCount * 2u);

    GpuMatrixPackingProbeParams params{};
    rendercore::toGpuColumnMajor(matrix, params.matrix);
    params.sampleCount = sampleCount;
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    cmdList.setComputePipelineState(probePso.get());
    rhi::shader::BatchedShaderParameters& p = cmdList.getScratchShaderParameters();
    p.setShaderParameter(0u, 0u, sizeof(params), &params);
    p.setShaderResourceViewParameter(1u, transformSrv.get());
    p.setShaderResourceViewParameter(2u, pointSrv.get());
    p.setUAVParameter(3u, outUav.get());
    cmdList.setBatchedShaderParameters(probeCS.get(), p);
    cmdList.dispatchComputeShader(1u, 1u, 1u);
    const rhi::sync::TransitionInfo toRead(outBuffer.get(), kUav, rhi::sync::ResourceAccess::CopySrc);
    cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&toRead, 1u));
    cmdList.blockUntilGPUIdle(true);

    outSamples.resize(sampleCount);
    return readComputeTestBuffer(outBuffer.get(), outSamples.data(), sampleCount * 32u);
}

}   // namespace

/// @brief An asymmetric perspective view-projection and an affine transform with rotation, non-uniform scale and
///        translation give the same points on the CPU and on the GPU. Every entry of both matrices is distinct, so a
///        transposed upload cannot pass by accident.
TEST(GpuMatrixPackingTest, CpuAndGpuTransformPointsIdenticallyOnVulkan)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(rhi::kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }

    const math::Matrix4x4F view = math::Matrix4x4F::lookAtLH(
        math::Vector3F{ 3.0f, 2.0f, -6.0f }, math::Vector3F{ 0.5f, 0.0f, 1.0f }, math::Vector3F{ 0.0f, 1.0f, 0.0f }
    );
    const math::Matrix4x4F viewProjection =
        math::Matrix4x4F::perspectiveReverseZLH(1.1f, 16.0f / 9.0f, 0.1f, 100.0f) * view;
    const math::Matrix3x4F transform{ 0.0f, -2.0f, 0.0f, 4.0f, 1.5f, 0.0f, 0.0f, -1.0f, 0.0f, 0.0f, 0.5f, 7.0f };

    const math::Vector3F inputs[] = {
        math::Vector3F{  0.0f,  0.0f, 0.0f },
        math::Vector3F{  1.0f,  2.0f, 3.0f },
        math::Vector3F{ -4.0f,  0.5f, 9.0f },
        math::Vector3F{  2.5f, -3.0f, 1.0f },
    };
    gp::Vector<gp::Float32> points{};
    for (const math::Vector3F& input: inputs)
    {
        points.pushBack(input.x);
        points.pushBack(input.y);
        points.pushBack(input.z);
        points.pushBack(1.0f);
    }

    gp::Vector<GpuMatrixPackingSample> samples{};
    ASSERT_TRUE(runProbeOnGpu(viewProjection, transform, points, samples));
    ASSERT_EQ(samples.size(), static_cast<gp::USize>(sizeof(inputs) / sizeof(inputs[0])));

    constexpr gp::Float32 kEps = 1.0e-4f;
    for (gp::USize i = 0u; i < samples.size(); ++i)
    {
        const math::Vector4<gp::Float32> clip =
            viewProjection.transformVector(math::Vector4<gp::Float32>{ inputs[i].x, inputs[i].y, inputs[i].z, 1.0f });
        const math::Vector3F transformed = transform.transformPoint(inputs[i]);
        EXPECT_NEAR(samples[i].clip[0], clip.x, kEps) << "sample " << i;
        EXPECT_NEAR(samples[i].clip[1], clip.y, kEps) << "sample " << i;
        EXPECT_NEAR(samples[i].clip[2], clip.z, kEps) << "sample " << i;
        EXPECT_NEAR(samples[i].clip[3], clip.w, kEps) << "sample " << i;
        EXPECT_NEAR(samples[i].transformed[0], transformed.x, kEps) << "sample " << i;
        EXPECT_NEAR(samples[i].transformed[1], transformed.y, kEps) << "sample " << i;
        EXPECT_NEAR(samples[i].transformed[2], transformed.z, kEps) << "sample " << i;
    }
}

}   // namespace gp::renderer::tests
