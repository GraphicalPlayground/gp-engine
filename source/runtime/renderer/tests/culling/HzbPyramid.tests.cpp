// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "culling/HzbPyramid.hpp"
#include "../support/RendererTestRHI.hpp"
#include "../support/TestShaderCompiler.hpp"
#include "commands/CommandListImmediate.hpp"
#include "containers/arrays/Vector.hpp"
#include "core/ResourceEnums.hpp"
#include "deferred/DeferredRenderer.hpp"   // IWYU pragma: keep
#include "device/DynamicRHI.hpp"
#include "maths/base/Arithmetic.hpp"
#include "maths/base/FloatingPoint.hpp"
#include "memory/Memory.hpp"
#include "pipeline/ComputePipelineState.hpp"
#include "resources/Buffer.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "resources/Texture.hpp"   // IWYU pragma: keep
#include "resources/TextureCreateDesc.hpp"
#include "shaders/ComputeShader.hpp"
#include "shaders/ShaderParameters.hpp"
#include "sync/Transition.hpp"   // IWYU pragma: keep
#include "views/UnorderedAccessView.hpp"
#include "views/ViewDesc.hpp"
#include <algorithm>
#include <cmath>
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

// Compile-time contract checks for power-of-two mip-0 sizing, full mip chain count, and 64x64 SPD tile dispatch.
static_assert(computeHzbExtent(0u) == 1u);
static_assert(computeHzbExtent(1u) == 1u);
static_assert(computeHzbExtent(48u) == 32u);
static_assert(computeHzbExtent(64u) == 64u);
static_assert(computeHzbExtent(300u) == 256u);
static_assert(computeHzbExtent(720u) == 512u);
static_assert(computeHzbExtent(1080u) == 1024u);
static_assert(computeHzbExtent(1280u) == 1024u);
static_assert(computeHzbExtent(1920u) == 1024u);
static_assert(computeHzbExtent(2560u) == 2048u);
static_assert(computeHzbExtent(3840u) == 2048u);
static_assert(computeHzbExtent(4096u) == 4096u);
static_assert(computeHzbExtent(7680u) == 4096u);

static_assert(computeHzbMipCount(1u, 1u) == 1u);
static_assert(computeHzbMipCount(64u, 32u) == 7u);
static_assert(computeHzbMipCount(256u, 128u) == 9u);
static_assert(computeHzbMipCount(1024u, 512u) == 11u);
static_assert(computeHzbMipCount(2048u, 1024u) == 12u);
static_assert(computeHzbMipCount(4096u, 4096u) == 13u);

static_assert(computeHzbDispatchGroups(1u) == 1u);
static_assert(computeHzbDispatchGroups(64u) == 1u);
static_assert(computeHzbDispatchGroups(65u) == 2u);
static_assert(computeHzbDispatchGroups(256u) == 4u);
static_assert(computeHzbDispatchGroups(4096u) == 64u);

/// @brief Builds a deterministic Reverse-Z depth field `[0, 1]` containing gradients, near occluders, and isolated
///        single-pixel far-plane (`0.0f`) pinholes at corners and tile boundaries.
/// @param[in] width Source depth width in pixels.
/// @param[in] height Source depth height in pixels.
/// @param[in] phaseOffset Variation seed so consecutive dispatches produce distinct pyramids.
/// @return Row-major depth values in `[0.0f, 1.0f]`.
[[nodiscard]] gp::Vector<gp::Float32>
    makeTestReverseZDepth(const gp::UInt32 width, const gp::UInt32 height, const gp::UInt32 phaseOffset)
{
    gp::Vector<gp::Float32> depth(static_cast<gp::USize>(width) * static_cast<gp::USize>(height), 0.9f);
    for (gp::UInt32 y = 0u; y < height; ++y)
    {
        for (gp::UInt32 x = 0u; x < width; ++x)
        {
            const gp::UInt32 h = ((x * 73856093u) ^ (y * 19349663u) ^ (phaseOffset * 83492791u)) & 0xFFFFu;
            const gp::Float32 base = 0.25f + (static_cast<gp::Float32>(h) / 65535.0f) * 0.70f;
            depth[static_cast<gp::USize>(y) * width + x] = base;
        }
    }

    // Plant isolated far-plane / low-depth spikes across tile boundaries so any dropped tap or OOB poisoning shows up.
    if (width > 1u && height > 1u)
    {
        depth[0u] = 0.125f;
        depth[static_cast<gp::USize>(height - 1u) * width + (width - 1u)] = 0.0625f;
        const gp::UInt32 midX = width / 2u;
        const gp::UInt32 midY = height / 2u;
        depth[static_cast<gp::USize>(midY) * width + midX] = (phaseOffset == 0u) ? 0.03125f : 0.015625f;
    }
    return depth;
}

