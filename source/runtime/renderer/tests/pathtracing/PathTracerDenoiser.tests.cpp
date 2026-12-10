// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "pathtracing/PathTracerDenoiser.hpp"
#include "../support/RendererTestRHI.hpp"
#include "../support/TestShaderCompiler.hpp"
#include "commands/CommandListImmediate.hpp"
#include "device/DynamicRHI.hpp"
#include "memory/Memory.hpp"
#include "pipeline/ComputePipelineState.hpp"   // IWYU pragma: keep
#include "resources/Buffer.hpp"                // IWYU pragma: keep
#include "resources/BufferCreateDesc.hpp"
#include <cmath>                               // IWYU pragma: keep
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

/// Deterministic zero-mean pseudo-random float in `[-1, +1]` for repeatable Monte Carlo noise injection.
[[nodiscard]] Float32 hashNoiseSigned(const UInt32 pixelIdx, const UInt32 frameIdx, const UInt32 channel) noexcept
{
    UInt32 v = pixelIdx * 747796405u + frameIdx * 2891336453u + channel * 277803737u + 1013904223u;
    v = ((v >> ((v >> 28u) + 4u)) ^ v) * 277803737u;
    v = (v >> 22u) ^ v;
    const Float32 u = static_cast<Float32>(v >> 8u) * (1.0f / 16777216.0f);
    return u * 2.0f - 1.0f;
}

}   // namespace

