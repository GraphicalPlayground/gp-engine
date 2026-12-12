// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "../support/RendererTestRHI.hpp"
#include "../support/TestShaderCompiler.hpp"
#include "commands/CommandListImmediate.hpp"
#include "commands/CommandTypes.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "core/ClearValueBinding.hpp"
#include "core/ResourceEnums.hpp"
#include "device/DynamicRHI.hpp"
#include "device/RHIGlobals.hpp"
#include "geometry/Meshlet.hpp"
#include "maths/base/Arithmetic.hpp"
#include "maths/base/FloatingPoint.hpp"
#include "memory/Memory.hpp"
#include "pipeline/BlendStateDesc.hpp"
#include "pipeline/ComputePipelineState.hpp"    // IWYU pragma: keep
#include "pipeline/DepthStencilStateDesc.hpp"
#include "pipeline/GraphicsPipelineState.hpp"   // IWYU pragma: keep
#include "pipeline/GraphicsPipelineStateDesc.hpp"
#include "pipeline/RasterizerStateDesc.hpp"
#include "pipeline/SamplerStateDesc.hpp"
#include "resources/Buffer.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "resources/GeometryPool.hpp"
#include "resources/MaterialDesc.hpp"
#include "resources/Texture.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "scene/GpuScene.hpp"
#include "shaders/ComputeShader.hpp"       // IWYU pragma: keep
#include "shaders/PixelShader.hpp"         // IWYU pragma: keep
#include "shaders/ShaderParameters.hpp"
#include "shaders/VertexShader.hpp"        // IWYU pragma: keep
#include "sync/Transition.hpp"             // IWYU pragma: keep
#include "views/ShaderResourceView.hpp"    // IWYU pragma: keep
#include "views/UnorderedAccessView.hpp"   // IWYU pragma: keep
#include "views/ViewDesc.hpp"
#include "virtualgeometry/ClusterCulling.hpp"
#include "visbuffer/VisibilityBuffer.hpp"
#include <cmath>   // IWYU pragma: keep
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

/// @brief Uniform buffer payload matching `$Globals` of `VisBdaResolve.hlsl` (`176` bytes).
struct VisBdaResolveGlobals
{
    gp::Float32 viewProj[16]{};
    GeometryPoolAddresses geometryPool{};
    gp::Float32 viewportSize[4]{};
};

static_assert(sizeof(VisBdaResolveGlobals) == 176u, "VisBdaResolveGlobals must match VisBdaResolve.hlsl.");

/// @brief Uploads `data` into a new buffer and transitions it to `finalAccess`.
[[nodiscard]] rhi::resource::BufferRef createDerivTestBuffer(
    const char* const name,
    const gp::UInt32 byteSize,
    const gp::UInt32 stride,
    const void* const data,
    const rhi::resource::BufferUsageFlags usage,
    const rhi::sync::ResourceAccess finalAccess
)
{
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    rhi::resource::BufferRef buffer = cmdList.createBuffer(
        rhi::resource::BufferCreateDesc::create(name, byteSize, stride, usage)
            .setInitialState(rhi::sync::ResourceAccess::CopyDest)
    );
    if (!buffer.isValid())
    {
        return buffer;
    }
    void* const mapped = cmdList.lockBuffer(buffer.get(), 0u, byteSize, rhi::resource::ResourceLockMode::WriteOnly);
    if (mapped != nullptr)
    {
        if (data != nullptr)
        {
            gp::memory::copyMemory(mapped, data, byteSize);
        }
        else
        {
            gp::memory::setMemory(mapped, 0, byteSize);
        }
        cmdList.unlockBuffer(buffer.get());
    }
    const rhi::sync::TransitionInfo tr(buffer.get(), rhi::sync::ResourceAccess::CopyDest, finalAccess);
    cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&tr, 1u));
    return buffer;
}

/// @brief Builds a right-handed Reverse-Z perspective view-projection at the origin looking along `-Z`.
void makeDerivViewProj(gp::Float32 (&outVP)[16]) noexcept
{
    constexpr gp::Float32 kNear = 0.1f;
    constexpr gp::Float32 kFar = 100.0f;
    gp::memory::setMemory(outVP, 0, sizeof(outVP));
    outVP[0] = 1.0f;
    outVP[5] = 1.0f;
    outVP[10] = kNear / (kFar - kNear);
    outVP[11] = -1.0f;
    outVP[14] = (kNear * kFar) / (kFar - kNear);
}

/// @brief Reads back a 2D `R32_Float` texture into a tight `Float32` vector.
[[nodiscard]] gp::Vector<gp::Float32> readbackR32Float(rhi::resource::Texture* const tex, const gp::UInt32 extent)
{
    rhi::DynamicRHI* const rhi = rhi::getDynamicRHI();
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    gp::Vector<gp::Float32> pixels(static_cast<gp::USize>(extent) * extent, -1.0f);
    rhi::resource::TextureLockArgs lockArgs{};
    lockArgs.texture = tex;
    lockArgs.mipIndex = 0u;
    lockArgs.lockMode = rhi::resource::ResourceLockMode::ReadOnly;
    const rhi::resource::TextureLockResult locked = rhi->lockTexture(cmdList, lockArgs);
    if (locked.data != nullptr)
    {
        const gp::UInt32 rowBytes = extent * static_cast<gp::UInt32>(sizeof(gp::Float32));
        for (gp::UInt32 y = 0u; y < extent; ++y)
        {
            gp::memory::copyMemory(
                reinterpret_cast<gp::UInt8*>(pixels.data()) + static_cast<gp::USize>(y) * rowBytes,
                static_cast<const gp::UInt8*>(locked.data) + static_cast<gp::USize>(y) * locked.stride,
                rowBytes
            );
        }
        rhi->unlockTexture(cmdList, lockArgs);
    }
    return pixels;
}

}   // namespace

