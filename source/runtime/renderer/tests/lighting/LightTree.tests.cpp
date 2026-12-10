// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "lighting/LightTree.hpp"
#include "../support/RendererTestRHI.hpp"
#include "../support/TestShaderCompiler.hpp"
#include "commands/CommandListImmediate.hpp"
#include "CoreMinimal.hpp"
#include "device/DynamicRHI.hpp"
#include "pipeline/ComputePipelineState.hpp"   // IWYU pragma: keep
#include "resources/Buffer.hpp"                // IWYU pragma: keep
#include "resources/BufferCreateDesc.hpp"
#include "scene/GpuLight.hpp"
#include "scene/RenderScene.hpp"
#include "shaders/ComputeShader.hpp"   // IWYU pragma: keep
#include "shaders/ShaderParameters.hpp"
#include "sync/TransitionDesc.hpp"
#include "validation/ValidationResource.hpp"   // IWYU pragma: keep
#include "views/ShaderResourceView.hpp"        // IWYU pragma: keep
#include "views/UnorderedAccessView.hpp"       // IWYU pragma: keep
#include "views/ViewDesc.hpp"
#include <cmath>                               // IWYU pragma: keep
#include <cstring>                             // IWYU pragma: keep
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

struct BuildCdfParamsGpu
{
    UInt32 emitterCount{ 0u };
    UInt32 pad0{ 0u };
    UInt32 pad1{ 0u };
    UInt32 pad2{ 0u };
};

static_assert(sizeof(BuildCdfParamsGpu) == 16u);

struct SampleProbeParamsGpu
{
    UInt32 emitterCount{ 0u };
    UInt32 analyticCount{ 0u };
    UInt32 sampleCount{ 0u };
    UInt32 mode{ 0u };
    Float32 shadingPos[3]{ 0.0f, 0.0f, 0.0f };
    Float32 pad{ 0.0f };
};

static_assert(sizeof(SampleProbeParamsGpu) == 32u);

[[nodiscard]] Float32 hashUniformCpu(const UInt32 idx) noexcept
{
    UInt32 x = idx * 747796405u + 2891336453u;
    x = ((x >> ((x >> 28u) + 4u)) ^ x) * 277803737u;
    x = (x >> 22u) ^ x;
    return static_cast<Float32>(x) * (1.0f / 4294967296.0f);
}

void populateLargeLightScene(
    RenderScene& scene, LightTreeManager& tree, const UInt32 analyticCount, const UInt32 emissiveCount
) noexcept
{
    for (UInt32 i = 0u; i < analyticCount; ++i)
    {
        GpuLight l{};
        const Float32 fx = static_cast<Float32>(i % 32u) * 2.0f - 32.0f;
        const Float32 fy = 1.5f + static_cast<Float32>((i / 32u) % 4u) * 2.0f;
        const Float32 fz = static_cast<Float32>(i / 128u) * 2.5f - 12.0f;
        l.position[0] = fx;
        l.position[1] = fy;
        l.position[2] = fz;

        const Float32 intensity = 0.5f + static_cast<Float32>((i * 13u) % 17u) * 0.4f;
        l.color[0] = intensity * (0.4f + 0.6f * static_cast<Float32>(i % 3u == 0u ? 1.0f : 0.3f));
        l.color[1] = intensity * (0.4f + 0.6f * static_cast<Float32>(i % 3u == 1u ? 1.0f : 0.3f));
        l.color[2] = intensity * (0.4f + 0.6f * static_cast<Float32>(i % 3u == 2u ? 1.0f : 0.3f));

        const UInt32 kind = i % 4u;
        if (kind == 0u && i == 0u)
        {
            l.type = GpuLightType::Directional;
            l.direction[0] = 0.3f;
            l.direction[1] = -0.9f;
            l.direction[2] = 0.2f;
        }
        else if (kind == 1u)
        {
            l.type = GpuLightType::Spot;
            l.range = 10.0f;
            l.spotCosOuter = 0.7071f;
            l.spotCosInner = 0.8660f;
        }
        else if (kind == 2u)
        {
            l.type = GpuLightType::Area;
            l.range = 1.5f;           // width
            l.spotCosOuter = 0.75f;   // height
        }
        else
        {
            l.type = GpuLightType::Point;
            l.range = 8.0f;
        }
        static_cast<void>(scene.addLight(l));
    }

    tree.addAnalyticLightsFromScene(scene);

    for (UInt32 t = 0u; t < emissiveCount; ++t)
    {
        const Float32 ox = static_cast<Float32>(t % 16u) * 1.5f - 12.0f;
        const Float32 oz = static_cast<Float32>(t / 16u) * 1.5f - 12.0f;
        const Float32 v0[3] = { ox, 4.0f, oz };
        const Float32 v1[3] = { ox + 0.8f, 4.0f, oz };
        const Float32 v2[3] = { ox, 4.0f, oz + 0.8f };
        const Float32 rad[3] = { 2.0f + static_cast<Float32>(t % 5u), 1.5f, 0.8f };
        tree.addEmissiveTriangle(makeEmissiveTriangle(v0, v1, v2, rad, 100u + t, t));
    }
}

}   // namespace