TEST(PathTracerDenoiserTest, SvgFReblurConvergesSmoothlyPreservesEdgesAndRejectsGhostingOnVulkan)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }

    rhi::DynamicRHI* const rhi = rhi::getDynamicRHI();
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();

    constexpr UInt32 kW = 32u;
    constexpr UInt32 kH = 32u;
    constexpr UInt32 kPixelCount = kW * kH;

    // Build Phase 9 AOV surface buffer:
    //  - Left half (x < 16): high-frequency checkerboard albedo (0.2 vs 0.9), depth 3.0, normal +Y, irradiance 2.0
    //  - Right half (x >= 16): geometric discontinuity (depth 7.5, normal +Z), albedo 0.8, irradiance 0.25 (dark)
    gp::Vector<RestirSurface> surfaces(kPixelCount);
    Float32 groundTruth[kPixelCount][4]{};

    for (UInt32 y = 0u; y < kH; ++y)
    {
        for (UInt32 x = 0u; x < kW; ++x)
        {
            const UInt32 idx = y * kW + x;
            RestirSurface& s = surfaces[idx];
            s.worldPosition[0] = static_cast<Float32>(x) * 0.1f;
            s.worldPosition[1] = 0.0f;
            s.worldPosition[2] = static_cast<Float32>(y) * 0.1f;
            s.roughness = 0.8f;
            s.metallic = 0.0f;
            s.motionVector[0] = 0.0f;
            s.motionVector[1] = 0.0f;
            s.valid = 1u;

            if (x < 16u)
            {
                const Float32 checker = (((x ^ y) & 1u) == 0u) ? 0.90f : 0.20f;
                s.linearDepth = 3.0f;
                s.worldNormal[0] = 0.0f;
                s.worldNormal[1] = 1.0f;
                s.worldNormal[2] = 0.0f;
                s.albedo[0] = checker;
                s.albedo[1] = checker;
                s.albedo[2] = checker;

                // Ground-truth modulated HDR = irradiance (2.0) * albedo.
                groundTruth[idx][0] = 2.0f * checker;
                groundTruth[idx][1] = 2.0f * checker;
                groundTruth[idx][2] = 2.0f * checker;
                groundTruth[idx][3] = 1.0f;
            }
            else
            {
                s.linearDepth = 7.5f;
                s.worldNormal[0] = 0.0f;
                s.worldNormal[1] = 0.0f;
                s.worldNormal[2] = 1.0f;
                s.albedo[0] = 0.80f;
                s.albedo[1] = 0.80f;
                s.albedo[2] = 0.80f;

                groundTruth[idx][0] = 0.25f * 0.80f;
                groundTruth[idx][1] = 0.25f * 0.80f;
                groundTruth[idx][2] = 0.25f * 0.80f;
                groundTruth[idx][3] = 1.0f;
            }
        }
    }

    const auto makeBuf = [&](const char* name, const UInt64 size, const UInt32 stride, const bool uav)
    {
        rhi::resource::BufferCreateDesc d = rhi::resource::BufferCreateDesc::createStructured(name, size, stride);
        d.usage |= rhi::resource::BufferUsageFlags::KeepCPUAccessible;
        if (uav)
        {
            d.usage |= rhi::resource::BufferUsageFlags::UnorderedAccess;
            d.initialState = rhi::sync::ResourceAccess::UAVCompute;
        }
        else
        {
            d.initialState = rhi::sync::ResourceAccess::SRVCompute;
        }
        return cmdList.createBuffer(d);
    };

    const rhi::resource::BufferRef currSurfBuf =
        makeBuf("DenCurrSurf", kPixelCount * sizeof(RestirSurface), sizeof(RestirSurface), false);
    const rhi::resource::BufferRef prevSurfBuf =
        makeBuf("DenPrevSurf", kPixelCount * sizeof(RestirSurface), sizeof(RestirSurface), false);
    const rhi::resource::BufferRef noisyBuf = makeBuf("DenNoisy", kPixelCount * 16u, 16u, false);
    const rhi::resource::BufferRef histA =
        makeBuf("DenHistA", kPixelCount * sizeof(DenoiserHistory), sizeof(DenoiserHistory), true);
    const rhi::resource::BufferRef histB =
        makeBuf("DenHistB", kPixelCount * sizeof(DenoiserHistory), sizeof(DenoiserHistory), true);
    const rhi::resource::BufferRef outHdrBuf = makeBuf("DenOutHdr", kPixelCount * 16u, 16u, true);

    const auto uploadSurfaces = [&](rhi::resource::Buffer* dst, const gp::Vector<RestirSurface>& data)
    {
        void* p = cmdList.lockBuffer(
            dst, 0u, data.size() * sizeof(RestirSurface), rhi::resource::ResourceLockMode::WriteOnly
        );
        gp::memory::copyMemory(p, data.data(), data.size() * sizeof(RestirSurface));
        cmdList.unlockBuffer(dst);
    };
    uploadSurfaces(currSurfBuf.get(), surfaces);
    uploadSurfaces(prevSurfBuf.get(), surfaces);

    {
        gp::Vector<DenoiserHistory> empty(kPixelCount);
        void* pA = cmdList.lockBuffer(
            histA.get(), 0u, kPixelCount * sizeof(DenoiserHistory), rhi::resource::ResourceLockMode::WriteOnly
        );
        gp::memory::copyMemory(pA, empty.data(), kPixelCount * sizeof(DenoiserHistory));
        cmdList.unlockBuffer(histA.get());
        void* pB = cmdList.lockBuffer(
            histB.get(), 0u, kPixelCount * sizeof(DenoiserHistory), rhi::resource::ResourceLockMode::WriteOnly
        );
        gp::memory::copyMemory(pB, empty.data(), kPixelCount * sizeof(DenoiserHistory));
        cmdList.unlockBuffer(histB.get());
    }

    const auto makeSrv = [&](rhi::resource::Buffer* buf, const UInt32 stride, const UInt32 count)
    {
        return cmdList.createShaderResourceView(
            buf,
            rhi::view::ViewDesc::createBufferSRV()
                .setType(rhi::view::BufferViewType::Structured)
                .setStride(stride)
                .setNumElements(count)
                .asViewDesc()
        );
    };
    const auto makeUav = [&](rhi::resource::Buffer* buf, const UInt32 stride, const UInt32 count)
    {
        return cmdList.createUnorderedAccessView(
            buf,
            rhi::view::ViewDesc::createBufferUAV()
                .setType(rhi::view::BufferViewType::Structured)
                .setStride(stride)
                .setNumElements(count)
                .asViewDesc()
        );
    };

    const rhi::view::ShaderResourceViewRef currSurfSrv = makeSrv(currSurfBuf.get(), sizeof(RestirSurface), kPixelCount);
    const rhi::view::ShaderResourceViewRef prevSurfSrv = makeSrv(prevSurfBuf.get(), sizeof(RestirSurface), kPixelCount);
    const rhi::view::ShaderResourceViewRef noisySrv = makeSrv(noisyBuf.get(), 16u, kPixelCount);
    const rhi::view::ShaderResourceViewRef histASrv = makeSrv(histA.get(), sizeof(DenoiserHistory), kPixelCount);
    const rhi::view::ShaderResourceViewRef histBSrv = makeSrv(histB.get(), sizeof(DenoiserHistory), kPixelCount);
    const rhi::view::UnorderedAccessViewRef histAUav = makeUav(histA.get(), sizeof(DenoiserHistory), kPixelCount);
    const rhi::view::UnorderedAccessViewRef histBUav = makeUav(histB.get(), sizeof(DenoiserHistory), kPixelCount);
    const rhi::view::UnorderedAccessViewRef outHdrUav = makeUav(outHdrBuf.get(), 16u, kPixelCount);

    cmdList.transition(
        rhi::sync::TransitionInfo(
            histA.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::SRVCompute
        )
    );

    const rhi::shader::ShaderHash hash{};
    const rhi::shader::ComputeShaderRef temporalCS = rhi->createComputeShader(
        compileTestShader(
            "pathtracing/SpatiotemporalDenoiser.hlsl",
            "mainTemporalReprojectCS",
            rhi::shader::ShaderFrequency::Compute,
            shaderc::ShaderModel::SM_6_6
        ),
        hash
    );
    const rhi::shader::ComputeShaderRef atrousCS = rhi->createComputeShader(
        compileTestShader(
            "pathtracing/SpatiotemporalDenoiser.hlsl",
            "mainAtrousWaveletCS",
            rhi::shader::ShaderFrequency::Compute,
            shaderc::ShaderModel::SM_6_6
        ),
        hash
    );
    ASSERT_TRUE(temporalCS.isValid());
    ASSERT_TRUE(atrousCS.isValid());
    const rhi::pipeline::ComputePipelineStateRef temporalPSO = rhi->createComputePipelineState(temporalCS.get());
    const rhi::pipeline::ComputePipelineStateRef atrousPSO = rhi->createComputePipelineState(atrousCS.get());
    ASSERT_TRUE(temporalPSO.isValid());
    ASSERT_TRUE(atrousPSO.isValid());

    // Run 8 temporal frames + 3 A-Trous wavelet iterations (stepSize = 1, 2, 4) per frame.
    Float32 firstNoisy[kPixelCount][4]{};
    Float32 denoisedHdr[kPixelCount][4]{};
    Float32 firstNoisyRmse = 0.0f;

    const auto runDenoiserFrame = [&](const UInt32 frameIdx, const bool hasPrev, const Float32 noisyIn[kPixelCount][4])
    {
        void* pN =
            cmdList.lockBuffer(noisyBuf.get(), 0u, kPixelCount * 16u, rhi::resource::ResourceLockMode::WriteOnly);
        gp::memory::copyMemory(pN, noisyIn, kPixelCount * 16u);
        cmdList.unlockBuffer(noisyBuf.get());

        DenoiserParams params{};
        params.width = kW;
        params.height = kH;
        params.frameIndex = frameIdx;
        params.stepSize = 1u;
        params.hasPreviousFrame = hasPrev ? 1u : 0u;
        params.flags = static_cast<UInt32>(DenoiserFlags::Default);
        params.maxHistoryLength = 32.0f;
        params.minAlpha = 0.05f;
        params.depthThreshold = 0.10f;
        params.normalThreshold = 0.9063f;
        params.phiColor = 4.0f;
        params.phiNormal = 128.0f;
        params.phiDepth = 1.0f;
        params.phiRoughness = 4.0f;
        params.albedoFloor = 0.03f;
        params.finalModulate = 0u;

        // Pass 0: Temporal reprojection (reads histA, writes histB).
        cmdList.setComputePipelineState(temporalPSO.get());
        {
            rhi::shader::BatchedShaderParameters& b = cmdList.getScratchShaderParameters();
            b.setShaderParameter(0u, 0u, sizeof(params), &params);
            b.setShaderResourceViewParameter(1u, currSurfSrv.get());
            b.setShaderResourceViewParameter(2u, prevSurfSrv.get());
            b.setShaderResourceViewParameter(3u, noisySrv.get());
            b.setShaderResourceViewParameter(4u, histASrv.get());
            b.setUAVParameter(5u, histBUav.get());
            b.setUAVParameter(6u, outHdrUav.get());
            cmdList.setBatchedShaderParameters(temporalCS.get(), b);
            cmdList.dispatchComputeShader(kW / 8u, kH / 8u, 1u);
        }

        // 3 A-Trous passes: step 1 (B->A), step 2 (A->B), step 4 (B->A + finalModulate).
        // End state: histA holds latest filtered history (transitioned back to SRV for next frame's temporal input).
        const UInt32 steps[3] = { 1u, 2u, 4u };
        bool readFromB = true;
        for (UInt32 it = 0u; it < 3u; ++it)
        {
            rhi::resource::Buffer* const srcBuf = readFromB ? histB.get() : histA.get();
            rhi::resource::Buffer* const dstBuf = readFromB ? histA.get() : histB.get();
            cmdList.transition(
                rhi::sync::TransitionInfo(
                    srcBuf, rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::SRVCompute
                )
            );
            cmdList.transition(
                rhi::sync::TransitionInfo(
                    dstBuf, rhi::sync::ResourceAccess::SRVCompute, rhi::sync::ResourceAccess::UAVCompute
                )
            );

            params.stepSize = steps[it];
            params.finalModulate = (it == 2u) ? 1u : 0u;

            cmdList.setComputePipelineState(atrousPSO.get());
            rhi::shader::BatchedShaderParameters& b = cmdList.getScratchShaderParameters();
            b.setShaderParameter(0u, 0u, sizeof(params), &params);
            b.setShaderResourceViewParameter(1u, currSurfSrv.get());
            b.setShaderResourceViewParameter(2u, prevSurfSrv.get());
            b.setShaderResourceViewParameter(3u, noisySrv.get());
            b.setShaderResourceViewParameter(4u, readFromB ? histBSrv.get() : histASrv.get());
            b.setUAVParameter(5u, readFromB ? histAUav.get() : histBUav.get());
            b.setUAVParameter(6u, outHdrUav.get());
            cmdList.setBatchedShaderParameters(atrousCS.get(), b);
            cmdList.dispatchComputeShader(kW / 8u, kH / 8u, 1u);

            readFromB = !readFromB;
        }

        // After 3 iterations (B->A, A->B, B->A), histA is UAV and histB is SRV.
        // Flip back to histA=SRV (next frame history), histB=UAV.
        cmdList.transition(
            rhi::sync::TransitionInfo(
                histA.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::SRVCompute
            )
        );
        cmdList.transition(
            rhi::sync::TransitionInfo(
                histB.get(), rhi::sync::ResourceAccess::SRVCompute, rhi::sync::ResourceAccess::UAVCompute
            )
        );
        cmdList.transition(
            rhi::sync::TransitionInfo(
                outHdrBuf.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc
            )
        );
        cmdList.immediateFlush(rhi::command::ImmediateFlushType::FlushRHIThreadFlushResources);

        void* pOut =
            cmdList.lockBuffer(outHdrBuf.get(), 0u, kPixelCount * 16u, rhi::resource::ResourceLockMode::ReadOnly);
        ASSERT_NE(pOut, nullptr);
        gp::memory::copyMemory(denoisedHdr, pOut, kPixelCount * 16u);
        cmdList.unlockBuffer(outHdrBuf.get());

        cmdList.transition(
            rhi::sync::TransitionInfo(
                outHdrBuf.get(), rhi::sync::ResourceAccess::CopySrc, rhi::sync::ResourceAccess::UAVCompute
            )
        );
    };

    for (UInt32 f = 0u; f < 8u; ++f)
    {
        Float32 noisyFrame[kPixelCount][4]{};
        for (UInt32 i = 0u; i < kPixelCount; ++i)
        {
            const Float32 noiseScale = (i % kW < 16u) ? 0.65f : 0.12f;
            for (UInt32 c = 0u; c < 3u; ++c)
            {
                const Float32 val = groundTruth[i][c] + hashNoiseSigned(i, f, c) * noiseScale;
                noisyFrame[i][c] = (val > 0.0f) ? val : 0.0f;
            }
            noisyFrame[i][3] = 1.0f;
        }
        if (f == 0u)
        {
            gp::memory::copyMemory(firstNoisy, noisyFrame, sizeof(noisyFrame));
            firstNoisyRmse = computeRadianceRmse(firstNoisy, groundTruth, kPixelCount);
        }
        runDenoiserFrame(f, f > 0u, noisyFrame);
    }

    const Float32 denoisedRmse = computeRadianceRmse(denoisedHdr, groundTruth, kPixelCount);
    // 1. Massive noise reduction vs single noisy frame (> 4x RMSE reduction!).
    EXPECT_GT(firstNoisyRmse, 0.20f);
    EXPECT_LT(denoisedRmse, firstNoisyRmse * 0.25f)
        << "firstNoisyRmse=" << firstNoisyRmse << ", denoisedRmse=" << denoisedRmse;

    // 2. Albedo demodulation + remodulation must preserve razor-sharp checkerboard texture contrast!
    // Pixel (8, 8) has albedo 0.90 (GT=1.80); adjacent pixel (9, 8) has albedo 0.20 (GT=0.40).
    EXPECT_GT(denoisedHdr[8u * kW + 8u][0], 1.45f);
    EXPECT_LT(denoisedHdr[8u * kW + 9u][0], 0.55f);

    // 3. Geometric edge stopping: pixel (16, 16) on dark right half (GT=0.20) must NOT bleed from bright left half!
    EXPECT_NEAR(denoisedHdr[16u * kW + 16u][0], 0.20f, 0.08f);

    // 4. Disocclusion rejection (zero ghosting): sudden depth+normal jump on a 4x4 block at (4..7, 4..7)
    //    with motion vectors pointing to bright pixels and new dark radiance (0.05).
    Float32 disoccNoisy[kPixelCount][4]{};
    gp::memory::copyMemory(disoccNoisy, groundTruth, sizeof(disoccNoisy));
    for (UInt32 y = 4u; y < 8u; ++y)
    {
        for (UInt32 x = 4u; x < 8u; ++x)
        {
            const UInt32 idx = y * kW + x;
            surfaces[idx].linearDepth = 15.0f;
            surfaces[idx].worldNormal[0] = 1.0f;
            surfaces[idx].worldNormal[1] = 0.0f;
            surfaces[idx].worldNormal[2] = 0.0f;
            surfaces[idx].albedo[0] = 0.50f;
            surfaces[idx].albedo[1] = 0.50f;
            surfaces[idx].albedo[2] = 0.50f;
            surfaces[idx].motionVector[0] = 2.0f / static_cast<Float32>(kW);
            surfaces[idx].motionVector[1] = 0.0f;
            disoccNoisy[idx][0] = 0.05f;
            disoccNoisy[idx][1] = 0.05f;
            disoccNoisy[idx][2] = 0.05f;
        }
    }
    uploadSurfaces(currSurfBuf.get(), surfaces);
    runDenoiserFrame(8u, true, disoccNoisy);
    // Center of disoccluded block (5, 5) must adapt immediately to ~0.05 without ghosting old 1.80 history!
    EXPECT_LT(denoisedHdr[5u * kW + 5u][0], 0.15f);

    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u);
}