/// @brief Verifies analytic perspective-correct barycentrics and screen-space Jacobian (`ddx`/`ddy`) match central
///        finite differences on a steeply foreshortened perspective triangle, and handle degenerate triangles safely.
TEST(VisBufferDerivativesTest, AnalyticBarycentricsAndJacobianMatchFiniteDifferences)
{
    // Clip-space triangle with strong perspective foreshortening (`w` from 1.2 to 9.5).
    const gp::Float32 clip0[4] = { -0.9f * 1.2f, -0.8f * 1.2f, 0.08f, 1.2f };
    const gp::Float32 clip1[4] = { 0.85f * 3.4f, -0.5f * 3.4f, 0.03f, 3.4f };
    const gp::Float32 clip2[4] = { 0.1f * 9.5f, 0.9f * 9.5f, 0.01f, 9.5f };

    const gp::Float32 uv0[2] = { 0.0f, 0.0f };
    const gp::Float32 uv1[2] = { 4.0f, 0.5f };
    const gp::Float32 uv2[2] = { 1.5f, 6.0f };

    constexpr gp::Float32 kWidth = 1280.0f;
    constexpr gp::Float32 kHeight = 720.0f;
    constexpr gp::Float32 kInvW = 1.0f / kWidth;
    constexpr gp::Float32 kInvH = 1.0f / kHeight;
    constexpr gp::Float32 kEpsPx = 1e-2f;

    const gp::Float32 samplePoints[4][2] = {
        {   0.0f,  0.0f },
        { -0.25f, -0.3f },
        {   0.2f, 0.15f },
        {  0.05f, 0.45f }
    };

    for (gp::UInt32 s = 0u; s < 4u; ++s)
    {
        const gp::Float32 ndcX = samplePoints[s][0];
        const gp::Float32 ndcY = samplePoints[s][1];
        const VisBufferBarycentrics bary = computeVisBufferBarycentrics(clip0, clip1, clip2, ndcX, ndcY, kInvW, kInvH);

        // Partition of unity: weights sum to 1, derivatives sum to 0.
        EXPECT_NEAR(bary.lambda[0] + bary.lambda[1] + bary.lambda[2], 1.0f, 1e-5f);
        EXPECT_NEAR(bary.ddx[0] + bary.ddx[1] + bary.ddx[2], 0.0f, 1e-5f);
        EXPECT_NEAR(bary.ddy[0] + bary.ddy[1] + bary.ddy[2], 0.0f, 1e-5f);

        // Central finite differences in pixel space (+X steps +2/W in NDC, +Y steps -2/H in NDC).
        const VisBufferBarycentrics baryXp =
            computeVisBufferBarycentrics(clip0, clip1, clip2, ndcX + kEpsPx * 2.0f * kInvW, ndcY, kInvW, kInvH);
        const VisBufferBarycentrics baryXm =
            computeVisBufferBarycentrics(clip0, clip1, clip2, ndcX - kEpsPx * 2.0f * kInvW, ndcY, kInvW, kInvH);
        const VisBufferBarycentrics baryYp =
            computeVisBufferBarycentrics(clip0, clip1, clip2, ndcX, ndcY - kEpsPx * 2.0f * kInvH, kInvW, kInvH);
        const VisBufferBarycentrics baryYm =
            computeVisBufferBarycentrics(clip0, clip1, clip2, ndcX, ndcY + kEpsPx * 2.0f * kInvH, kInvW, kInvH);

        for (gp::UInt32 i = 0u; i < 3u; ++i)
        {
            const gp::Float32 fdX = (baryXp.lambda[i] - baryXm.lambda[i]) / (2.0f * kEpsPx);
            const gp::Float32 fdY = (baryYp.lambda[i] - baryYm.lambda[i]) / (2.0f * kEpsPx);
            EXPECT_NEAR(bary.ddx[i], fdX, 1e-3f);
            EXPECT_NEAR(bary.ddy[i], fdY, 1e-3f);
        }

        // Interpolated UV derivatives match finite-differenced UV.
        const gp::Float32 uDdx = bary.ddx[0] * uv0[0] + bary.ddx[1] * uv1[0] + bary.ddx[2] * uv2[0];
        const gp::Float32 vDdy = bary.ddy[0] * uv0[1] + bary.ddy[1] * uv1[1] + bary.ddy[2] * uv2[1];
        const gp::Float32 uXp = baryXp.lambda[0] * uv0[0] + baryXp.lambda[1] * uv1[0] + baryXp.lambda[2] * uv2[0];
        const gp::Float32 uXm = baryXm.lambda[0] * uv0[0] + baryXm.lambda[1] * uv1[0] + baryXm.lambda[2] * uv2[0];
        const gp::Float32 vYp = baryYp.lambda[0] * uv0[1] + baryYp.lambda[1] * uv1[1] + baryYp.lambda[2] * uv2[1];
        const gp::Float32 vYm = baryYm.lambda[0] * uv0[1] + baryYm.lambda[1] * uv1[1] + baryYm.lambda[2] * uv2[1];
        EXPECT_NEAR(uDdx, (uXp - uXm) / (2.0f * kEpsPx), 1e-3f);
        EXPECT_NEAR(vDdy, (vYp - vYm) / (2.0f * kEpsPx), 1e-3f);
    }

    // Degenerate collinear triangle produces finite weights and zero derivatives (no NaN/Inf).
    const gp::Float32 deg0[4] = { 0.0f, 0.0f, 0.5f, 1.0f };
    const gp::Float32 deg1[4] = { 0.5f, 0.5f, 0.5f, 1.0f };
    const gp::Float32 deg2[4] = { 1.0f, 1.0f, 0.5f, 1.0f };
    const VisBufferBarycentrics degBary = computeVisBufferBarycentrics(deg0, deg1, deg2, 0.25f, 0.25f, kInvW, kInvH);
    for (gp::UInt32 i = 0u; i < 3u; ++i)
    {
        EXPECT_FALSE(gp::math::isNaN(degBary.lambda[i]));
        EXPECT_FLOAT_EQ(degBary.ddx[i], 0.0f);
        EXPECT_FLOAT_EQ(degBary.ddy[i], 0.0f);
    }
}