/// @brief Computes the exact CPU conservative min-depth reference across every mip level down to `1x1`.
/// @param[in] sourceDepth Row-major source depth buffer.
/// @param[in] srcWidth Source width in pixels.
/// @param[in] srcHeight Source height in pixels.
/// @param[in] hzbWidth Power-of-two Hi-Z mip-0 width in texels.
/// @param[in] hzbHeight Power-of-two Hi-Z mip-0 height in texels.
/// @return Per-mip row-major conservative min-depth buffers (`[0 .. mipCount - 1]`).
[[nodiscard]] gp::Vector<gp::Vector<gp::Float32>> computeReferenceHzbPyramid(
    const gp::Vector<gp::Float32>& sourceDepth,
    const gp::UInt32 srcWidth,
    const gp::UInt32 srcHeight,
    const gp::UInt32 hzbWidth,
    const gp::UInt32 hzbHeight
)
{
    const gp::UInt32 mipCount = computeHzbMipCount(hzbWidth, hzbHeight);
    gp::Vector<gp::Vector<gp::Float32>> pyramid(mipCount);

    // Mip 0: conservative footprint reduction from sourceDepth (matching BuildHZB.hlsl).
    const gp::Float32 scaleX = static_cast<gp::Float32>(srcWidth) / static_cast<gp::Float32>(hzbWidth);
    const gp::Float32 scaleY = static_cast<gp::Float32>(srcHeight) / static_cast<gp::Float32>(hzbHeight);
    pyramid[0].resize(static_cast<gp::USize>(hzbWidth) * static_cast<gp::USize>(hzbHeight), 1.0f);
    for (gp::UInt32 y = 0u; y < hzbHeight; ++y)
    {
        const gp::UInt32 pyMin = gp::math::min(
            static_cast<gp::UInt32>(gp::math::floor(static_cast<gp::Float32>(y) * scaleY)), srcHeight - 1u
        );
        const gp::UInt32 pyMaxRaw = static_cast<gp::UInt32>(std::ceil(static_cast<gp::Float32>(y + 1u) * scaleY));
        const gp::UInt32 pyMax = gp::math::min(gp::math::max(pyMaxRaw, pyMin + 1u) - 1u, srcHeight - 1u);

        for (gp::UInt32 x = 0u; x < hzbWidth; ++x)
        {
            const gp::UInt32 pxMin = gp::math::min(
                static_cast<gp::UInt32>(gp::math::floor(static_cast<gp::Float32>(x) * scaleX)), srcWidth - 1u
            );
            const gp::UInt32 pxMaxRaw = static_cast<gp::UInt32>(std::ceil(static_cast<gp::Float32>(x + 1u) * scaleX));
            const gp::UInt32 pxMax = gp::math::min(gp::math::max(pxMaxRaw, pxMin + 1u) - 1u, srcWidth - 1u);

            gp::Float32 minDepth = 1.0f;
            for (gp::UInt32 py = pyMin; py <= pyMax; ++py)
            {
                for (gp::UInt32 px = pxMin; px <= pxMax; ++px)
                {
                    minDepth = gp::math::min(minDepth, sourceDepth[static_cast<gp::USize>(py) * srcWidth + px]);
                }
            }
            pyramid[0][static_cast<gp::USize>(y) * hzbWidth + x] = minDepth;
        }
    }

    // Mips 1..mipCount-1: exact 2x2 (or 2x1 / 1x2 on non-square tails) conservative min reduction down to 1x1.
    for (gp::UInt32 mip = 1u; mip < mipCount; ++mip)
    {
        const gp::UInt32 prevW = computeHzbMipExtent(hzbWidth, mip - 1u);
        const gp::UInt32 prevH = computeHzbMipExtent(hzbHeight, mip - 1u);
        const gp::UInt32 curW = computeHzbMipExtent(hzbWidth, mip);
        const gp::UInt32 curH = computeHzbMipExtent(hzbHeight, mip);
        const gp::Vector<gp::Float32>& prevMip = pyramid[mip - 1u];
        gp::Vector<gp::Float32>& curMip = pyramid[mip];
        curMip.resize(static_cast<gp::USize>(curW) * static_cast<gp::USize>(curH), 1.0f);

        for (gp::UInt32 y = 0u; y < curH; ++y)
        {
            for (gp::UInt32 x = 0u; x < curW; ++x)
            {
                gp::Float32 minDepth = 1.0f;
                for (gp::UInt32 oy = 0u; oy < 2u; ++oy)
                {
                    const gp::UInt32 sy = y * 2u + oy;
                    if (sy >= prevH)
                    {
                        continue;
                    }
                    for (gp::UInt32 ox = 0u; ox < 2u; ++ox)
                    {
                        const gp::UInt32 sx = x * 2u + ox;
                        if (sx >= prevW)
                        {
                            continue;
                        }
                        minDepth = gp::math::min(minDepth, prevMip[static_cast<gp::USize>(sy) * prevW + sx]);
                    }
                }
                curMip[static_cast<gp::USize>(y) * curW + x] = minDepth;
            }
        }
    }

    return pyramid;
}