TEST(PathTracerDenoiserTest, ReferenceModeProgressiveAccumulationMatchesGroundTruthOnVulkan)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }

    // Verify `r.PathTracing.ReferenceMode` CVar toggle.
    setPathTracingReferenceMode(true);
    EXPECT_TRUE(isPathTracingReferenceModeEnabled());

    rhi::DynamicRHI* const rhi = rhi::getDynamicRHI();
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();

    constexpr UInt32 kW = 16u;
    constexpr UInt32 kH = 16u;
    constexpr UInt32 kPixelCount = kW * kH;

    gp::Vector<RestirSurface> surfaces(kPixelCount);
    Float32 groundTruth[kPixelCount][4]{};
    for (UInt32 y = 0u; y < kH; ++y)
    {
        for (UInt32 x = 0u; x < kW; ++x)
        {
            const UInt32 idx = y * kW + x;
            surfaces[idx].valid = 1u;
            surfaces[idx].linearDepth = 4.0f;
            // Spatially varying ground-truth HDR radiance (tests zero spatial blur in ReferenceMode!).
            groundTruth[idx][0] = 0.4f + 1.2f * (static_cast<Float32>(x) / static_cast<Float32>(kW - 1u));
            groundTruth[idx][1] = 0.3f + 0.9f * (static_cast<Float32>(y) / static_cast<Float32>(kH - 1u));
            groundTruth[idx][2] = 0.5f;
            groundTruth[idx][3] = 1.0f;
        }
    }

    const auto makeBuf = [&](const char* name, const UInt64 size, const UInt32 stride, const bool uav)
    {
        rhi::resource::BufferCreateDesc d = rhi::resource::BufferCreateDesc::createStructured(name, size, stride);
        d.usage |= rhi::resource::BufferUsageFlags::KeepCPUAccessible;
        if (uav)
        {
            d.usage |= rhi::resource::BufferUsageFlags::UnorderedAccess;
            d.initialState = rhi::sync::ResourceAccess::UAVCompute;
        }
        else
        {
            d.initialState = rhi::sync::ResourceAccess::SRVCompute;
        }
        return cmdList.createBuffer(d);
    };

    const rhi::resource::BufferRef surfBuf =
        makeBuf("RefSurf", kPixelCount * sizeof(RestirSurface), sizeof(RestirSurface), false);
    const rhi::resource::BufferRef noisyBuf = makeBuf("RefNoisy", kPixelCount * 16u, 16u, false);
    const rhi::resource::BufferRef histA =
        makeBuf("RefHistA", kPixelCount * sizeof(DenoiserHistory), sizeof(DenoiserHistory), true);
    const rhi::resource::BufferRef histB =
        makeBuf("RefHistB", kPixelCount * sizeof(DenoiserHistory), sizeof(DenoiserHistory), true);
    const rhi::resource::BufferRef outHdrBuf = makeBuf("RefOutHdr", kPixelCount * 16u, 16u, true);

    {
        void* ps = cmdList.lockBuffer(
            surfBuf.get(), 0u, kPixelCount * sizeof(RestirSurface), rhi::resource::ResourceLockMode::WriteOnly
        );
        gp::memory::copyMemory(ps, surfaces.data(), kPixelCount * sizeof(RestirSurface));
        cmdList.unlockBuffer(surfBuf.get());
    }

    const auto makeSrv = [&](rhi::resource::Buffer* buf, const UInt32 stride, const UInt32 count)
    {
        return cmdList.createShaderResourceView(
            buf,
            rhi::view::ViewDesc::createBufferSRV()
                .setType(rhi::view::BufferViewType::Structured)
                .setStride(stride)
                .setNumElements(count)
                .asViewDesc()
        );
    };
    const auto makeUav = [&](rhi::resource::Buffer* buf, const UInt32 stride, const UInt32 count)
    {
        return cmdList.createUnorderedAccessView(
            buf,
            rhi::view::ViewDesc::createBufferUAV()
                .setType(rhi::view::BufferViewType::Structured)
                .setStride(stride)
                .setNumElements(count)
                .asViewDesc()
        );
    };

    const rhi::view::ShaderResourceViewRef surfSrv = makeSrv(surfBuf.get(), sizeof(RestirSurface), kPixelCount);
    const rhi::view::ShaderResourceViewRef noisySrv = makeSrv(noisyBuf.get(), 16u, kPixelCount);
    const rhi::view::ShaderResourceViewRef histASrv = makeSrv(histA.get(), sizeof(DenoiserHistory), kPixelCount);
    const rhi::view::ShaderResourceViewRef histBSrv = makeSrv(histB.get(), sizeof(DenoiserHistory), kPixelCount);
    const rhi::view::UnorderedAccessViewRef histAUav = makeUav(histA.get(), sizeof(DenoiserHistory), kPixelCount);
    const rhi::view::UnorderedAccessViewRef histBUav = makeUav(histB.get(), sizeof(DenoiserHistory), kPixelCount);
    const rhi::view::UnorderedAccessViewRef outHdrUav = makeUav(outHdrBuf.get(), 16u, kPixelCount);

    cmdList.transition(
        rhi::sync::TransitionInfo(
            histA.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::SRVCompute
        )
    );

    const rhi::shader::ShaderHash hash{};
    const rhi::shader::ComputeShaderRef temporalCS = rhi->createComputeShader(
        compileTestShader(
            "pathtracing/SpatiotemporalDenoiser.hlsl",
            "mainTemporalReprojectCS",
            rhi::shader::ShaderFrequency::Compute,
            shaderc::ShaderModel::SM_6_6
        ),
        hash
    );
    ASSERT_TRUE(temporalCS.isValid());
    const rhi::pipeline::ComputePipelineStateRef temporalPSO = rhi->createComputePipelineState(temporalCS.get());
    ASSERT_TRUE(temporalPSO.isValid());

    Float32 rmse1 = 0.0f;
    Float32 rmse64 = 0.0f;
    bool readFromA = true;

    for (UInt32 f = 0u; f < 64u; ++f)
    {
        Float32 noisyFrame[kPixelCount][4]{};
        for (UInt32 i = 0u; i < kPixelCount; ++i)
        {
            for (UInt32 c = 0u; c < 3u; ++c)
            {
                // Symmetric unbiased noise in [-0.3, +0.3] (strictly positive since GT >= 0.3).
                noisyFrame[i][c] = groundTruth[i][c] + hashNoiseSigned(i, f, c) * 0.30f;
            }
            noisyFrame[i][3] = 1.0f;
        }
        void* pN =
            cmdList.lockBuffer(noisyBuf.get(), 0u, kPixelCount * 16u, rhi::resource::ResourceLockMode::WriteOnly);
        gp::memory::copyMemory(pN, noisyFrame, kPixelCount * 16u);
        cmdList.unlockBuffer(noisyBuf.get());

        DenoiserParams params{};
        params.width = kW;
        params.height = kH;
        params.frameIndex = f;
        params.hasPreviousFrame = (f > 0u) ? 1u : 0u;
        params.flags = isPathTracingReferenceModeEnabled() ? static_cast<UInt32>(DenoiserFlags::ReferenceMode) : 0u;

        cmdList.setComputePipelineState(temporalPSO.get());
        rhi::shader::BatchedShaderParameters& b = cmdList.getScratchShaderParameters();
        b.setShaderParameter(0u, 0u, sizeof(params), &params);
        b.setShaderResourceViewParameter(1u, surfSrv.get());
        b.setShaderResourceViewParameter(2u, surfSrv.get());
        b.setShaderResourceViewParameter(3u, noisySrv.get());
        b.setShaderResourceViewParameter(4u, readFromA ? histASrv.get() : histBSrv.get());
        b.setUAVParameter(5u, readFromA ? histBUav.get() : histAUav.get());
        b.setUAVParameter(6u, outHdrUav.get());
        cmdList.setBatchedShaderParameters(temporalCS.get(), b);
        cmdList.dispatchComputeShader(kW / 8u, kH / 8u, 1u);

        // Ping-pong histA / histB for next progressive sample.
        rhi::resource::Buffer* const writtenBuf = readFromA ? histB.get() : histA.get();
        rhi::resource::Buffer* const oldSrcBuf = readFromA ? histA.get() : histB.get();
        cmdList.transition(
            rhi::sync::TransitionInfo(
                writtenBuf, rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::SRVCompute
            )
        );
        cmdList.transition(
            rhi::sync::TransitionInfo(
                oldSrcBuf, rhi::sync::ResourceAccess::SRVCompute, rhi::sync::ResourceAccess::UAVCompute
            )
        );
        readFromA = !readFromA;

        if (f == 0u || f == 63u)
        {
            cmdList.transition(
                rhi::sync::TransitionInfo(
                    outHdrBuf.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc
                )
            );
            cmdList.immediateFlush(rhi::command::ImmediateFlushType::FlushRHIThreadFlushResources);
            Float32 outHdr[kPixelCount][4]{};
            void* pOut =
                cmdList.lockBuffer(outHdrBuf.get(), 0u, kPixelCount * 16u, rhi::resource::ResourceLockMode::ReadOnly);
            gp::memory::copyMemory(outHdr, pOut, kPixelCount * 16u);
            cmdList.unlockBuffer(outHdrBuf.get());
            cmdList.transition(
                rhi::sync::TransitionInfo(
                    outHdrBuf.get(), rhi::sync::ResourceAccess::CopySrc, rhi::sync::ResourceAccess::UAVCompute
                )
            );
            if (f == 0u)
            {
                rmse1 = computeRadianceRmse(outHdr, groundTruth, kPixelCount);
            }
            else
            {
                rmse64 = computeRadianceRmse(outHdr, groundTruth, kPixelCount);
            }
        }
        else
        {
            cmdList.immediateFlush(rhi::command::ImmediateFlushType::FlushRHIThreadFlushResources);
        }
    }

    // Verify uncapped historyLength == 64 on the latest written history buffer.
    rhi::resource::Buffer* const finalHistBuf = readFromA ? histA.get() : histB.get();
    cmdList.transition(
        rhi::sync::TransitionInfo(
            finalHistBuf, rhi::sync::ResourceAccess::SRVCompute, rhi::sync::ResourceAccess::CopySrc
        )
    );
    cmdList.immediateFlush(rhi::command::ImmediateFlushType::FlushRHIThreadFlushResources);
    DenoiserHistory finalHist[kPixelCount]{};
    void* pH = cmdList.lockBuffer(
        finalHistBuf, 0u, kPixelCount * sizeof(DenoiserHistory), rhi::resource::ResourceLockMode::ReadOnly
    );
    gp::memory::copyMemory(finalHist, pH, kPixelCount * sizeof(DenoiserHistory));
    cmdList.unlockBuffer(finalHistBuf);

    EXPECT_NEAR(finalHist[0].historyLength, 64.0f, 1e-3f);
    // Unbiased 1/sqrt(N) convergence: 64 samples -> ~8x RMSE drop (< 0.25x rmse1 and < 0.04 absolute)!
    EXPECT_GT(rmse1, 0.12f);
    EXPECT_LT(rmse64, rmse1 * 0.25f) << "rmse1=" << rmse1 << ", rmse64=" << rmse64;
    EXPECT_LT(rmse64, 0.04f);

    setPathTracingReferenceMode(false);
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u);
}

}   // namespace gp::renderer::tests