TEST(LightTreeTest, Handles1500AnalyticLightsAndEmissiveMeshesWithUnbiasedPdf)
{
    RenderScene scene{};
    LightTreeManager tree{};
    populateLargeLightScene(scene, tree, 1200u, 300u);

    ASSERT_TRUE(tree.build());
    const LightTableHeader& hdr = tree.getHeader();
    EXPECT_EQ(hdr.analyticLightCount, 1200u);
    EXPECT_EQ(hdr.emissiveTriangleCount, 300u);
    EXPECT_EQ(hdr.totalEmitterCount, 1500u);
    EXPECT_GT(hdr.totalAnalyticPower, 0.0f);
    EXPECT_GT(hdr.totalEmissivePower, 0.0f);
    EXPECT_NEAR(hdr.totalPower, hdr.totalAnalyticPower + hdr.totalEmissivePower, 1e-2f);
    EXPECT_GT(hdr.lightTreeNodeCount, 1500u);

    // Verify discrete PMF sums to 1.0 and CDF is monotonic with cdf[N-1] == 1.0.
    const gp::ConstVectorView<LightAliasEntry> alias = tree.getAliasTable();
    const gp::ConstVectorView<Float32> cdf = tree.getCdf();
    ASSERT_EQ(alias.size(), 1500u);
    ASSERT_EQ(cdf.size(), 1500u);

    Float64 pdfSum = 0.0;
    for (UInt32 i = 0u; i < 1500u; ++i)
    {
        pdfSum += static_cast<Float64>(alias[i].pdf);
        if (i > 0u)
        {
            EXPECT_GE(cdf[i], cdf[i - 1u]);
        }
    }
    EXPECT_NEAR(pdfSum, 1.0, 1e-4);
    EXPECT_FLOAT_EQ(cdf[1499u], 1.0f);

    // Verify unbiased Monte Carlo estimator E[f(X) / p(X)] == sum_k f(k) for BOTH Alias Table and Light Tree BVH.
    // Use a non-proportional test integrand f(k) = (1 + (k % 7)) to rigorously verify unbiasedness!
    const auto integrand = [](const UInt32 idx) noexcept -> Float64
    {
        return static_cast<Float64>(1u + (idx % 7u));
    };

    Float64 exactSum = 0.0;
    for (UInt32 k = 0u; k < 1500u; ++k)
    {
        exactSum += integrand(k);
    }

    constexpr UInt32 kSamples = 16384u;
    const Float32 shadingPos[3] = { 1.5f, 0.5f, -2.0f };
    Float64 aliasEst = 0.0;
    Float64 bvhEst = 0.0;
    UInt32 emissiveHitsAlias = 0u;
    UInt32 emissiveHitsBvh = 0u;

    for (UInt32 s = 0u; s < kSamples; ++s)
    {
        const Float32 u = (static_cast<Float32>(s) + hashUniformCpu(s + 31u)) / static_cast<Float32>(kSamples);
        const LightSampleResult sa = tree.sampleAliasTable(u);
        ASSERT_GT(sa.pdf, 0.0f);
        aliasEst += integrand(sa.globalIndex) / static_cast<Float64>(sa.pdf);
        if (sa.isEmissive)
        {
            ++emissiveHitsAlias;
        }

        const LightSampleResult sb = tree.sampleLightTree(shadingPos, u);
        ASSERT_GT(sb.pdf, 0.0f);
        bvhEst += integrand(sb.globalIndex) / static_cast<Float64>(sb.pdf);
        if (sb.isEmissive)
        {
            ++emissiveHitsBvh;
        }
    }
    aliasEst /= static_cast<Float64>(kSamples);
    bvhEst /= static_cast<Float64>(kSamples);

    EXPECT_GT(emissiveHitsAlias, 0u);
    EXPECT_GT(emissiveHitsBvh, 0u);
    EXPECT_NEAR(aliasEst, exactSum, exactSum * 0.02);
    EXPECT_NEAR(bvhEst, exactSum, exactSum * 0.02);
}