/// @brief Dispatches the live Vulkan `BuildHZB.hlsl` compute shader on a Reverse-Z depth texture and verifies every
///        output mip (`0 .. mipCount - 1` down to `1x1`) against `computeReferenceHzbPyramid()`.
void runLiveVulkanHzbCase(
    rhi::shader::ComputeShader* const shader,
    rhi::pipeline::ComputePipelineState* const pipeline,
    rhi::resource::Buffer* const spdCounterBuffer,
    rhi::view::UnorderedAccessView* const spdCounterUav,
    const gp::UInt32 srcWidth,
    const gp::UInt32 srcHeight,
    const gp::UInt32 phaseOffset
)
{
    rhi::DynamicRHI* const rhi = rhi::getDynamicRHI();
    ASSERT_NE(rhi, nullptr);
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();

    const gp::UInt32 hzbWidth = computeHzbExtent(srcWidth);
    const gp::UInt32 hzbHeight = computeHzbExtent(srcHeight);
    const gp::UInt32 mipCount = computeHzbMipCount(hzbWidth, hzbHeight);

    const gp::Vector<gp::Float32> srcDepth = makeTestReverseZDepth(srcWidth, srcHeight, phaseOffset);
    const gp::Vector<gp::Vector<gp::Float32>> expectedMips =
        computeReferenceHzbPyramid(srcDepth, srcWidth, srcHeight, hzbWidth, hzbHeight);
    ASSERT_EQ(expectedMips.size(), mipCount);

    // Create source Reverse-Z depth texture (R32_Float sampled identically to D32_Float via Texture2D<float>).
    const rhi::resource::TextureCreateDesc srcDesc = rhi::resource::TextureCreateDesc::create2D(
                                                         "TestSceneDepth",
                                                         static_cast<gp::Int32>(srcWidth),
                                                         static_cast<gp::Int32>(srcHeight),
                                                         rhi::PixelFormat::R32_Float
    )
                                                         .setFlags(rhi::resource::TextureCreateFlags::ShaderResource)
                                                         .setInitialState(rhi::sync::ResourceAccess::SRVCompute);
    const rhi::resource::TextureRef srcTex = cmdList.createTexture(srcDesc);
    ASSERT_TRUE(srcTex.isValid());

    rhi::resource::UpdateTextureRegion2D region{};
    region.width = srcWidth;
    region.height = srcHeight;
    rhi->updateTexture2D(
        cmdList,
        srcTex.get(),
        0u,
        region,
        srcWidth * static_cast<gp::UInt32>(sizeof(gp::Float32)),
        reinterpret_cast<const gp::UInt8*>(srcDepth.data())
    );

    // Create full-chain R32_Float Hi-Z pyramid texture down to 1x1.
    const rhi::resource::TextureCreateDesc hzbDesc =
        rhi::resource::TextureCreateDesc::create2D(
            "TestHZB", static_cast<gp::Int32>(hzbWidth), static_cast<gp::Int32>(hzbHeight), rhi::PixelFormat::R32_Float
        )
            .setNumMips(static_cast<gp::UInt8>(mipCount))
            .setFlags(rhi::resource::TextureCreateFlags::ShaderResource | rhi::resource::TextureCreateFlags::UAV)
            .setInitialState(rhi::sync::ResourceAccess::UAVCompute);
    const rhi::resource::TextureRef hzbTex = cmdList.createTexture(hzbDesc);
    ASSERT_TRUE(hzbTex.isValid());

    rhi::resource::TextureRef dummyMipsTex{};
    if (mipCount < kMaxHzbMipCount)
    {
        const rhi::resource::TextureCreateDesc dummyDesc =
            rhi::resource::TextureCreateDesc::create2DArray(
                "TestHZBDummyMips", 1, 1, static_cast<gp::UInt16>(kMaxHzbMipCount), rhi::PixelFormat::R32_Float
            )
                .setFlags(rhi::resource::TextureCreateFlags::ShaderResource | rhi::resource::TextureCreateFlags::UAV)
                .setInitialState(rhi::sync::ResourceAccess::UAVCompute);
        dummyMipsTex = cmdList.createTexture(dummyDesc);
        ASSERT_TRUE(dummyMipsTex.isValid());
    }

    rhi::view::UnorderedAccessViewRef mipUavs[kMaxHzbMipCount]{};
    for (gp::UInt32 mip = 0u; mip < mipCount; ++mip)
    {
        const rhi::view::ViewDesc uavDesc = rhi::view::ViewDesc::createTextureUAV()
                                                .setDimension(rhi::resource::TextureDimension::Texture2D)
                                                .setMipLevel(static_cast<gp::UInt8>(mip))
                                                .asViewDesc();
        mipUavs[mip] = rhi->createUnorderedAccessView(cmdList, hzbTex.get(), uavDesc);
        ASSERT_TRUE(mipUavs[mip].isValid()) << "Failed to create UAV for HZB mip " << mip;
    }
    for (gp::UInt32 mip = mipCount; mip < kMaxHzbMipCount; ++mip)
    {
        const rhi::view::ViewDesc dummySliceDesc = rhi::view::ViewDesc::createTextureUAV()
                                                       .setDimension(rhi::resource::TextureDimension::Texture2D)
                                                       .setMipLevel(0u)
                                                       .setArrayRange(static_cast<gp::UInt16>(mip), 1u)
                                                       .asViewDesc();
        mipUavs[mip] = rhi->createUnorderedAccessView(cmdList, dummyMipsTex.get(), dummySliceDesc);
        ASSERT_TRUE(mipUavs[mip].isValid()) << "Failed to create dummy UAV for HZB mip " << mip;
    }

    const BuildHzbParams globals = makeBuildHzbParams(srcWidth, srcHeight, hzbWidth, hzbHeight);
    cmdList.setComputePipelineState(pipeline);
    rhi::shader::BatchedShaderParameters& params = cmdList.getScratchShaderParameters();
    params.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(globals)), &globals);
    params.setShaderTexture(1u, srcTex.get());
    for (gp::UInt32 mip = 0u; mip < kMaxHzbMipCount; ++mip)
    {
        params.setUAVParameter(2u + mip, mipUavs[mip].get());
    }
    params.setUAVParameter(2u + kMaxHzbMipCount, spdCounterUav);
    cmdList.setBatchedShaderParameters(shader, params);
    cmdList.dispatchComputeShader(globals.spdParams[2], globals.spdParams[3], 1u);

    const rhi::sync::TransitionInfo postTransitions[2] = {
        rhi::sync::TransitionInfo(
            hzbTex.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc
        ),
        rhi::sync::TransitionInfo(
            spdCounterBuffer, rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::UAVCompute
        ),
    };
    cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(postTransitions, 2u));
    cmdList.blockUntilGPUIdle(true);

    // Read back EVERY mip level from mip 0 all the way down to the 1x1 tail mip and verify exact conservative min.
    for (gp::UInt32 mip = 0u; mip < mipCount; ++mip)
    {
        const gp::UInt32 mipW = computeHzbMipExtent(hzbWidth, mip);
        const gp::UInt32 mipH = computeHzbMipExtent(hzbHeight, mip);

        rhi::resource::TextureLockArgs lockArgs{};
        lockArgs.texture = hzbTex.get();
        lockArgs.mipIndex = mip;
        lockArgs.lockMode = rhi::resource::ResourceLockMode::ReadOnly;
        const rhi::resource::TextureLockResult locked = rhi->lockTexture(cmdList, lockArgs);
        ASSERT_NE(locked.data, nullptr) << "Failed to lock HZB mip " << mip;

        const gp::Vector<gp::Float32>& expected = expectedMips[mip];
        const gp::UInt8* const baseBytes = static_cast<const gp::UInt8*>(locked.data);
        for (gp::UInt32 y = 0u; y < mipH; ++y)
        {
            const gp::Float32* const row = reinterpret_cast<const gp::Float32*>(baseBytes + y * locked.stride);
            for (gp::UInt32 x = 0u; x < mipW; ++x)
            {
                EXPECT_FLOAT_EQ(row[x], expected[static_cast<gp::USize>(y) * mipW + x])
                    << "Mismatch at src=" << srcWidth << "x" << srcHeight << " mip=" << mip << " (" << mipW << "x"
                    << mipH << ") texel=(" << x << "," << y << ")";
            }
        }
        rhi->unlockTexture(cmdList, lockArgs);
    }

    // Verify global min invariant on the 1x1 tail mip: equals the global minimum of the entire source depth buffer.
    const gp::Float32 globalSourceMin = *std::min_element(srcDepth.begin(), srcDepth.end());
    EXPECT_FLOAT_EQ(expectedMips[mipCount - 1u][0u], globalSourceMin);
}

}   // namespace