/// @brief Live Vulkan GPU parity test: compares hardware `Sample()` mip selection against `VisBufferResolve.hlsli`
///        (64-bit BDA vertex fetch + analytic screen-space Jacobian `SampleGrad()`) across a steeply perspective-
///        foreshortened tilted plane sweeping multiple mip levels.
TEST(VisBufferDerivativesTest, BdaResolveMipSelectionMatchesHardwareSampleOnVulkan)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(rhi::kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }
    if (!rhi::getRHIGlobals().supportsBufferDeviceAddress)
    {
        GTEST_SKIP() << "Buffer Device Address unavailable on this GPU.";
    }

    rhi::DynamicRHI* const rhi = rhi::getDynamicRHI();
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();

    // Create shaders: hardware reference (VS+PS), VisBuffer raster (VS+PS), and BDA compute resolve (CS).
    const rhi::shader::ShaderHash hash{};
    const rhi::shader::VertexShaderRef hwRefVS = rhi->createVertexShader(
        compileTestShader(
            "/Engine/RendererTests/visbuffer/HwMipRef.hlsl", "mainVS", rhi::shader::ShaderFrequency::Vertex
        ),
        hash
    );
    const rhi::shader::PixelShaderRef hwRefPS = rhi->createPixelShader(
        compileTestShader(
            "/Engine/RendererTests/visbuffer/HwMipRef.hlsl", "mainPS", rhi::shader::ShaderFrequency::Pixel
        ),
        hash
    );
    const rhi::shader::VertexShaderRef visVS = rhi->createVertexShader(
        compileTestShader("visbuffer/VisBufferRaster.hlsl", "mainVS", rhi::shader::ShaderFrequency::Vertex), hash
    );
    const rhi::shader::PixelShaderRef visPS = rhi->createPixelShader(
        compileTestShader("visbuffer/VisBufferRaster.hlsl", "mainPS", rhi::shader::ShaderFrequency::Pixel), hash
    );
    const rhi::shader::ComputeShaderRef resolveCS = rhi->createComputeShader(
        compileTestShader(
            "/Engine/RendererTests/visbuffer/VisBdaResolve.hlsl",
            "mainCS",
            rhi::shader::ShaderFrequency::Compute,
            shaderc::ShaderModel::SM_6_6
        ),
        hash
    );
    ASSERT_TRUE(hwRefVS.isValid() && hwRefPS.isValid() && visVS.isValid() && visPS.isValid() && resolveCS.isValid());

    const rhi::pipeline::BlendStateRef blendState = rhi->createBlendState(rhi::pipeline::BlendStateDesc{});
    const rhi::pipeline::RasterizerStateRef rasterState = rhi->createRasterizerState(
        rhi::pipeline::RasterizerStateDesc(
            rhi::pipeline::RasterizerFillMode::Solid, rhi::pipeline::RasterizerCullMode::None, false
        )
    );
    const rhi::pipeline::DepthStencilStateRef depthState = rhi->createDepthStencilState(
        rhi::pipeline::DepthStencilStateDesc(true, rhi::pipeline::CompareFunction::DepthNearOrEqual)
    );
    const rhi::pipeline::SamplerStateRef trilinearSampler = rhi->createSamplerState(
        rhi::pipeline::SamplerStateDesc(
            rhi::pipeline::SamplerFilter::Trilinear,
            rhi::pipeline::SamplerAddressMode::Wrap,
            rhi::pipeline::SamplerAddressMode::Wrap,
            rhi::pipeline::SamplerAddressMode::Wrap
        )
    );
    ASSERT_TRUE(blendState.isValid() && rasterState.isValid() && depthState.isValid() && trilinearSampler.isValid());

    rhi::pipeline::GraphicsPipelineStateInitializer psoInit{};
    psoInit.blendState = blendState.get();
    psoInit.rasterizerState = rasterState.get();
    psoInit.depthStencilState = depthState.get();
    psoInit.primitiveType = rhi::pipeline::PrimitiveType::TriangleList;
    psoInit.renderTargetsEnabled = 1u;
    psoInit.depthStencilTargetFormat = rhi::PixelFormat::D32_Float;
    psoInit.depthStencilTargetFlag = rhi::resource::TextureCreateFlags::DepthStencilTargetable;
    psoInit.depthTargetLoadAction = rhi::command::RenderTargetLoadAction::Clear;
    psoInit.depthTargetStoreAction = rhi::command::RenderTargetStoreAction::Store;
    psoInit.depthStencilAccess = rhi::resource::ExclusiveDepthStencil::kDepthWriteStencilNop;

    psoInit.renderTargetFormats[0] = rhi::PixelFormat::R32_Float;
    psoInit.boundShaderState.setVertexShader(hwRefVS.get());
    psoInit.boundShaderState.setPixelShader(hwRefPS.get());
    const rhi::pipeline::GraphicsPipelineStateRef hwRefPipeline = rhi->createGraphicsPipelineState(psoInit);

    psoInit.renderTargetFormats[0] = kVisBufferFormat;
    psoInit.boundShaderState.setVertexShader(visVS.get());
    psoInit.boundShaderState.setPixelShader(visPS.get());
    const rhi::pipeline::GraphicsPipelineStateRef visPipeline = rhi->createGraphicsPipelineState(psoInit);

    const rhi::pipeline::ComputePipelineStateRef resolvePipeline = rhi->createComputePipelineState(resolveCS.get());
    ASSERT_TRUE(hwRefPipeline.isValid() && visPipeline.isValid() && resolvePipeline.isValid());

    // Create a 7-mip 64x64 `R16G16B16A16_Float` mip-encoded texture where mip `m` stores exact float(m) in channel R.
    constexpr gp::UInt32 kTexSize = 64u;
    constexpr gp::UInt8 kMipCount = 7u;
    constexpr gp::UInt16 kHalfMipValues[kMipCount] = {
        0x0000u,   // 0.0
        0x3C00u,   // 1.0
        0x4000u,   // 2.0
        0x4200u,   // 3.0
        0x4400u,   // 4.0
        0x4500u,   // 5.0
        0x4600u,   // 6.0
    };
    const rhi::resource::TextureRef mipColorTex = cmdList.createTexture(
        rhi::resource::TextureCreateDesc::create2D(
            "MipColorTex",
            static_cast<gp::Int32>(kTexSize),
            static_cast<gp::Int32>(kTexSize),
            rhi::PixelFormat::R16G16B16A16_Float
        )
            .setNumMips(kMipCount)
            .setFlags(rhi::resource::TextureCreateFlags::ShaderResource)
            .setInitialState(rhi::sync::ResourceAccess::CopyDest)
    );
    ASSERT_TRUE(mipColorTex.isValid());
    for (gp::UInt8 mip = 0u; mip < kMipCount; ++mip)
    {
        const gp::UInt32 mipExtent = (kTexSize >> mip) > 0u ? (kTexSize >> mip) : 1u;
        rhi::resource::TextureLockArgs lockArgs{};
        lockArgs.texture = mipColorTex.get();
        lockArgs.mipIndex = mip;
        lockArgs.lockMode = rhi::resource::ResourceLockMode::WriteOnly;
        const rhi::resource::TextureLockResult locked = rhi->lockTexture(cmdList, lockArgs);
        ASSERT_NE(locked.data, nullptr);
        gp::Vector<gp::UInt16> row(static_cast<gp::USize>(mipExtent) * 4u, kHalfMipValues[mip]);
        const gp::UInt32 rowBytes = mipExtent * 8u;
        for (gp::UInt32 y = 0u; y < mipExtent; ++y)
        {
            gp::memory::copyMemory(
                static_cast<gp::UInt8*>(locked.data) + static_cast<gp::USize>(y) * locked.stride, row.data(), rowBytes
            );
        }
        rhi->unlockTexture(cmdList, lockArgs);
    }
    const rhi::sync::TransitionInfo mipTexToSrv(
        mipColorTex.get(),
        rhi::sync::ResourceAccess::CopyDest,
        rhi::sync::ResourceAccess::SRVGraphicsPixel | rhi::sync::ResourceAccess::SRVCompute
    );
    cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&mipTexToSrv, 1u));

    // Steeply foreshortened tilted plane: near edge at z = -1.2 (y = -0.9), far edge at z = -14.0 (y = +3.5).
    const gp::Float32 positions[4u * 3u] = {
        -1.2f, -0.9f, -1.2f, 1.2f, -0.9f, -1.2f, 12.0f, 3.5f, -14.0f, -12.0f, 3.5f, -14.0f,
    };
    const gp::UInt32 tangentFrames[4u * 2u] = { 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u };
    const gp::UInt32 uv0[4u] = { 0x00000000u, 0x0000FFFFu, 0xFFFFFFFFu, 0xFFFF0000u };
    const gp::UInt32 meshletVertices[4u] = { 0u, 1u, 2u, 3u };
    const gp::UInt8 meshletTriangles[8u] = { 0u, 1u, 2u, 0u, 2u, 3u, 0u, 0u };

    rendercore::Meshlet meshlets[1]{};
    meshlets[0].vertexOffset = 0u;
    meshlets[0].triangleOffset = 0u;
    meshlets[0].vertexCount = 4u;
    meshlets[0].triangleCount = 2u;
    meshlets[0].flags = rendercore::MeshletFlags::LeafCluster;
    meshlets[0].materialSlot = 0u;

    rendercore::PackedTransform3x4 transforms[1]{};
    transforms[0].rows[0][0] = 1.0f;
    transforms[0].rows[1][1] = 1.0f;
    transforms[0].rows[2][2] = 1.0f;

    GpuSceneInstanceData instances[1]{};
    instances[0].indexCount = 6u;
    instances[0].materialIndex = 0u;
    instances[0].uv0ScaleBias[0] = 6.0f;
    instances[0].uv0ScaleBias[1] = 6.0f;
    instances[0].meshletRange[0] = 0u;
    instances[0].meshletRange[1] = 1u;

    GpuMaterial materials[1]{};
    materials[0].materialParams[2] = 0.0f;   // Opaque

    const rendercore::VisibleCluster visibleClusters[1] = {
        rendercore::VisibleCluster{ 0u, 0u, 0u, static_cast<gp::UInt32>(rendercore::MeshletFlags::LeafCluster) }
    };
    const rhi::command::DrawIndirectParameters clusterArgs[1] = {
        rhi::command::DrawIndirectParameters{ 6u, 1u, 0u, 0u }
    };
    const gp::UInt32 clusterCounts[kClusterCullCountSlotCount] = { 1u, 1u, 1u, 0u, 1u, 1u };

    const rhi::resource::BufferUsageFlags kRawBdaUsage =
        rhi::resource::BufferUsageFlags::Static | rhi::resource::BufferUsageFlags::ByteAddressBuffer |
        rhi::resource::BufferUsageFlags::ShaderResource | rhi::resource::BufferUsageFlags::ShaderDeviceAddress;
    const rhi::resource::BufferUsageFlags kStructBdaUsage =
        rhi::resource::BufferUsageFlags::Static | rhi::resource::BufferUsageFlags::StructuredBuffer |
        rhi::resource::BufferUsageFlags::ShaderResource | rhi::resource::BufferUsageFlags::ShaderDeviceAddress;
    const rhi::resource::BufferUsageFlags kIndirectUsage =
        rhi::resource::BufferUsageFlags::Static | rhi::resource::BufferUsageFlags::StructuredBuffer |
        rhi::resource::BufferUsageFlags::ShaderResource | rhi::resource::BufferUsageFlags::DrawIndirect;
    const rhi::sync::ResourceAccess kAllSrv =
        rhi::sync::ResourceAccess::SRVGraphicsNonPixel | rhi::sync::ResourceAccess::SRVCompute;

    const rhi::resource::BufferRef posBuf =
        createDerivTestBuffer("DerivPos", sizeof(positions), 4u, positions, kRawBdaUsage, kAllSrv);
    const rhi::resource::BufferRef tanBuf =
        createDerivTestBuffer("DerivTan", sizeof(tangentFrames), 4u, tangentFrames, kRawBdaUsage, kAllSrv);
    const rhi::resource::BufferRef uvBuf =
        createDerivTestBuffer("DerivUV", sizeof(uv0), 4u, uv0, kRawBdaUsage, kAllSrv);
    const rhi::resource::BufferRef xformBuf = createDerivTestBuffer(
        "DerivXform", sizeof(transforms), sizeof(rendercore::PackedTransform3x4), transforms, kStructBdaUsage, kAllSrv
    );
    const rhi::resource::BufferRef instBuf = createDerivTestBuffer(
        "DerivInst", sizeof(instances), sizeof(GpuSceneInstanceData), instances, kStructBdaUsage, kAllSrv
    );
    const rhi::resource::BufferRef meshletBuf = createDerivTestBuffer(
        "DerivMeshlet", sizeof(meshlets), sizeof(rendercore::Meshlet), meshlets, kStructBdaUsage, kAllSrv
    );
    const rhi::resource::BufferRef mVertBuf =
        createDerivTestBuffer("DerivMVert", sizeof(meshletVertices), 4u, meshletVertices, kRawBdaUsage, kAllSrv);
    const rhi::resource::BufferRef mTriBuf =
        createDerivTestBuffer("DerivMTri", sizeof(meshletTriangles), 4u, meshletTriangles, kRawBdaUsage, kAllSrv);
    const rhi::resource::BufferRef visClusterBuf = createDerivTestBuffer(
        "DerivVisCluster",
        sizeof(visibleClusters),
        sizeof(rendercore::VisibleCluster),
        visibleClusters,
        kStructBdaUsage,
        kAllSrv
    );
    const rhi::resource::BufferRef matBuf = createDerivTestBuffer(
        "DerivMat",
        sizeof(materials),
        sizeof(GpuMaterial),
        materials,
        kStructBdaUsage,
        rhi::sync::ResourceAccess::SRVGraphicsPixel
    );
    const rhi::resource::BufferRef argsBuf = createDerivTestBuffer(
        "DerivArgs",
        sizeof(clusterArgs),
        sizeof(rhi::command::DrawIndirectParameters),
        clusterArgs,
        kIndirectUsage,
        rhi::sync::ResourceAccess::IndirectArgs
    );
    const rhi::resource::BufferRef countsBuf = createDerivTestBuffer(
        "DerivCounts",
        sizeof(clusterCounts),
        sizeof(gp::UInt32),
        clusterCounts,
        kIndirectUsage,
        rhi::sync::ResourceAccess::IndirectArgs
    );

    ASSERT_NE(posBuf->getDeviceAddress(), 0ull);
    ASSERT_NE(meshletBuf->getDeviceAddress(), 0ull);

    const rhi::view::ViewDesc rawDesc =
        rhi::view::ViewDesc::createBufferSRV().setType(rhi::view::BufferViewType::Raw).asViewDesc();
    const auto makeStructSrv = [rhi, &cmdList](
                                   rhi::resource::Buffer* const buf, const gp::UInt32 stride, const gp::UInt32 count
                               ) -> rhi::view::ShaderResourceViewRef
    {
        return rhi->createShaderResourceView(
            cmdList,
            buf,
            rhi::view::ViewDesc::createBufferSRV()
                .setType(rhi::view::BufferViewType::Structured)
                .setStride(stride)
                .setNumElements(count)
                .asViewDesc()
        );
    };

    const rhi::view::ShaderResourceViewRef posSrv = rhi->createShaderResourceView(cmdList, posBuf.get(), rawDesc);
    const rhi::view::ShaderResourceViewRef uvSrv = rhi->createShaderResourceView(cmdList, uvBuf.get(), rawDesc);
    const rhi::view::ShaderResourceViewRef xformSrv =
        makeStructSrv(xformBuf.get(), sizeof(rendercore::PackedTransform3x4), 1u);
    const rhi::view::ShaderResourceViewRef instSrv = makeStructSrv(instBuf.get(), sizeof(GpuSceneInstanceData), 1u);
    const rhi::view::ShaderResourceViewRef meshletSrv =
        makeStructSrv(meshletBuf.get(), sizeof(rendercore::Meshlet), 1u);
    const rhi::view::ShaderResourceViewRef mVertSrv = rhi->createShaderResourceView(cmdList, mVertBuf.get(), rawDesc);
    const rhi::view::ShaderResourceViewRef mTriSrv = rhi->createShaderResourceView(cmdList, mTriBuf.get(), rawDesc);
    const rhi::view::ShaderResourceViewRef visClusterSrv =
        makeStructSrv(visClusterBuf.get(), sizeof(rendercore::VisibleCluster), 1u);
    const rhi::view::ShaderResourceViewRef matSrv = makeStructSrv(matBuf.get(), sizeof(GpuMaterial), 1u);

    constexpr gp::UInt32 kExtent = 256u;
    const rhi::resource::ClearValueBinding kClearNegOne(gp::math::LinearColor(-1.0f, -1.0f, -1.0f, -1.0f));
    const rhi::resource::TextureRef hwMipTarget = cmdList.createTexture(
        rhi::resource::TextureCreateDesc::create2D(
            "HwMipTarget", static_cast<gp::Int32>(kExtent), static_cast<gp::Int32>(kExtent), rhi::PixelFormat::R32_Float
        )
            .setFlags(
                rhi::resource::TextureCreateFlags::RenderTargetable | rhi::resource::TextureCreateFlags::ShaderResource
            )
            .setClearValue(kClearNegOne)
            .setInitialState(rhi::sync::ResourceAccess::RTV)
    );
    const rhi::resource::TextureRef visBufferTex = cmdList.createTexture(
        rhi::resource::TextureCreateDesc::create2D(
            "DerivVisBuffer", static_cast<gp::Int32>(kExtent), static_cast<gp::Int32>(kExtent), kVisBufferFormat
        )
            .setFlags(
                rhi::resource::TextureCreateFlags::RenderTargetable | rhi::resource::TextureCreateFlags::ShaderResource
            )
            .setClearValue(rhi::resource::ClearValueBinding::kTransparent)
            .setInitialState(rhi::sync::ResourceAccess::RTV)
    );
    const rhi::resource::TextureRef visMipTarget = cmdList.createTexture(
        rhi::resource::TextureCreateDesc::create2D(
            "VisMipTarget",
            static_cast<gp::Int32>(kExtent),
            static_cast<gp::Int32>(kExtent),
            rhi::PixelFormat::R32_Float
        )
            .setFlags(rhi::resource::TextureCreateFlags::UAV | rhi::resource::TextureCreateFlags::ShaderResource)
            .setInitialState(rhi::sync::ResourceAccess::UAVCompute)
    );
    const rhi::resource::TextureRef depthTex = cmdList.createTexture(
        rhi::resource::TextureCreateDesc::create2D(
            "DerivDepth", static_cast<gp::Int32>(kExtent), static_cast<gp::Int32>(kExtent), rhi::PixelFormat::D32_Float
        )
            .setFlags(rhi::resource::TextureCreateFlags::DepthStencilTargetable)
            .setClearValue(rhi::resource::ClearValueBinding::kDepthFar)
            .setInitialState(rhi::sync::ResourceAccess::DSVRead | rhi::sync::ResourceAccess::DSVWrite)
    );
    ASSERT_TRUE(hwMipTarget.isValid() && visBufferTex.isValid() && visMipTarget.isValid() && depthTex.isValid());

    const rhi::view::UnorderedAccessViewRef visMipUav = rhi->createUnorderedAccessView(
        cmdList,
        visMipTarget.get(),
        rhi::view::ViewDesc::createTextureUAV().setDimension(rhi::resource::TextureDimension::Texture2D).asViewDesc()
    );
    ASSERT_TRUE(visMipUav.isValid());

    gp::Float32 viewProj[16]{};
    makeDerivViewProj(viewProj);

    // Pass 1: Hardware Reference (`Sample()`).
    {
        rhi::command::RenderPassInfo rpInfo(
            hwMipTarget.get(),
            rhi::command::RenderTargetActions::ClearStore,
            depthTex.get(),
            rhi::command::DepthStencilTargetActions::ClearDepthStencilStoreDepthStencil,
            rhi::resource::ExclusiveDepthStencil::kDepthWriteStencilNop
        );
        cmdList.beginRenderPass(rpInfo, "HwMipRef");
        cmdList.setViewport(
            0.0f, 0.0f, 0.0f, static_cast<gp::Float32>(kExtent), static_cast<gp::Float32>(kExtent), 1.0f
        );
        cmdList.setGraphicsPipelineState(hwRefPipeline.get(), 0u, true);

        rhi::shader::BatchedShaderParameters& vp = cmdList.getScratchShaderParameters();
        vp.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(viewProj)), viewProj);
        vp.setShaderResourceViewParameter(1u, posSrv.get());
        vp.setShaderResourceViewParameter(2u, uvSrv.get());
        vp.setShaderResourceViewParameter(3u, xformSrv.get());
        vp.setShaderResourceViewParameter(4u, instSrv.get());
        vp.setShaderResourceViewParameter(5u, meshletSrv.get());
        vp.setShaderResourceViewParameter(6u, mVertSrv.get());
        vp.setShaderResourceViewParameter(7u, mTriSrv.get());
        vp.setShaderResourceViewParameter(8u, visClusterSrv.get());
        cmdList.setBatchedShaderParameters(hwRefVS.get(), vp);

        rhi::shader::BatchedShaderParameters& pp = cmdList.getScratchShaderParameters();
        pp.setShaderTexture(0u, mipColorTex.get());
        pp.setShaderSampler(1u, trilinearSampler.get());
        cmdList.setBatchedShaderParameters(hwRefPS.get(), pp);

        cmdList.multiDrawPrimitiveIndirect(argsBuf.get(), 0u, countsBuf.get(), 0u, 1u);
        cmdList.endRenderPass();
    }

    // Pass 2: Visibility Buffer Raster (`R32_UInt`).
    {
        rhi::command::RenderPassInfo rpInfo(
            visBufferTex.get(),
            rhi::command::RenderTargetActions::ClearStore,
            depthTex.get(),
            rhi::command::DepthStencilTargetActions::ClearDepthStencilStoreDepthStencil,
            rhi::resource::ExclusiveDepthStencil::kDepthWriteStencilNop
        );
        cmdList.beginRenderPass(rpInfo, "VisBufferRaster");
        cmdList.setViewport(
            0.0f, 0.0f, 0.0f, static_cast<gp::Float32>(kExtent), static_cast<gp::Float32>(kExtent), 1.0f
        );
        cmdList.setGraphicsPipelineState(visPipeline.get(), 0u, true);

        rhi::shader::BatchedShaderParameters& vp = cmdList.getScratchShaderParameters();
        vp.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(viewProj)), viewProj);
        vp.setShaderResourceViewParameter(1u, posSrv.get());
        vp.setShaderResourceViewParameter(2u, uvSrv.get());
        vp.setShaderResourceViewParameter(3u, xformSrv.get());
        vp.setShaderResourceViewParameter(4u, instSrv.get());
        vp.setShaderResourceViewParameter(5u, meshletSrv.get());
        vp.setShaderResourceViewParameter(6u, mVertSrv.get());
        vp.setShaderResourceViewParameter(7u, mTriSrv.get());
        vp.setShaderResourceViewParameter(8u, visClusterSrv.get());
        cmdList.setBatchedShaderParameters(visVS.get(), vp);

        rhi::shader::BatchedShaderParameters& pp = cmdList.getScratchShaderParameters();
        pp.setShaderResourceViewParameter(0u, matSrv.get());
        pp.setShaderSampler(1u, trilinearSampler.get());
        cmdList.setBatchedShaderParameters(visPS.get(), pp);

        cmdList.multiDrawPrimitiveIndirect(argsBuf.get(), 0u, countsBuf.get(), 0u, 1u);
        cmdList.endRenderPass();
    }

    // Transition VisibilityBuffer RTV -> SRVCompute for the BDA resolve compute pass.
    const rhi::sync::TransitionInfo visToSrv(
        visBufferTex.get(), rhi::sync::ResourceAccess::RTV, rhi::sync::ResourceAccess::SRVCompute
    );
    cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&visToSrv, 1u));

    // Pass 3: BDA Compute Resolve (`VisBufferResolve.hlsli` + `SampleGrad()`).
    {
        VisBdaResolveGlobals globals{};
        gp::memory::copyMemory(globals.viewProj, viewProj, sizeof(globals.viewProj));
        globals.geometryPool.arenas[static_cast<gp::UInt32>(GeometryArena::Position)] = posBuf->getDeviceAddress();
        globals.geometryPool.arenas[static_cast<gp::UInt32>(GeometryArena::TangentFrame)] = tanBuf->getDeviceAddress();
        globals.geometryPool.arenas[static_cast<gp::UInt32>(GeometryArena::UV0)] = uvBuf->getDeviceAddress();
        globals.geometryPool.arenas[static_cast<gp::UInt32>(GeometryArena::Meshlet)] = meshletBuf->getDeviceAddress();
        globals.geometryPool.arenas[static_cast<gp::UInt32>(GeometryArena::MeshletVertex)] =
            mVertBuf->getDeviceAddress();
        globals.geometryPool.arenas[static_cast<gp::UInt32>(GeometryArena::MeshletTriangle)] =
            mTriBuf->getDeviceAddress();
        globals.viewportSize[0] = static_cast<gp::Float32>(kExtent);
        globals.viewportSize[1] = static_cast<gp::Float32>(kExtent);

        cmdList.setComputePipelineState(resolvePipeline.get());
        rhi::shader::BatchedShaderParameters& cp = cmdList.getScratchShaderParameters();
        cp.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(globals)), &globals);
        cp.setShaderTexture(1u, visBufferTex.get());
        cp.setShaderResourceViewParameter(2u, visClusterSrv.get());
        cp.setShaderResourceViewParameter(3u, xformSrv.get());
        cp.setShaderResourceViewParameter(4u, instSrv.get());
        cp.setShaderTexture(5u, mipColorTex.get());
        cp.setShaderSampler(6u, trilinearSampler.get());
        cp.setUAVParameter(7u, visMipUav.get());
        cmdList.setBatchedShaderParameters(resolveCS.get(), cp);
        cmdList.dispatchComputeShader(kExtent / 8u, kExtent / 8u, 1u);
    }

    const rhi::sync::TransitionInfo toCopySrc[2] = {
        rhi::sync::TransitionInfo(
            hwMipTarget.get(), rhi::sync::ResourceAccess::RTV, rhi::sync::ResourceAccess::CopySrc
        ),
        rhi::sync::TransitionInfo(
            visMipTarget.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc
        ),
    };
    cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(toCopySrc, 2u));
    cmdList.blockUntilGPUIdle(true);

    const gp::Vector<gp::Float32> hwMips = readbackR32Float(hwMipTarget.get(), kExtent);
    const gp::Vector<gp::Float32> visMips = readbackR32Float(visMipTarget.get(), kExtent);

    gp::UInt32 interiorCount = 0u;
    gp::Float32 minMip = 100.0f;
    gp::Float32 maxMip = -100.0f;
    gp::Float32 maxAbsError = 0.0f;
    gp::Float64 sumAbsError = 0.0;

    for (gp::UInt32 y = 1u; y + 1u < kExtent; ++y)
    {
        for (gp::UInt32 x = 1u; x + 1u < kExtent; ++x)
        {
            const gp::USize idx = static_cast<gp::USize>(y) * kExtent + x;
            // Compare interior covered pixels where the entire 2x2 hardware quad is valid.
            const bool isInterior = hwMips[idx] >= 0.0f && visMips[idx] >= 0.0f && hwMips[idx - 1u] >= 0.0f &&
                                    hwMips[idx + 1u] >= 0.0f && hwMips[idx - kExtent] >= 0.0f &&
                                    hwMips[idx + kExtent] >= 0.0f;
            if (!isInterior)
            {
                continue;
            }
            ++interiorCount;
            if (hwMips[idx] < minMip)
            {
                minMip = hwMips[idx];
            }
            if (hwMips[idx] > maxMip)
            {
                maxMip = hwMips[idx];
            }
            const gp::Float32 err = gp::math::abs(visMips[idx] - hwMips[idx]);
            if (err > maxAbsError)
            {
                maxAbsError = err;
            }
            sumAbsError += static_cast<gp::Float64>(err);
        }
    }

    ASSERT_GT(interiorCount, 400u);
    EXPECT_GT(maxMip - minMip, 1.5f) << "Expected perspective foreshortening to sweep multiple mip levels (min="
                                     << minMip << ", max=" << maxMip << ").";
    const gp::Float64 meanAbsError = sumAbsError / static_cast<gp::Float64>(interiorCount);
    EXPECT_LT(maxAbsError, 0.25f) << "maxAbsError=" << maxAbsError << ", meanAbsError=" << meanAbsError;
    EXPECT_LT(meanAbsError, 0.05) << "maxAbsError=" << maxAbsError << ", meanAbsError=" << meanAbsError;
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

}   // namespace gp::renderer::tests