TEST(LightTreeTest, GpuCdfBuildAndUnbiasedImportanceSamplingOnVulkan)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }

    rhi::DynamicRHI* const rhi = rhi::getDynamicRHI();
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();

    RenderScene scene{};
    LightTreeManager tree{};
    populateLargeLightScene(scene, tree, 1024u, 256u);
    ASSERT_TRUE(tree.build());
    ASSERT_TRUE(tree.syncToGpu(cmdList));

    const LightTableHeader& hdr = tree.getHeader();
    ASSERT_EQ(hdr.totalEmitterCount, 1280u);

    const rhi::shader::ShaderHash hash{};
    const rhi::shader::ComputeShaderRef cdfCS = rhi->createComputeShader(
        compileTestShader(
            "lighting/LightTreeBuildCdf.hlsl",
            "mainCS",
            rhi::shader::ShaderFrequency::Compute,
            shaderc::ShaderModel::SM_6_6
        ),
        hash
    );
    const rhi::shader::ComputeShaderRef probeCS = rhi->createComputeShader(
        compileTestShader(
            "/Engine/RendererTests/lighting/LightTreeSampleProbe.hlsl", "mainCS", rhi::shader::ShaderFrequency::Compute
        ),
        hash
    );
    ASSERT_TRUE(cdfCS.isValid() && probeCS.isValid());
    const rhi::pipeline::ComputePipelineStateRef cdfPSO = rhi->createComputePipelineState(cdfCS.get());
    const rhi::pipeline::ComputePipelineStateRef probePSO = rhi->createComputePipelineState(probeCS.get());
    ASSERT_TRUE(cdfPSO.isValid() && probePSO.isValid());

    // Allocate a fresh GPU CDF buffer filled exclusively by `LightTreeBuildCdf.hlsl` on the GPU.
    rhi::resource::BufferCreateDesc gpuCdfDesc = rhi::resource::BufferCreateDesc::createStructured(
        "LightTree.GpuBuiltCdf", hdr.totalEmitterCount * sizeof(Float32), sizeof(Float32)
    );
    gpuCdfDesc.usage |=
        rhi::resource::BufferUsageFlags::UnorderedAccess | rhi::resource::BufferUsageFlags::KeepCPUAccessible;
    gpuCdfDesc.initialState = rhi::sync::ResourceAccess::UAVCompute;
    const rhi::resource::BufferRef gpuCdfBuf = cmdList.createBuffer(gpuCdfDesc);
    ASSERT_TRUE(gpuCdfBuf.isValid());

    const rhi::view::ShaderResourceViewRef weightsSrv = cmdList.createShaderResourceView(
        tree.getWeightsBuffer(),
        rhi::view::ViewDesc::createBufferSRV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(sizeof(Float32))
            .setNumElements(hdr.totalEmitterCount)
            .asViewDesc()
    );
    const rhi::view::UnorderedAccessViewRef gpuCdfUav = cmdList.createUnorderedAccessView(
        gpuCdfBuf.get(),
        rhi::view::ViewDesc::createBufferUAV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(sizeof(Float32))
            .setNumElements(hdr.totalEmitterCount)
            .asViewDesc()
    );

    // 1. Dispatch `LightTreeBuildCdf.hlsl` on live Vulkan!
    cmdList.setComputePipelineState(cdfPSO.get());
    const BuildCdfParamsGpu cdfParams{ hdr.totalEmitterCount, 0u, 0u, 0u };
    {
        rhi::shader::BatchedShaderParameters& batched = cmdList.getScratchShaderParameters();
        batched.setShaderParameter(0u, 0u, sizeof(cdfParams), &cdfParams);
        batched.setShaderResourceViewParameter(1u, weightsSrv.get());
        batched.setUAVParameter(2u, gpuCdfUav.get());
        cmdList.setBatchedShaderParameters(cdfCS.get(), batched);
        cmdList.dispatchComputeShader(1u, 1u, 1u);
    }

    cmdList.transition(
        rhi::sync::TransitionInfo(
            gpuCdfBuf.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc
        )
    );
    cmdList.immediateFlush(rhi::command::ImmediateFlushType::FlushRHIThreadFlushResources);

    // Read back GPU-built CDF and verify monotonicity & parity with CPU reference CDF!
    {
        void* const ptr = cmdList.lockBuffer(
            gpuCdfBuf.get(), 0u, hdr.totalEmitterCount * sizeof(Float32), rhi::resource::ResourceLockMode::ReadOnly
        );
        ASSERT_NE(ptr, nullptr);
        const auto* const gpuCdf = static_cast<const Float32*>(ptr);
        const gp::ConstVectorView<Float32> cpuCdf = tree.getCdf();
        for (UInt32 i = 0u; i < hdr.totalEmitterCount; ++i)
        {
            if (i > 0u)
            {
                EXPECT_GE(gpuCdf[i], gpuCdf[i - 1u]);
            }
            EXPECT_NEAR(gpuCdf[i], cpuCdf[i], 1e-4f);
        }
        EXPECT_FLOAT_EQ(gpuCdf[hdr.totalEmitterCount - 1u], 1.0f);
        cmdList.unlockBuffer(gpuCdfBuf.get());
    }

    // 2. Dispatch GPU Monte Carlo importance-sampling probe for all 3 modes (AliasTable, GPU CDF, LightTree BVH).
    cmdList.transition(
        rhi::sync::TransitionInfo(
            gpuCdfBuf.get(), rhi::sync::ResourceAccess::CopySrc, rhi::sync::ResourceAccess::SRVCompute
        )
    );

    constexpr UInt32 kGpuSamples = 4096u;
    rhi::resource::BufferCreateDesc estDesc = rhi::resource::BufferCreateDesc::createStructured(
        "LightTree.GpuEstimates", kGpuSamples * sizeof(Float32), sizeof(Float32)
    );
    estDesc.usage |=
        rhi::resource::BufferUsageFlags::UnorderedAccess | rhi::resource::BufferUsageFlags::KeepCPUAccessible;
    estDesc.initialState = rhi::sync::ResourceAccess::UAVCompute;
    const rhi::resource::BufferRef estBuf = cmdList.createBuffer(estDesc);
    ASSERT_TRUE(estBuf.isValid());

    const rhi::view::ShaderResourceViewRef aliasSrv = cmdList.createShaderResourceView(
        tree.getAliasTableBuffer(),
        rhi::view::ViewDesc::createBufferSRV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(sizeof(LightAliasEntry))
            .setNumElements(hdr.totalEmitterCount)
            .asViewDesc()
    );
    const rhi::view::ShaderResourceViewRef gpuCdfSrv = cmdList.createShaderResourceView(
        gpuCdfBuf.get(),
        rhi::view::ViewDesc::createBufferSRV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(sizeof(Float32))
            .setNumElements(hdr.totalEmitterCount)
            .asViewDesc()
    );
    const rhi::view::ShaderResourceViewRef nodesSrv = cmdList.createShaderResourceView(
        tree.getTreeNodesBuffer(),
        rhi::view::ViewDesc::createBufferSRV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(sizeof(LightTreeNode))
            .setNumElements(hdr.lightTreeNodeCount)
            .asViewDesc()
    );
    const rhi::view::UnorderedAccessViewRef estUav = cmdList.createUnorderedAccessView(
        estBuf.get(),
        rhi::view::ViewDesc::createBufferUAV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(sizeof(Float32))
            .setNumElements(kGpuSamples)
            .asViewDesc()
    );

    for (UInt32 mode = 0u; mode < 3u; ++mode)
    {
        cmdList.setComputePipelineState(probePSO.get());
        SampleProbeParamsGpu p{};
        p.emitterCount = hdr.totalEmitterCount;
        p.analyticCount = hdr.analyticLightCount;
        p.sampleCount = kGpuSamples;
        p.mode = mode;
        p.shadingPos[0] = 0.0f;
        p.shadingPos[1] = 1.0f;
        p.shadingPos[2] = 0.0f;

        rhi::shader::BatchedShaderParameters& batched = cmdList.getScratchShaderParameters();
        batched.setShaderParameter(0u, 0u, sizeof(p), &p);
        batched.setShaderResourceViewParameter(1u, weightsSrv.get());
        batched.setShaderResourceViewParameter(2u, aliasSrv.get());
        batched.setShaderResourceViewParameter(3u, gpuCdfSrv.get());
        batched.setShaderResourceViewParameter(4u, nodesSrv.get());
        batched.setUAVParameter(5u, estUav.get());
        cmdList.setBatchedShaderParameters(probeCS.get(), batched);
        cmdList.dispatchComputeShader((kGpuSamples + 63u) / 64u, 1u, 1u);

        cmdList.transition(
            rhi::sync::TransitionInfo(
                estBuf.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc
            )
        );
        cmdList.immediateFlush(rhi::command::ImmediateFlushType::FlushRHIThreadFlushResources);

        Float64 meanEstimate = 0.0;
        void* const ptr = cmdList.lockBuffer(
            estBuf.get(), 0u, kGpuSamples * sizeof(Float32), rhi::resource::ResourceLockMode::ReadOnly
        );
        ASSERT_NE(ptr, nullptr);
        const auto* const samples = static_cast<const Float32*>(ptr);
        for (UInt32 s = 0u; s < kGpuSamples; ++s)
        {
            meanEstimate += static_cast<Float64>(samples[s]);
        }
        cmdList.unlockBuffer(estBuf.get());
        meanEstimate /= static_cast<Float64>(kGpuSamples);

        EXPECT_NEAR(meanEstimate, static_cast<Float64>(hdr.totalPower), static_cast<Float64>(hdr.totalPower) * 0.02)
            << "GPU estimator bias exceeded tolerance for mode " << mode;

        cmdList.transition(
            rhi::sync::TransitionInfo(
                estBuf.get(), rhi::sync::ResourceAccess::CopySrc, rhi::sync::ResourceAccess::UAVCompute
            )
        );
    }

    tree.releaseGpuBuffers();
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u);
}

}   // namespace gp::renderer::tests