TEST(HzbPyramidMathTest, FullChainTerminatesAtOneByOneForDiverseResolutions)
{
    struct ResolutionCase
    {
        gp::UInt32 renderW;
        gp::UInt32 renderH;
        gp::UInt32 expectedHzbW;
        gp::UInt32 expectedHzbH;
        gp::UInt32 expectedMips;
    };

    constexpr ResolutionCase kCases[] = {
        {    1u,    1u,    1u,    1u,  1u },
        {   16u,   16u,   16u,   16u,  5u },
        {   64u,   48u,   64u,   32u,  7u },
        {  128u,   32u,  128u,   32u,  8u },
        {   32u,  128u,   32u,  128u,  8u },
        {  300u,  180u,  256u,  128u,  9u },
        { 1280u,  720u, 1024u,  512u, 11u },
        { 1920u, 1080u, 1024u, 1024u, 11u },
        { 2560u, 1440u, 2048u, 1024u, 12u },
        { 3840u, 2160u, 2048u, 2048u, 12u },
        { 7680u, 4320u, 4096u, 4096u, 13u },
    };

    for (const ResolutionCase& c: kCases)
    {
        const gp::UInt32 hzbW = computeHzbExtent(c.renderW);
        const gp::UInt32 hzbH = computeHzbExtent(c.renderH);
        const gp::UInt32 mipCount = computeHzbMipCount(hzbW, hzbH);

        EXPECT_EQ(hzbW, c.expectedHzbW) << c.renderW << "x" << c.renderH;
        EXPECT_EQ(hzbH, c.expectedHzbH) << c.renderW << "x" << c.renderH;
        EXPECT_EQ(mipCount, c.expectedMips) << c.renderW << "x" << c.renderH;
        EXPECT_LE(mipCount, kMaxHzbMipCount);
        EXPECT_EQ(hzbW & (hzbW - 1u), 0u) << "HZB width must be a power of two.";
        EXPECT_EQ(hzbH & (hzbH - 1u), 0u) << "HZB height must be a power of two.";
        EXPECT_EQ(computeHzbMipExtent(hzbW, mipCount - 1u), 1u);
        EXPECT_EQ(computeHzbMipExtent(hzbH, mipCount - 1u), 1u);

        const BuildHzbParams params = makeBuildHzbParams(c.renderW, c.renderH, hzbW, hzbH);
        EXPECT_FLOAT_EQ(params.sourceSize[0], static_cast<gp::Float32>(c.renderW));
        EXPECT_FLOAT_EQ(params.sourceSize[1], static_cast<gp::Float32>(c.renderH));
        EXPECT_FLOAT_EQ(params.sourceSize[2], static_cast<gp::Float32>(hzbW));
        EXPECT_FLOAT_EQ(params.sourceSize[3], static_cast<gp::Float32>(hzbH));
        EXPECT_EQ(params.spdParams[0], mipCount);
        EXPECT_EQ(params.spdParams[2], computeHzbDispatchGroups(hzbW));
        EXPECT_EQ(params.spdParams[3], computeHzbDispatchGroups(hzbH));
        EXPECT_EQ(params.spdParams[1], params.spdParams[2] * params.spdParams[3]);
    }
}

TEST(HzbPyramidVulkanTest, SinglePassConservativeMinDepthMatchesReferenceAcrossAllMips)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(kVulkanRHIModuleName))
    {
        GTEST_SKIP() << kVulkanRHIModuleName << " is unavailable on this host.";
    }

    rhi::DynamicRHI* const rhi = rhi::getDynamicRHI();
    ASSERT_NE(rhi, nullptr);
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();

    const rhi::shader::ShaderHash shaderHash{};
    const rhi::shader::ComputeShaderRef shader = rhi->createComputeShader(
        compileTestShader("culling/BuildHZB.hlsl", "mainCS", rhi::shader::ShaderFrequency::Compute), shaderHash
    );
    ASSERT_TRUE(shader.isValid());

    const rhi::pipeline::ComputePipelineStateRef pipeline = rhi->createComputePipelineState(shader.get());
    ASSERT_TRUE(pipeline.isValid());

    // Persistent 4-byte atomic workgroup counter initialized once to 0; reused across dispatches to verify in-shader
    // reset.
    const rhi::resource::BufferCreateDesc counterDesc =
        rhi::resource::BufferCreateDesc::create(
            "TestHZBSpdCounter",
            static_cast<gp::UInt32>(sizeof(gp::UInt32)),
            static_cast<gp::UInt32>(sizeof(gp::UInt32)),
            rhi::resource::BufferUsageFlags::Static | rhi::resource::BufferUsageFlags::StructuredBuffer |
                rhi::resource::BufferUsageFlags::UnorderedAccess | rhi::resource::BufferUsageFlags::ShaderResource
        )
            .setInitialState(rhi::sync::ResourceAccess::CopyDest);
    const rhi::resource::BufferRef spdCounter = cmdList.createBuffer(counterDesc);
    ASSERT_TRUE(spdCounter.isValid());
    {
        void* const mapped = cmdList.lockBuffer(
            spdCounter.get(),
            0u,
            static_cast<gp::UInt32>(sizeof(gp::UInt32)),
            rhi::resource::ResourceLockMode::WriteOnly
        );
        ASSERT_NE(mapped, nullptr);
        gp::memory::setMemory(mapped, 0, sizeof(gp::UInt32));
        cmdList.unlockBuffer(spdCounter.get());
    }
    const rhi::sync::TransitionInfo counterToUav(
        spdCounter.get(), rhi::sync::ResourceAccess::CopyDest, rhi::sync::ResourceAccess::UAVCompute
    );
    cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&counterToUav, 1u));

    const rhi::view::ViewDesc counterUavDesc = rhi::view::ViewDesc::createBufferUAV()
                                                   .setType(rhi::view::BufferViewType::Structured)
                                                   .setStride(static_cast<gp::UInt32>(sizeof(gp::UInt32)))
                                                   .setNumElements(1u)
                                                   .asViewDesc();
    const rhi::view::UnorderedAccessViewRef spdCounterUav =
        rhi->createUnorderedAccessView(cmdList, spdCounter.get(), counterUavDesc);
    ASSERT_TRUE(spdCounterUav.isValid());

    // Case 1: Single-workgroup phase-1-only full chain (64x48 -> 64x32, 7 mips down to 1x1, non-square tail 2x1->1x1).
    runLiveVulkanHzbCase(shader.get(), pipeline.get(), spdCounter.get(), spdCounterUav.get(), 64u, 48u, 0u);

    // Case 2: Multi-workgroup phase-1 + phase-2 atomic-counter full chain (300x180 -> 256x128, 9 mips down to 1x1).
    runLiveVulkanHzbCase(shader.get(), pipeline.get(), spdCounter.get(), spdCounterUav.get(), 300u, 180u, 0u);

    // Case 3: Immediate second multi-workgroup dispatch reusing the same counter buffer (verifies counter reset to 0).
    runLiveVulkanHzbCase(shader.get(), pipeline.get(), spdCounter.get(), spdCounterUav.get(), 300u, 180u, 1u);

    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

}   // namespace gp::renderer::tests
