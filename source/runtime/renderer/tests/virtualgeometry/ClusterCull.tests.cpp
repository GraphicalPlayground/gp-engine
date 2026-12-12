// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "../support/RendererTestRHI.hpp"
#include "../support/TestShaderCompiler.hpp"
#include "builder/RDGBuilder.hpp"
#include "commands/CommandListImmediate.hpp"
#include "commands/CommandTypes.hpp"
#include "containers/arrays/Vector.hpp"
#include "core/ResourceEnums.hpp"
#include "culling/HzbPyramid.hpp"
#include "deferred/DeferredRenderer.hpp"
#include "device/DynamicRHI.hpp"
#include "execution/RDGHost.hpp"
#include "geometry/Meshlet.hpp"
#include "maths/base/Arithmetic.hpp"
#include "memory/Memory.hpp"
#include "pipeline/ComputePipelineState.hpp"
#include "pipeline/SamplerState.hpp"   // IWYU pragma: keep
#include "resources/Buffer.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "resources/Texture.hpp"   // IWYU pragma: keep
#include "resources/TextureCreateDesc.hpp"
#include "scene/GpuScene.hpp"
#include "shaders/ComputeShader.hpp"
#include "shaders/ShaderParameters.hpp"
#include "sync/Transition.hpp"            // IWYU pragma: keep
#include "views/ShaderResourceView.hpp"   // IWYU pragma: keep
#include "views/UnorderedAccessView.hpp"
#include "views/ViewDesc.hpp"
#include "virtualgeometry/ClusterCulling.hpp"
#include <cmath>   // IWYU pragma: keep
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

constexpr gp::StringView kClusterFeatureName = "renderer/deferred";
constexpr gp::UInt32 kDisoccludedInstanceSlot = 1u + DeferredRenderer::kShadowCascadeCount;
constexpr gp::UInt32 kInstanceCountSlotTotal = kDisoccludedInstanceSlot + 1u;

/// @brief `$Globals` mirror of `InstanceCull.hlsl` (448 bytes).
struct TestInstanceCullGlobals
{
    gp::Float32 hzbViewProj[16]{};
    gp::Float32 cascadeViewProj[DeferredRenderer::kShadowCascadeCount][16]{};
    gp::Float32 frustumPlanes[6][4]{};
    gp::Float32 cullParams[4]{};
    gp::Float32 hzbSize[4]{};
};

static_assert(sizeof(TestInstanceCullGlobals) == 448u, "TestInstanceCullGlobals must match InstanceCull.hlsl.");

[[nodiscard]] gp::modules::IModule* createClusterDeferredRenderer(
    gp::memory::Malloc* const hostMalloc, gp::memory::Malloc** const outBoundShadowMalloc
) noexcept
{
    if (outBoundShadowMalloc != nullptr)
    {
        *outBoundShadowMalloc = hostMalloc;
    }
    return new DeferredRenderer();
}

void destroyClusterDeferredRenderer(gp::modules::IModule* const module) noexcept
{
    delete module;
}

/// @brief Builds a right-handed Reverse-Z (`1.0` near, `0.0` far) perspective view-projection for a camera at
///        `(camX, 0, 0)` looking along `-Z` with 90-degree FOV and 1:1 aspect.
void makeReverseZViewProj(const gp::Float32 camX, gp::Float32 (&outVP)[16]) noexcept
{
    constexpr gp::Float32 kNear = 0.1f;
    constexpr gp::Float32 kFar = 100.0f;
    gp::memory::setMemory(outVP, 0, sizeof(outVP));
    outVP[0] = 1.0f;
    outVP[5] = 1.0f;
    outVP[10] = kNear / (kFar - kNear);
    outVP[11] = -1.0f;
    outVP[12] = -camX;
    outVP[14] = (kNear * kFar) / (kFar - kNear);
}

/// @brief Extracts six normalized inward-pointing Reverse-Z frustum planes from a column-major view-projection matrix.
void extractReverseZFrustumPlanes(const gp::Float32 (&vp)[16], gp::Float32 (&outPlanes)[6][4]) noexcept
{
    const gp::Float32 r0[4] = { vp[0], vp[4], vp[8], vp[12] };
    const gp::Float32 r1[4] = { vp[1], vp[5], vp[9], vp[13] };
    const gp::Float32 r2[4] = { vp[2], vp[6], vp[10], vp[14] };
    const gp::Float32 r3[4] = { vp[3], vp[7], vp[11], vp[15] };

    for (gp::UInt32 i = 0u; i < 4u; ++i)
    {
        outPlanes[0][i] = r3[i] + r0[i];
        outPlanes[1][i] = r3[i] - r0[i];
        outPlanes[2][i] = r3[i] + r1[i];
        outPlanes[3][i] = r3[i] - r1[i];
        outPlanes[4][i] = r3[i] - r2[i];
        outPlanes[5][i] = r2[i];
    }

    for (gp::UInt32 p = 0u; p < 6u; ++p)
    {
        const gp::Float32 len = gp::math::sqrt(
            outPlanes[p][0] * outPlanes[p][0] + outPlanes[p][1] * outPlanes[p][1] + outPlanes[p][2] * outPlanes[p][2]
        );
        if (len > 1e-6f)
        {
            const gp::Float32 invLen = 1.0f / len;
            outPlanes[p][0] *= invLen;
            outPlanes[p][1] *= invLen;
            outPlanes[p][2] *= invLen;
            outPlanes[p][3] *= invLen;
        }
    }
}

/// @brief Returns an identity `PackedTransform3x4` translated by `(tx, ty, tz)`.
[[nodiscard]] rendercore::PackedTransform3x4
    makeTranslationTransform(const gp::Float32 tx, const gp::Float32 ty, const gp::Float32 tz) noexcept
{
    rendercore::PackedTransform3x4 t{};
    t.rows[0][0] = 1.0f;
    t.rows[0][3] = tx;
    t.rows[1][1] = 1.0f;
    t.rows[1][3] = ty;
    t.rows[2][2] = 1.0f;
    t.rows[2][3] = tz;
    return t;
}

/// @brief Creates a `rendercore::Meshlet` with the requested triangle count, material slot, and flags.
[[nodiscard]] rendercore::Meshlet makeMeshlet(
    const gp::UInt8 triangleCount,
    const gp::UInt32 materialSlot,
    const rendercore::MeshletFlags flags = rendercore::MeshletFlags::LeafCluster
) noexcept
{
    rendercore::Meshlet m{};
    m.vertexOffset = 0u;
    m.triangleOffset = 0u;
    m.vertexCount = 64u;
    m.triangleCount = triangleCount;
    m.flags = flags;
    m.materialSlot = materialSlot;
    return m;
}

/// @brief Creates a `rendercore::MeshletBounds` with center, radius, cone axis, and cone cutoff.
[[nodiscard]] rendercore::MeshletBounds makeMeshletBounds(
    const gp::Float32 cx,
    const gp::Float32 cy,
    const gp::Float32 cz,
    const gp::Float32 radius,
    const gp::Float32 ax,
    const gp::Float32 ay,
    const gp::Float32 az,
    const gp::Float32 coneCutoff
) noexcept
{
    rendercore::MeshletBounds b{};
    b.center = math::Vector3<gp::Float32>(cx, cy, cz);
    b.radius = radius;
    b.coneAxis = math::Vector3<gp::Float32>(ax, ay, az);
    b.coneCutoff = coneCutoff;
    return b;
}

/// @brief Creates a structured buffer, uploads `initialData` (or zeroes when null), and transitions to `finalAccess`.
[[nodiscard]] rhi::resource::BufferRef createStructuredBuffer(
    const char* const name,
    const gp::UInt32 elementCount,
    const gp::UInt32 stride,
    const void* const initialData,
    const rhi::resource::BufferUsageFlags usage,
    const rhi::sync::ResourceAccess finalAccess
)
{
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    const gp::UInt32 byteSize = elementCount * stride;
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
        if (initialData != nullptr)
        {
            gp::memory::copyMemory(mapped, initialData, byteSize);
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

/// @brief Builds a full-chain Hi-Z texture on the live GPU from a synthetic Reverse-Z depth field where pixels with
///        `x < occluderRightCol` hold `0.85f` (near occluder) and the rest hold `0.0f` (far plane).
[[nodiscard]] rhi::resource::TextureRef buildSyntheticHzbOnGpu(
    rhi::shader::ComputeShader* const hzbShader,
    rhi::pipeline::ComputePipelineState* const hzbPipeline,
    rhi::resource::Buffer* const spdCounterBuffer,
    rhi::view::UnorderedAccessView* const spdCounterUav,
    const gp::UInt32 extent,
    const gp::UInt32 occluderRightCol
)
{
    rhi::DynamicRHI* const rhi = rhi::getDynamicRHI();
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    const gp::UInt32 mipCount = computeHzbMipCount(extent, extent);

    gp::Vector<gp::Float32> depthData(static_cast<gp::USize>(extent) * extent, 0.0f);
    for (gp::UInt32 y = 0u; y < extent; ++y)
    {
        for (gp::UInt32 x = 0u; x < extent; ++x)
        {
            depthData[static_cast<gp::USize>(y) * extent + x] = (x < occluderRightCol) ? 0.85f : 0.0f;
        }
    }

    rhi::resource::TextureRef depthTex = cmdList.createTexture(
        rhi::resource::TextureCreateDesc::create2D(
            "ClusterCullTestDepth",
            static_cast<gp::Int32>(extent),
            static_cast<gp::Int32>(extent),
            rhi::PixelFormat::R32_Float
        )
            .setNumMips(1u)
            .setFlags(rhi::resource::TextureCreateFlags::ShaderResource)
            .setInitialState(rhi::sync::ResourceAccess::SRVCompute)
    );
    if (!depthTex.isValid())
    {
        return rhi::resource::TextureRef{};
    }
    rhi::resource::UpdateTextureRegion2D region{};
    region.width = extent;
    region.height = extent;
    rhi->updateTexture2D(
        cmdList,
        depthTex.get(),
        0u,
        region,
        extent * static_cast<gp::UInt32>(sizeof(gp::Float32)),
        reinterpret_cast<const gp::UInt8*>(depthData.data())
    );

    rhi::resource::TextureRef hzbTex = cmdList.createTexture(
        rhi::resource::TextureCreateDesc::create2D(
            "ClusterCullTestHZB",
            static_cast<gp::Int32>(extent),
            static_cast<gp::Int32>(extent),
            rhi::PixelFormat::R32_Float
        )
            .setNumMips(static_cast<gp::UInt8>(mipCount))
            .setFlags(rhi::resource::TextureCreateFlags::ShaderResource | rhi::resource::TextureCreateFlags::UAV)
            .setInitialState(rhi::sync::ResourceAccess::UAVCompute)
    );
    rhi::resource::TextureRef dummyTex = cmdList.createTexture(
        rhi::resource::TextureCreateDesc::create2DArray(
            "ClusterCullTestDummyHZB", 1, 1, static_cast<gp::UInt16>(kMaxHzbMipCount), rhi::PixelFormat::R32_Float
        )
            .setFlags(rhi::resource::TextureCreateFlags::ShaderResource | rhi::resource::TextureCreateFlags::UAV)
            .setInitialState(rhi::sync::ResourceAccess::UAVCompute)
    );
    if (!hzbTex.isValid() || !dummyTex.isValid())
    {
        return rhi::resource::TextureRef{};
    }

    rhi::view::UnorderedAccessViewRef mipUavs[kMaxHzbMipCount]{};
    for (gp::UInt32 m = 0u; m < mipCount; ++m)
    {
        mipUavs[m] = rhi->createUnorderedAccessView(
            cmdList,
            hzbTex.get(),
            rhi::view::ViewDesc::createTextureUAV()
                .setDimension(rhi::resource::TextureDimension::Texture2D)
                .setMipLevel(static_cast<gp::UInt8>(m))
                .asViewDesc()
        );
    }
    for (gp::UInt32 m = mipCount; m < kMaxHzbMipCount; ++m)
    {
        mipUavs[m] = rhi->createUnorderedAccessView(
            cmdList,
            dummyTex.get(),
            rhi::view::ViewDesc::createTextureUAV()
                .setDimension(rhi::resource::TextureDimension::Texture2D)
                .setMipLevel(0u)
                .setArrayRange(static_cast<gp::UInt16>(m), 1u)
                .asViewDesc()
        );
    }

    const BuildHzbParams hzbParams = makeBuildHzbParams(extent, extent, extent, extent);
    cmdList.setComputePipelineState(hzbPipeline);
    rhi::shader::BatchedShaderParameters& params = cmdList.getScratchShaderParameters();
    params.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(hzbParams)), &hzbParams);
    params.setShaderTexture(1u, depthTex.get());
    for (gp::UInt32 m = 0u; m < kMaxHzbMipCount; ++m)
    {
        params.setUAVParameter(2u + m, mipUavs[m].get());
    }
    params.setUAVParameter(2u + kMaxHzbMipCount, spdCounterUav);
    cmdList.setBatchedShaderParameters(hzbShader, params);
    cmdList.dispatchComputeShader(hzbParams.spdParams[2], hzbParams.spdParams[3], 1u);

    const rhi::sync::TransitionInfo postTransitions[2] = {
        rhi::sync::TransitionInfo(
            hzbTex.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::SRVCompute
        ),
        rhi::sync::TransitionInfo(
            spdCounterBuffer, rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::UAVCompute
        ),
    };
    cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(postTransitions, 2u));
    cmdList.blockUntilGPUIdle(true);
    return hzbTex;
}

/// @brief GPU scene + meshlet harness running `InstanceCull` -> `ClusterCull` (Pass 1 and optional Pass 2) on Vulkan.
struct ClusterCullGpuHarness
{
    static constexpr gp::UInt32 kHzbExtent = 64u;
    static constexpr gp::UInt32 kViewportWidth = 1280u;
    static constexpr gp::UInt32 kViewportHeight = 720u;
    static constexpr gp::UInt32 kMaxClusters = 256u;

    rhi::shader::ComputeShaderRef hzbShader{};
    rhi::shader::ComputeShaderRef instanceCullShader{};
    rhi::shader::ComputeShaderRef clusterCullShader{};
    rhi::pipeline::ComputePipelineStateRef hzbPipeline{};
    rhi::pipeline::ComputePipelineStateRef instanceCullPipeline{};
    rhi::pipeline::ComputePipelineStateRef clusterCullPipeline{};
    rhi::pipeline::SamplerStateRef pointClampSampler{};
    rhi::resource::BufferRef spdCounterBuffer{};
    rhi::view::UnorderedAccessViewRef spdCounterUav{};

    [[nodiscard]] bool init()
    {
        rhi::DynamicRHI* const rhi = rhi::getDynamicRHI();
        rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();

        hzbShader = rhi->createComputeShader(
            compileTestShader("culling/BuildHZB.hlsl", "mainCS", rhi::shader::ShaderFrequency::Compute),
            rhi::shader::ShaderHash{}
        );
        instanceCullShader = rhi->createComputeShader(
            compileTestShader("culling/InstanceCull.hlsl", "mainCS", rhi::shader::ShaderFrequency::Compute),
            rhi::shader::ShaderHash{}
        );
        clusterCullShader = rhi->createComputeShader(
            compileTestShader("virtualgeometry/ClusterCull.hlsl", "mainCS", rhi::shader::ShaderFrequency::Compute),
            rhi::shader::ShaderHash{}
        );
        if (!hzbShader.isValid() || !instanceCullShader.isValid() || !clusterCullShader.isValid())
        {
            return false;
        }
        hzbPipeline = rhi->createComputePipelineState(hzbShader.get());
        instanceCullPipeline = rhi->createComputePipelineState(instanceCullShader.get());
        clusterCullPipeline = rhi->createComputePipelineState(clusterCullShader.get());
        pointClampSampler = rhi->createSamplerState(
            rhi::pipeline::SamplerStateDesc(
                rhi::pipeline::SamplerFilter::Point,
                rhi::pipeline::SamplerAddressMode::Clamp,
                rhi::pipeline::SamplerAddressMode::Clamp,
                rhi::pipeline::SamplerAddressMode::Clamp
            )
        );
        if (!hzbPipeline.isValid() || !instanceCullPipeline.isValid() || !clusterCullPipeline.isValid() ||
            !pointClampSampler.isValid())
        {
            return false;
        }

        const rhi::resource::BufferUsageFlags kRW =
            rhi::resource::BufferUsageFlags::Static | rhi::resource::BufferUsageFlags::StructuredBuffer |
            rhi::resource::BufferUsageFlags::ShaderResource | rhi::resource::BufferUsageFlags::UnorderedAccess;
        spdCounterBuffer = createStructuredBuffer(
            "ClusterTestSpdCounter", 1u, sizeof(gp::UInt32), nullptr, kRW, rhi::sync::ResourceAccess::UAVCompute
        );
        if (!spdCounterBuffer.isValid())
        {
            return false;
        }
        spdCounterUav = rhi->createUnorderedAccessView(
            cmdList,
            spdCounterBuffer.get(),
            rhi::view::ViewDesc::createBufferUAV()
                .setType(rhi::view::BufferViewType::Structured)
                .setStride(sizeof(gp::UInt32))
                .setNumElements(1u)
                .asViewDesc()
        );
        return spdCounterUav.isValid();
    }

    struct RunResult
    {
        gp::UInt32 pass1VisibleClusters{ 0u };
        gp::UInt32 pass1OccludedClusters{ 0u };
        gp::UInt32 totalVisibleClusters{ 0u };
        gp::UInt32 pass2DisoccludedClusters{ 0u };
        ClusterCullStats pass1Stats{};
        ClusterCullStats finalStats{};
        gp::Vector<rendercore::VisibleCluster> visibleClusters{};
        gp::Vector<rhi::command::DrawIndirectParameters> indirectArgs{};
    };

    [[nodiscard]] bool runTwoLevel(
        const gp::Vector<gp::Float32>& instanceBoundsXYZW,
        const gp::Vector<GpuSceneInstanceData>& instanceData,
        const gp::Vector<rendercore::PackedTransform3x4>& transforms,
        const gp::Vector<rendercore::Meshlet>& meshlets,
        const gp::Vector<rendercore::MeshletBounds>& meshletBounds,
        const gp::Float32 prevCamX,
        const gp::Float32 currCamX,
        const gp::UInt32 prevOccluderRightCol,
        const gp::UInt32 currOccluderRightCol,
        const ClusterCullFlags cullFlags,
        const bool runPass2,
        RunResult& outResult
    )
    {
        rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
        const gp::UInt32 instanceCount = static_cast<gp::UInt32>(instanceData.size());
        const gp::UInt32 meshletCount = static_cast<gp::UInt32>(meshlets.size());
        const gp::UInt32 hzbMipCount = computeHzbMipCount(kHzbExtent, kHzbExtent);

        rhi::resource::TextureRef prevHzb = buildSyntheticHzbOnGpu(
            hzbShader.get(),
            hzbPipeline.get(),
            spdCounterBuffer.get(),
            spdCounterUav.get(),
            kHzbExtent,
            prevOccluderRightCol
        );
        rhi::resource::TextureRef currHzb = buildSyntheticHzbOnGpu(
            hzbShader.get(),
            hzbPipeline.get(),
            spdCounterBuffer.get(),
            spdCounterUav.get(),
            kHzbExtent,
            currOccluderRightCol
        );
        if (!prevHzb.isValid() || !currHzb.isValid())
        {
            return false;
        }

        const rhi::resource::BufferUsageFlags kSRV = rhi::resource::BufferUsageFlags::Static |
                                                     rhi::resource::BufferUsageFlags::StructuredBuffer |
                                                     rhi::resource::BufferUsageFlags::ShaderResource;
        const rhi::resource::BufferUsageFlags kRW = kSRV | rhi::resource::BufferUsageFlags::UnorderedAccess;
        const rhi::resource::BufferUsageFlags kIndirectRW = kRW | rhi::resource::BufferUsageFlags::DrawIndirect;

        constexpr gp::UInt32 kInstArgStride = sizeof(rhi::command::DrawIndexedIndirectParameters);
        constexpr gp::UInt32 kClusterArgStride = sizeof(rhi::command::DrawIndirectParameters);
        const gp::UInt32 instArgCount = (1u + DeferredRenderer::kShadowCascadeCount) * instanceCount;

        rhi::resource::BufferRef boundsBuf = createStructuredBuffer(
            "TestBounds", instanceCount, 16u, instanceBoundsXYZW.data(), kSRV, rhi::sync::ResourceAccess::SRVCompute
        );
        rhi::resource::BufferRef instDataBuf = createStructuredBuffer(
            "TestInstanceData",
            instanceCount,
            sizeof(GpuSceneInstanceData),
            instanceData.data(),
            kSRV,
            rhi::sync::ResourceAccess::SRVCompute
        );
        rhi::resource::BufferRef transformsBuf = createStructuredBuffer(
            "TestTransforms",
            instanceCount,
            sizeof(rendercore::PackedTransform3x4),
            transforms.data(),
            kSRV,
            rhi::sync::ResourceAccess::SRVCompute
        );
        rhi::resource::BufferRef meshletsBuf = createStructuredBuffer(
            "TestMeshlets",
            meshletCount,
            sizeof(rendercore::Meshlet),
            meshlets.data(),
            kSRV,
            rhi::sync::ResourceAccess::SRVCompute
        );
        rhi::resource::BufferRef meshletBoundsBuf = createStructuredBuffer(
            "TestMeshletBounds",
            meshletCount,
            sizeof(rendercore::MeshletBounds),
            meshletBounds.data(),
            kSRV,
            rhi::sync::ResourceAccess::SRVCompute
        );

        rhi::resource::BufferRef instArgsBuf = createStructuredBuffer(
            "TestInstArgs", instArgCount, kInstArgStride, nullptr, kIndirectRW, rhi::sync::ResourceAccess::UAVCompute
        );
        rhi::resource::BufferRef instCountsBuf = createStructuredBuffer(
            "TestInstCounts",
            kInstanceCountSlotTotal,
            sizeof(gp::UInt32),
            nullptr,
            kIndirectRW,
            rhi::sync::ResourceAccess::UAVCompute
        );
        rhi::resource::BufferRef instOccludedIdxBuf = createStructuredBuffer(
            "TestInstOccIdx", instanceCount, sizeof(gp::UInt32), nullptr, kRW, rhi::sync::ResourceAccess::UAVCompute
        );
        rhi::resource::BufferRef instOccludedCntBuf = createStructuredBuffer(
            "TestInstOccCnt", 1u, sizeof(gp::UInt32), nullptr, kRW, rhi::sync::ResourceAccess::UAVCompute
        );
        rhi::resource::BufferRef instDisoccArgsBuf = createStructuredBuffer(
            "TestInstDisoccArgs",
            instanceCount,
            kInstArgStride,
            nullptr,
            kIndirectRW,
            rhi::sync::ResourceAccess::UAVCompute
        );

        rhi::resource::BufferRef visClustersBuf = createStructuredBuffer(
            "TestVisClusters",
            kMaxClusters,
            sizeof(rendercore::VisibleCluster),
            nullptr,
            kRW,
            rhi::sync::ResourceAccess::UAVCompute
        );
        rhi::resource::BufferRef clusterArgsBuf = createStructuredBuffer(
            "TestClusterArgs",
            kMaxClusters,
            kClusterArgStride,
            nullptr,
            kIndirectRW,
            rhi::sync::ResourceAccess::UAVCompute
        );
        rhi::resource::BufferRef disoccClusterArgsBuf = createStructuredBuffer(
            "TestDisoccClusterArgs",
            kMaxClusters,
            kClusterArgStride,
            nullptr,
            kIndirectRW,
            rhi::sync::ResourceAccess::UAVCompute
        );
        rhi::resource::BufferRef clusterCountsBuf = createStructuredBuffer(
            "TestClusterCounts",
            kClusterCullCountSlotCount,
            sizeof(gp::UInt32),
            nullptr,
            kIndirectRW,
            rhi::sync::ResourceAccess::UAVCompute
        );
        rhi::resource::BufferRef occClustersBuf = createStructuredBuffer(
            "TestOccClusters",
            kMaxClusters,
            sizeof(OccludedClusterRecord),
            nullptr,
            kRW,
            rhi::sync::ResourceAccess::UAVCompute
        );
        rhi::resource::BufferRef occClusterCntBuf = createStructuredBuffer(
            "TestOccClusterCnt", 1u, sizeof(gp::UInt32), nullptr, kRW, rhi::sync::ResourceAccess::UAVCompute
        );
        rhi::resource::BufferRef statsBuf = createStructuredBuffer(
            "TestClusterStats",
            kClusterCullStatsCounterCount,
            sizeof(gp::UInt32),
            nullptr,
            kRW,
            rhi::sync::ResourceAccess::UAVCompute
        );

        rhi::DynamicRHI* const rhi = rhi::getDynamicRHI();
        auto makeSrv =
            [rhi, &cmdList](rhi::resource::Buffer* const buf, const gp::UInt32 stride, const gp::UInt32 count)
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
        auto makeUav =
            [rhi, &cmdList](rhi::resource::Buffer* const buf, const gp::UInt32 stride, const gp::UInt32 count)
        {
            return rhi->createUnorderedAccessView(
                cmdList,
                buf,
                rhi::view::ViewDesc::createBufferUAV()
                    .setType(rhi::view::BufferViewType::Structured)
                    .setStride(stride)
                    .setNumElements(count)
                    .asViewDesc()
            );
        };

        rhi::view::ShaderResourceViewRef boundsSrv = makeSrv(boundsBuf.get(), 16u, instanceCount);
        rhi::view::ShaderResourceViewRef instDataSrv =
            makeSrv(instDataBuf.get(), sizeof(GpuSceneInstanceData), instanceCount);
        rhi::view::ShaderResourceViewRef transformsSrv =
            makeSrv(transformsBuf.get(), sizeof(rendercore::PackedTransform3x4), instanceCount);
        rhi::view::ShaderResourceViewRef meshletsSrv =
            makeSrv(meshletsBuf.get(), sizeof(rendercore::Meshlet), meshletCount);
        rhi::view::ShaderResourceViewRef meshletBoundsSrv =
            makeSrv(meshletBoundsBuf.get(), sizeof(rendercore::MeshletBounds), meshletCount);
        rhi::view::ShaderResourceViewRef instArgsSrv = makeSrv(instArgsBuf.get(), kInstArgStride, instArgCount);
        rhi::view::ShaderResourceViewRef instDisoccArgsSrv =
            makeSrv(instDisoccArgsBuf.get(), kInstArgStride, instanceCount);
        rhi::view::ShaderResourceViewRef instCountsSrv =
            makeSrv(instCountsBuf.get(), sizeof(gp::UInt32), kInstanceCountSlotTotal);

        rhi::view::UnorderedAccessViewRef instArgsUav = makeUav(instArgsBuf.get(), kInstArgStride, instArgCount);
        rhi::view::UnorderedAccessViewRef instCountsUav =
            makeUav(instCountsBuf.get(), sizeof(gp::UInt32), kInstanceCountSlotTotal);
        rhi::view::UnorderedAccessViewRef instOccIdxUav =
            makeUav(instOccludedIdxBuf.get(), sizeof(gp::UInt32), instanceCount);
        rhi::view::UnorderedAccessViewRef instOccCntUav = makeUav(instOccludedCntBuf.get(), sizeof(gp::UInt32), 1u);
        rhi::view::UnorderedAccessViewRef instDisoccArgsUav =
            makeUav(instDisoccArgsBuf.get(), kInstArgStride, instanceCount);

        rhi::view::UnorderedAccessViewRef visClustersUav =
            makeUav(visClustersBuf.get(), sizeof(rendercore::VisibleCluster), kMaxClusters);
        rhi::view::UnorderedAccessViewRef clusterArgsUav =
            makeUav(clusterArgsBuf.get(), kClusterArgStride, kMaxClusters);
        rhi::view::UnorderedAccessViewRef disoccClusterArgsUav =
            makeUav(disoccClusterArgsBuf.get(), kClusterArgStride, kMaxClusters);
        rhi::view::UnorderedAccessViewRef clusterCountsUav =
            makeUav(clusterCountsBuf.get(), sizeof(gp::UInt32), kClusterCullCountSlotCount);
        rhi::view::UnorderedAccessViewRef occClustersUav =
            makeUav(occClustersBuf.get(), sizeof(OccludedClusterRecord), kMaxClusters);
        rhi::view::UnorderedAccessViewRef occClusterCntUav = makeUav(occClusterCntBuf.get(), sizeof(gp::UInt32), 1u);
        rhi::view::UnorderedAccessViewRef statsUav =
            makeUav(statsBuf.get(), sizeof(gp::UInt32), kClusterCullStatsCounterCount);

        gp::Float32 prevVP[16]{};
        gp::Float32 currVP[16]{};
        makeReverseZViewProj(prevCamX, prevVP);
        makeReverseZViewProj(currCamX, currVP);
        const bool enableHzb = (cullFlags & ClusterCullFlags::HZB) != ClusterCullFlags::None;

        auto transitionBuf = [&cmdList](
                                 rhi::resource::Buffer* const buf,
                                 const rhi::sync::ResourceAccess before,
                                 const rhi::sync::ResourceAccess after
                             )
        {
            const rhi::sync::TransitionInfo tr(buf, before, after);
            cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&tr, 1u));
        };

        // 1. InstanceCull Pass 1.
        {
            TestInstanceCullGlobals g{};
            gp::memory::copyMemory(g.hzbViewProj, prevVP, sizeof(prevVP));
            extractReverseZFrustumPlanes(currVP, g.frustumPlanes);
            g.cullParams[0] = static_cast<gp::Float32>(instanceCount);
            g.cullParams[1] = 1.0f;
            g.cullParams[2] = enableHzb ? 1.0f : 0.0f;
            g.cullParams[3] = static_cast<gp::Float32>(hzbMipCount - 1u);
            g.hzbSize[0] = static_cast<gp::Float32>(kHzbExtent);
            g.hzbSize[1] = static_cast<gp::Float32>(kHzbExtent);
            g.hzbSize[2] = static_cast<gp::Float32>(instanceCount);
            g.hzbSize[3] = 0.0f;

            cmdList.setComputePipelineState(instanceCullPipeline.get());
            rhi::shader::BatchedShaderParameters& p = cmdList.getScratchShaderParameters();
            p.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(g)), &g);
            p.setShaderTexture(1u, prevHzb.get());
            p.setShaderSampler(2u, pointClampSampler.get());
            p.setUAVParameter(3u, instArgsUav.get());
            p.setShaderResourceViewParameter(4u, boundsSrv.get());
            p.setShaderResourceViewParameter(5u, instDataSrv.get());
            p.setUAVParameter(6u, instCountsUav.get());
            p.setUAVParameter(7u, instOccIdxUav.get());
            p.setUAVParameter(8u, instOccCntUav.get());
            p.setUAVParameter(9u, instDisoccArgsUav.get());
            cmdList.setBatchedShaderParameters(instanceCullShader.get(), p);
            cmdList.dispatchComputeShader((instanceCount + 63u) / 64u, 1u, 1u);
        }

        // Barrier: InstanceCull P1 UAV -> ClusterCull P1 SRV.
        transitionBuf(instArgsBuf.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::SRVCompute);
        transitionBuf(
            instCountsBuf.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::SRVCompute
        );

        // 2. ClusterCull Pass 1.
        {
            ClusterCullParams g{};
            gp::memory::copyMemory(g.viewProj, currVP, sizeof(currVP));
            gp::memory::copyMemory(g.hzbViewProj, prevVP, sizeof(prevVP));
            extractReverseZFrustumPlanes(currVP, g.frustumPlanes);
            g.cameraPosition[0] = currCamX;
            g.viewportSize[0] = static_cast<gp::Float32>(kViewportWidth);
            g.viewportSize[1] = static_cast<gp::Float32>(kViewportHeight);
            g.viewportSize[2] = static_cast<gp::Float32>(kHzbExtent);
            g.viewportSize[3] = static_cast<gp::Float32>(kHzbExtent);
            g.cullFlags[0] = static_cast<gp::UInt32>(cullFlags);
            g.cullFlags[1] = hzbMipCount - 1u;
            g.cullFlags[2] = kMaxClusters;
            g.cullFlags[3] = 0u;

            cmdList.setComputePipelineState(clusterCullPipeline.get());
            rhi::shader::BatchedShaderParameters& p = cmdList.getScratchShaderParameters();
            p.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(g)), &g);
            p.setShaderTexture(1u, prevHzb.get());
            p.setShaderSampler(2u, pointClampSampler.get());
            p.setShaderResourceViewParameter(3u, instArgsSrv.get());
            p.setShaderResourceViewParameter(4u, instCountsSrv.get());
            p.setShaderResourceViewParameter(5u, instDataSrv.get());
            p.setShaderResourceViewParameter(6u, transformsSrv.get());
            p.setShaderResourceViewParameter(7u, meshletsSrv.get());
            p.setShaderResourceViewParameter(8u, meshletBoundsSrv.get());
            p.setUAVParameter(9u, visClustersUav.get());
            p.setUAVParameter(10u, clusterArgsUav.get());
            p.setUAVParameter(11u, disoccClusterArgsUav.get());
            p.setUAVParameter(12u, clusterCountsUav.get());
            p.setUAVParameter(13u, occClustersUav.get());
            p.setUAVParameter(14u, occClusterCntUav.get());
            p.setUAVParameter(15u, statsUav.get());
            cmdList.setBatchedShaderParameters(clusterCullShader.get(), p);
            cmdList.dispatchComputeShader(instanceCount, 1u, 1u);
        }

        // Snapshot Pass 1 counts & stats.
        transitionBuf(
            clusterCountsBuf.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc
        );
        transitionBuf(
            occClusterCntBuf.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc
        );
        transitionBuf(statsBuf.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc);
        cmdList.blockUntilGPUIdle(true);

        if (const gp::UInt32* const ptr = static_cast<const gp::UInt32*>(cmdList.lockBuffer(
                clusterCountsBuf.get(),
                0u,
                kClusterCullCountSlotCount * sizeof(gp::UInt32),
                rhi::resource::ResourceLockMode::ReadOnly
            ));
            ptr != nullptr)
        {
            outResult.pass1VisibleClusters = ptr[kClusterCullCountSlotVisible];
            cmdList.unlockBuffer(clusterCountsBuf.get());
        }
        if (const gp::UInt32* const ptr = static_cast<const gp::UInt32*>(cmdList.lockBuffer(
                occClusterCntBuf.get(), 0u, sizeof(gp::UInt32), rhi::resource::ResourceLockMode::ReadOnly
            ));
            ptr != nullptr)
        {
            outResult.pass1OccludedClusters = ptr[0];
            cmdList.unlockBuffer(occClusterCntBuf.get());
        }
        if (const ClusterCullStats* const ptr = static_cast<const ClusterCullStats*>(cmdList.lockBuffer(
                statsBuf.get(), 0u, sizeof(ClusterCullStats), rhi::resource::ResourceLockMode::ReadOnly
            ));
            ptr != nullptr)
        {
            outResult.pass1Stats = *ptr;
            cmdList.unlockBuffer(statsBuf.get());
        }

        if (runPass2)
        {
            transitionBuf(
                instArgsBuf.get(), rhi::sync::ResourceAccess::SRVCompute, rhi::sync::ResourceAccess::UAVCompute
            );
            transitionBuf(
                instCountsBuf.get(), rhi::sync::ResourceAccess::SRVCompute, rhi::sync::ResourceAccess::UAVCompute
            );
            transitionBuf(
                instOccludedIdxBuf.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::UAVCompute
            );
            transitionBuf(
                instOccludedCntBuf.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::UAVCompute
            );
            transitionBuf(
                clusterCountsBuf.get(), rhi::sync::ResourceAccess::CopySrc, rhi::sync::ResourceAccess::UAVCompute
            );
            transitionBuf(
                occClusterCntBuf.get(), rhi::sync::ResourceAccess::CopySrc, rhi::sync::ResourceAccess::UAVCompute
            );
            transitionBuf(statsBuf.get(), rhi::sync::ResourceAccess::CopySrc, rhi::sync::ResourceAccess::UAVCompute);

            // 3. InstanceCull Pass 2 against currHzb.
            {
                TestInstanceCullGlobals g{};
                gp::memory::copyMemory(g.hzbViewProj, currVP, sizeof(currVP));
                extractReverseZFrustumPlanes(currVP, g.frustumPlanes);
                g.cullParams[0] = static_cast<gp::Float32>(instanceCount);
                g.cullParams[1] = 1.0f;
                g.cullParams[2] = enableHzb ? 1.0f : 0.0f;
                g.cullParams[3] = static_cast<gp::Float32>(hzbMipCount - 1u);
                g.hzbSize[0] = static_cast<gp::Float32>(kHzbExtent);
                g.hzbSize[1] = static_cast<gp::Float32>(kHzbExtent);
                g.hzbSize[2] = static_cast<gp::Float32>(instanceCount);
                g.hzbSize[3] = 1.0f;

                cmdList.setComputePipelineState(instanceCullPipeline.get());
                rhi::shader::BatchedShaderParameters& p = cmdList.getScratchShaderParameters();
                p.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(g)), &g);
                p.setShaderTexture(1u, currHzb.get());
                p.setShaderSampler(2u, pointClampSampler.get());
                p.setUAVParameter(3u, instArgsUav.get());
                p.setShaderResourceViewParameter(4u, boundsSrv.get());
                p.setShaderResourceViewParameter(5u, instDataSrv.get());
                p.setUAVParameter(6u, instCountsUav.get());
                p.setUAVParameter(7u, instOccIdxUav.get());
                p.setUAVParameter(8u, instOccCntUav.get());
                p.setUAVParameter(9u, instDisoccArgsUav.get());
                cmdList.setBatchedShaderParameters(instanceCullShader.get(), p);
                cmdList.dispatchComputeShader((instanceCount + 63u) / 64u, 1u, 1u);
            }

            transitionBuf(
                instDisoccArgsBuf.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::SRVCompute
            );
            transitionBuf(
                instCountsBuf.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::SRVCompute
            );
            transitionBuf(
                visClustersBuf.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::UAVCompute
            );
            transitionBuf(
                clusterArgsBuf.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::UAVCompute
            );
            transitionBuf(
                occClustersBuf.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::UAVCompute
            );

            // 4. ClusterCull Pass 2 against currHzb.
            {
                ClusterCullParams g{};
                gp::memory::copyMemory(g.viewProj, currVP, sizeof(currVP));
                gp::memory::copyMemory(g.hzbViewProj, currVP, sizeof(currVP));
                extractReverseZFrustumPlanes(currVP, g.frustumPlanes);
                g.cameraPosition[0] = currCamX;
                g.viewportSize[0] = static_cast<gp::Float32>(kViewportWidth);
                g.viewportSize[1] = static_cast<gp::Float32>(kViewportHeight);
                g.viewportSize[2] = static_cast<gp::Float32>(kHzbExtent);
                g.viewportSize[3] = static_cast<gp::Float32>(kHzbExtent);
                g.cullFlags[0] = static_cast<gp::UInt32>(cullFlags);
                g.cullFlags[1] = hzbMipCount - 1u;
                g.cullFlags[2] = kMaxClusters;
                g.cullFlags[3] = 1u;

                cmdList.setComputePipelineState(clusterCullPipeline.get());
                rhi::shader::BatchedShaderParameters& p = cmdList.getScratchShaderParameters();
                p.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(g)), &g);
                p.setShaderTexture(1u, currHzb.get());
                p.setShaderSampler(2u, pointClampSampler.get());
                p.setShaderResourceViewParameter(3u, instDisoccArgsSrv.get());
                p.setShaderResourceViewParameter(4u, instCountsSrv.get());
                p.setShaderResourceViewParameter(5u, instDataSrv.get());
                p.setShaderResourceViewParameter(6u, transformsSrv.get());
                p.setShaderResourceViewParameter(7u, meshletsSrv.get());
                p.setShaderResourceViewParameter(8u, meshletBoundsSrv.get());
                p.setUAVParameter(9u, visClustersUav.get());
                p.setUAVParameter(10u, clusterArgsUav.get());
                p.setUAVParameter(11u, disoccClusterArgsUav.get());
                p.setUAVParameter(12u, clusterCountsUav.get());
                p.setUAVParameter(13u, occClustersUav.get());
                p.setUAVParameter(14u, occClusterCntUav.get());
                p.setUAVParameter(15u, statsUav.get());
                cmdList.setBatchedShaderParameters(clusterCullShader.get(), p);
                const gp::UInt32 occGroups = (kMaxClusters + kClusterCullGroupSize - 1u) / kClusterCullGroupSize;
                const gp::UInt32 groupsX = (instanceCount > occGroups) ? instanceCount : occGroups;
                cmdList.dispatchComputeShader(groupsX, 2u, 1u);
            }

            transitionBuf(
                clusterCountsBuf.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc
            );
            transitionBuf(statsBuf.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc);
        }

        transitionBuf(visClustersBuf.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc);
        transitionBuf(clusterArgsBuf.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc);
        cmdList.blockUntilGPUIdle(true);

        if (const gp::UInt32* const ptr = static_cast<const gp::UInt32*>(cmdList.lockBuffer(
                clusterCountsBuf.get(),
                0u,
                kClusterCullCountSlotCount * sizeof(gp::UInt32),
                rhi::resource::ResourceLockMode::ReadOnly
            ));
            ptr != nullptr)
        {
            outResult.totalVisibleClusters = ptr[kClusterCullCountSlotVisible];
            outResult.pass2DisoccludedClusters = ptr[kClusterCullCountSlotDisoccluded];
            cmdList.unlockBuffer(clusterCountsBuf.get());
        }
        if (const ClusterCullStats* const ptr = static_cast<const ClusterCullStats*>(cmdList.lockBuffer(
                statsBuf.get(), 0u, sizeof(ClusterCullStats), rhi::resource::ResourceLockMode::ReadOnly
            ));
            ptr != nullptr)
        {
            outResult.finalStats = *ptr;
            cmdList.unlockBuffer(statsBuf.get());
        }

        if (outResult.totalVisibleClusters > 0u)
        {
            const gp::UInt32 readCount =
                (outResult.totalVisibleClusters <= kMaxClusters) ? outResult.totalVisibleClusters : kMaxClusters;
            outResult.visibleClusters.resize(readCount);
            if (const rendercore::VisibleCluster* const ptr =
                    static_cast<const rendercore::VisibleCluster*>(cmdList.lockBuffer(
                        visClustersBuf.get(),
                        0u,
                        readCount * sizeof(rendercore::VisibleCluster),
                        rhi::resource::ResourceLockMode::ReadOnly
                    ));
                ptr != nullptr)
            {
                gp::memory::copyMemory(
                    outResult.visibleClusters.data(), ptr, readCount * sizeof(rendercore::VisibleCluster)
                );
                cmdList.unlockBuffer(visClustersBuf.get());
            }

            outResult.indirectArgs.resize(readCount);
            if (const rhi::command::DrawIndirectParameters* const ptr =
                    static_cast<const rhi::command::DrawIndirectParameters*>(cmdList.lockBuffer(
                        clusterArgsBuf.get(),
                        0u,
                        readCount * sizeof(rhi::command::DrawIndirectParameters),
                        rhi::resource::ResourceLockMode::ReadOnly
                    ));
                ptr != nullptr)
            {
                gp::memory::copyMemory(
                    outResult.indirectArgs.data(), ptr, readCount * sizeof(rhi::command::DrawIndirectParameters)
                );
                cmdList.unlockBuffer(clusterArgsBuf.get());
            }
        }
        return true;
    }
};

}   // namespace

/// @brief Verifies the deferred RDG graph schedules `ClusterCull` after `InstanceCull` and `ClusterCullPass2` after
///        `InstanceCullPass2` with zero ValidationRHI errors.
TEST(ClusterCullTest, DeferredGraphIncludesTwoLevelClusterCullPasses)
{
    ValidationRHIScope rhi{};
    ASSERT_TRUE(rhi.initialize(rhi::kNullRHIModuleName));

    gp::rdg::RDGHost host{};
    gp::rdg::RDGHostDesc hostDesc{};
    hostDesc.width = 256u;
    hostDesc.height = 128u;
    hostDesc.backBufferFormat = rhi::PixelFormat::B8G8R8A8_UNorm;
    hostDesc.createViewport = true;
    ASSERT_TRUE(host.initialize(hostDesc));
    ASSERT_TRUE(rhi.getModuleManager().registerStaticModule(
        kClusterFeatureName, &createClusterDeferredRenderer, &destroyClusterDeferredRenderer
    ));
    DeferredRenderer* const renderer =
        static_cast<DeferredRenderer*>(host.addFeatureModule(rhi.getModuleManager(), kClusterFeatureName));
    ASSERT_NE(renderer, nullptr);
    renderer->getRendererSettings() = DeferredRendererSettings{ 128u, 64u };

    gp::rdg::RDGBuilder& builder = host.beginFrame();
    ASSERT_EQ(builder.compile().status, gp::rdg::RDGCompileStatus::Success);

    gp::rdg::RDGPassHandle instanceCullP1{};
    gp::rdg::RDGPassHandle clusterCullP1{};
    gp::rdg::RDGPassHandle instanceCullP2{};
    gp::rdg::RDGPassHandle clusterCullP2{};

    const gp::UInt32 passCount = builder.getPassCount();
    EXPECT_EQ(passCount, DeferredRenderer::kPassCount);
    for (gp::UInt32 i = 0u; i < passCount; ++i)
    {
        const gp::rdg::RDGPassHandle pass = gp::rdg::RDGPassHandle::make(i, builder.getGraphEpoch());
        const gp::Name name = builder.getPassNode(pass)->name;
        if (name == gp::Name("InstanceCull"))
        {
            instanceCullP1 = pass;
        }
        else if (name == gp::Name("ClusterCull"))
        {
            clusterCullP1 = pass;
        }
        else if (name == gp::Name("InstanceCullPass2"))
        {
            instanceCullP2 = pass;
        }
        else if (name == gp::Name("ClusterCullPass2"))
        {
            clusterCullP2 = pass;
        }
    }

    ASSERT_TRUE(instanceCullP1.isValid() && clusterCullP1.isValid());
    ASSERT_TRUE(instanceCullP2.isValid() && clusterCullP2.isValid());
    EXPECT_TRUE(builder.getPassDependents(instanceCullP1).contains(clusterCullP1.getIndex()));
    EXPECT_TRUE(builder.getPassDependents(instanceCullP2).contains(clusterCullP2.getIndex()));

    EXPECT_TRUE(host.endFrame(nullptr, true));
    host.shutdown();
    static_cast<void>(rhi.getModuleManager().unloadModule(kClusterFeatureName, gp::modules::ModuleShutdownPhase::Exit));
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u);
}

/// @brief Multi-mesh all-visible GPU test: verifies exact triangle conservation (zero missing triangles) across all
///        compacted cluster indirect draws with all 4 culling stages enabled.
TEST(ClusterCullTest, ZeroMissingTrianglesOnMultiMeshAllVisibleScene)
{
    ValidationRHIScope rhi{};
    if (!rhi.initialize(rhi::kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }

    ClusterCullGpuHarness harness{};
    ASSERT_TRUE(harness.init());

    // Build 3 distinct meshes (4, 6, and 10 meshlets) instantiated twice each (6 instances, 40 clusters total).
    const gp::UInt32 meshletCountsPerMesh[3] = { 4u, 6u, 10u };
    gp::UInt32 meshFirstMeshlet[3]{};
    gp::Vector<rendercore::Meshlet> meshlets{};
    gp::Vector<rendercore::MeshletBounds> meshletBounds{};

    for (gp::UInt32 meshIdx = 0u; meshIdx < 3u; ++meshIdx)
    {
        meshFirstMeshlet[meshIdx] = static_cast<gp::UInt32>(meshlets.size());
        for (gp::UInt32 m = 0u; m < meshletCountsPerMesh[meshIdx]; ++m)
        {
            const gp::UInt8 triCount = static_cast<gp::UInt8>(24u + ((meshIdx * 17u + m * 11u) % 100u));
            meshlets.pushBack(makeMeshlet(triCount, meshIdx));
            // Local center offset slightly; cone faces +Z (toward camera at z = 0 looking along -Z).
            const gp::Float32 lx = -0.6f + 0.15f * static_cast<gp::Float32>(m);
            const gp::Float32 ly = -0.3f + 0.1f * static_cast<gp::Float32>(meshIdx);
            meshletBounds.pushBack(makeMeshletBounds(lx, ly, 0.0f, 0.45f, 0.0f, 0.0f, 1.0f, 0.25f));
        }
    }

    gp::Vector<gp::Float32> instanceBounds{};
    gp::Vector<GpuSceneInstanceData> instanceData{};
    gp::Vector<rendercore::PackedTransform3x4> transforms{};
    gp::UInt32 expectedTotalClusters = 0u;
    gp::UInt32 expectedTotalTriangles = 0u;

    for (gp::UInt32 inst = 0u; inst < 6u; ++inst)
    {
        const gp::UInt32 meshIdx = inst % 3u;
        const gp::Float32 tx = -2.5f + 1.0f * static_cast<gp::Float32>(inst);
        const gp::Float32 tz = -12.0f - 2.0f * static_cast<gp::Float32>(inst % 2u);

        instanceBounds.pushBack(tx);
        instanceBounds.pushBack(0.0f);
        instanceBounds.pushBack(tz);
        instanceBounds.pushBack(2.5f);

        GpuSceneInstanceData d{};
        d.indexCount = 300u;
        d.materialIndex = 10u + meshIdx;
        d.meshletRange[0] = meshFirstMeshlet[meshIdx];
        d.meshletRange[1] = meshletCountsPerMesh[meshIdx];
        instanceData.pushBack(d);
        transforms.pushBack(makeTranslationTransform(tx, 0.0f, tz));

        expectedTotalClusters += meshletCountsPerMesh[meshIdx];
        for (gp::UInt32 m = 0u; m < meshletCountsPerMesh[meshIdx]; ++m)
        {
            expectedTotalTriangles += meshlets[meshFirstMeshlet[meshIdx] + m].triangleCount;
        }
    }

    ClusterCullGpuHarness::RunResult result{};
    ASSERT_TRUE(harness.runTwoLevel(
        instanceBounds,
        instanceData,
        transforms,
        meshlets,
        meshletBounds,
        0.0f,
        0.0f,
        0u,
        0u,
        ClusterCullFlags::All,
        false,
        result
    ));

    EXPECT_EQ(result.totalVisibleClusters, expectedTotalClusters);
    EXPECT_EQ(result.finalStats.expandedClusters, expectedTotalClusters);
    EXPECT_EQ(result.finalStats.frustumCulled, 0u);
    EXPECT_EQ(result.finalStats.coneCulled, 0u);
    EXPECT_EQ(result.finalStats.hzbCulled, 0u);
    EXPECT_EQ(result.finalStats.subpixelCulled, 0u);
    EXPECT_EQ(result.finalStats.visibleClusters, expectedTotalClusters);
    EXPECT_EQ(result.finalStats.visibleTriangles, expectedTotalTriangles);

    // Sum triangles from every compacted DrawIndirectParameters record: zero missing triangles.
    gp::UInt32 emittedTriangles = 0u;
    ASSERT_EQ(result.indirectArgs.size(), expectedTotalClusters);
    ASSERT_EQ(result.visibleClusters.size(), expectedTotalClusters);
    for (gp::UInt32 i = 0u; i < expectedTotalClusters; ++i)
    {
        EXPECT_EQ(result.indirectArgs[i].instanceCount, 1u);
        EXPECT_EQ(result.indirectArgs[i].startVertexLocation, 0u);
        EXPECT_EQ(result.indirectArgs[i].startInstanceLocation, i);
        EXPECT_EQ(result.indirectArgs[i].vertexCountPerInstance % 3u, 0u);
        emittedTriangles += result.indirectArgs[i].vertexCountPerInstance / 3u;

        const rendercore::VisibleCluster& vc = result.visibleClusters[i];
        EXPECT_LT(vc.instanceIndex, 6u);
        EXPECT_LT(vc.meshletIndex, static_cast<gp::UInt32>(meshlets.size()));
        EXPECT_EQ(vc.materialIndex, instanceData[vc.instanceIndex].materialIndex);
    }
    EXPECT_EQ(emittedTriangles, expectedTotalTriangles);
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u);
}

/// @brief Multi-mesh GPU culling stats test: verifies frustum, normal-cone backface (with DoubleSided bypass), and
///        subpixel rejection produce exact per-stage stats and exact surviving triangle counts.
TEST(ClusterCullTest, MultiMeshSceneRejectsFrustumBackfaceSubpixelAndPreservesDoubleSided)
{
    ValidationRHIScope rhi{};
    if (!rhi.initialize(rhi::kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }

    ClusterCullGpuHarness harness{};
    ASSERT_TRUE(harness.init());

    gp::Vector<rendercore::Meshlet> meshlets{};
    gp::Vector<rendercore::MeshletBounds> meshletBounds{};

    // Mesh 0 (9 clusters, placed at z = -10):
    //   [0, 1] Front-facing visible clusters (50, 60 tris) -> VISIBLE.
    meshlets.pushBack(makeMeshlet(50u, 0u));
    meshletBounds.pushBack(makeMeshletBounds(-1.0f, 0.0f, 0.0f, 0.5f, 0.0f, 0.0f, 1.0f, 0.2f));
    meshlets.pushBack(makeMeshlet(60u, 0u));
    meshletBounds.pushBack(makeMeshletBounds(1.0f, 0.0f, 0.0f, 0.5f, 0.0f, 0.0f, 1.0f, 0.2f));

    //   [2, 3] Outside frustum (x = +/-30 at z = -10, frustum half-width is 10) -> FRUSTUM CULLED.
    meshlets.pushBack(makeMeshlet(40u, 0u));
    meshletBounds.pushBack(makeMeshletBounds(-30.0f, 0.0f, 0.0f, 0.5f, 0.0f, 0.0f, 1.0f, 0.2f));
    meshlets.pushBack(makeMeshlet(40u, 0u));
    meshletBounds.pushBack(makeMeshletBounds(30.0f, 0.0f, 0.0f, 0.5f, 0.0f, 0.0f, 1.0f, 0.2f));

    //   [4, 5] Backfacing normal cones (coneAxis = (0, 0, -1), pointing away from camera at origin) -> CONE CULLED.
    meshlets.pushBack(makeMeshlet(35u, 0u));
    meshletBounds.pushBack(makeMeshletBounds(0.0f, 1.0f, 0.0f, 0.4f, 0.0f, 0.0f, -1.0f, 0.2f));
    meshlets.pushBack(makeMeshlet(35u, 0u));
    meshletBounds.pushBack(makeMeshletBounds(0.0f, -1.0f, 0.0f, 0.4f, 0.0f, 0.0f, -1.0f, 0.2f));

    //   [6] Backfacing cone BUT marked `DoubleSided` (77 tris) -> MUST SURVIVE!
    meshlets.pushBack(
        makeMeshlet(77u, 0u, rendercore::MeshletFlags::LeafCluster | rendercore::MeshletFlags::DoubleSided)
    );
    meshletBounds.pushBack(makeMeshletBounds(0.0f, 0.0f, 0.0f, 0.5f, 0.0f, 0.0f, -1.0f, 0.2f));

    //   [7, 8] Tiny subpixel clusters placed strictly between pixel centers -> SUBPIXEL CULLED.
    //   At 1280x720, z = -10, ndc = x / 10, uv = ndc * 0.5 + 0.5, px = uv * 1280.
    //   For pixel center at 640.5 -> uv = 640.5 / 1280; between 640.5 and 641.5 -> px = 641.0 -> uv = 641 / 1280
    //   -> ndc = (641 / 640) - 1 = 1/640 -> x = 10 / 640 = 0.015625. Radius 0.0005 gives width ~0.064 px < 0.5 px!
    meshlets.pushBack(makeMeshlet(20u, 0u));
    meshletBounds.pushBack(makeMeshletBounds(0.015625f, 0.0f, 0.0f, 0.0005f, 0.0f, 0.0f, 1.0f, 0.2f));
    meshlets.pushBack(makeMeshlet(20u, 0u));
    meshletBounds.pushBack(makeMeshletBounds(-0.015625f, 0.0f, 0.0f, 0.0005f, 0.0f, 0.0f, 1.0f, 0.2f));

    // Mesh 1 (3 visible clusters, 30 + 40 + 50 = 120 tris).
    for (gp::UInt32 m = 0u; m < 3u; ++m)
    {
        meshlets.pushBack(makeMeshlet(static_cast<gp::UInt8>(30u + m * 10u), 1u));
        meshletBounds.pushBack(
            makeMeshletBounds(-1.0f + static_cast<gp::Float32>(m), 0.0f, 0.0f, 0.5f, 0.0f, 0.0f, 1.0f, 0.2f)
        );
    }

    // Two instances (large bounding spheres so both survive InstanceCull and reach ClusterCull).
    const gp::Vector<gp::Float32> instanceBounds = {
        0.0f, 0.0f, -10.0f, 35.0f,   // Instance 0 (Mesh 0)
        0.0f, 2.0f, -14.0f, 4.0f     // Instance 1 (Mesh 1)
    };
    GpuSceneInstanceData d0{};
    d0.indexCount = 900u;
    d0.materialIndex = 3u;
    d0.meshletRange[0] = 0u;
    d0.meshletRange[1] = 9u;

    GpuSceneInstanceData d1{};
    d1.indexCount = 360u;
    d1.materialIndex = 7u;
    d1.meshletRange[0] = 9u;
    d1.meshletRange[1] = 3u;

    const gp::Vector<GpuSceneInstanceData> instanceData = { d0, d1 };
    const gp::Vector<rendercore::PackedTransform3x4> transforms = { makeTranslationTransform(0.0f, 0.0f, -10.0f),
                                                                    makeTranslationTransform(0.0f, 2.0f, -14.0f) };

    const ClusterCullFlags flags =
        ClusterCullFlags::Frustum | ClusterCullFlags::NormalCone | ClusterCullFlags::Subpixel;
    ClusterCullGpuHarness::RunResult result{};
    ASSERT_TRUE(harness.runTwoLevel(
        instanceBounds, instanceData, transforms, meshlets, meshletBounds, 0.0f, 0.0f, 0u, 0u, flags, false, result
    ));

    constexpr gp::UInt32 kExpectedVisibleTriangles = 50u + 60u + 77u + 30u + 40u + 50u;
    EXPECT_EQ(result.finalStats.expandedClusters, 12u);
    EXPECT_EQ(result.finalStats.frustumCulled, 2u);
    EXPECT_EQ(result.finalStats.coneCulled, 2u);
    EXPECT_EQ(result.finalStats.subpixelCulled, 2u);
    EXPECT_EQ(result.finalStats.hzbCulled, 0u);
    EXPECT_EQ(result.finalStats.visibleClusters, 6u);
    EXPECT_EQ(result.finalStats.visibleTriangles, kExpectedVisibleTriangles);
    EXPECT_EQ(result.totalVisibleClusters, 6u);

    gp::UInt32 emittedTris = 0u;
    for (const rhi::command::DrawIndirectParameters& args: result.indirectArgs)
    {
        emittedTris += args.vertexCountPerInstance / 3u;
    }
    EXPECT_EQ(emittedTris, kExpectedVisibleTriangles);
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u);
}

/// @brief Two-Pass Hi-Z cluster disocclusion test: verifies both Pass-1-occluded clusters AND Pass-2-disoccluded
///        instances are recovered in `ClusterCullPass2` when the occluder shifts on a camera strafe.
TEST(ClusterCullTest, TwoPassHiZDisoccludesPass1OccludedClustersOnCameraStrafe)
{
    ValidationRHIScope rhi{};
    if (!rhi.initialize(rhi::kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }

    ClusterCullGpuHarness harness{};
    ASSERT_TRUE(harness.init());

    // Prev HZB: occluder (depth 0.85) covers x < 36 (NDC x < +0.125).
    // Curr HZB (after camera strafe): occluder shifted to x < 12 (NDC x < -0.625).
    // Camera at (0,0,0) looking along -Z, z = -10 => NDC x = worldX / 10.
    //   Cluster 0 (Inst 0): worldX = +5.0 -> NDC +0.50 (unoccluded in Pass 1) -> VISIBLE P1 (44 tris).
    //   Cluster 1 (Inst 0): worldX = -2.0 -> NDC -0.20 (occluded in P1, disoccluded in P2) -> DISOCCLUDED P2 (55 tris).
    //   Cluster 2 (Inst 0): worldX = -8.5 -> NDC -0.85 (occluded in P1 AND still occluded in P2) -> STAYS CULLED (66
    //   tris). Cluster 3 (Inst 1): worldX = -3.0 -> NDC -0.30 (Inst 1 occluded at instance level in P1, disoccluded in
    //                       InstanceCullPass2, expanded in ClusterCullPass2) -> DISOCCLUDED P2 (88 tris).
    gp::Vector<rendercore::Meshlet> meshlets = {
        makeMeshlet(44u, 0u), makeMeshlet(55u, 0u), makeMeshlet(66u, 0u), makeMeshlet(88u, 1u)
    };
    gp::Vector<rendercore::MeshletBounds> meshletBounds = {
        makeMeshletBounds(5.0f, 0.0f, 0.0f, 0.4f, 0.0f, 0.0f, 1.0f, 0.2f),
        makeMeshletBounds(-2.0f, 0.0f, 0.0f, 0.4f, 0.0f, 0.0f, 1.0f, 0.2f),
        makeMeshletBounds(-8.5f, 0.0f, 0.0f, 0.4f, 0.0f, 0.0f, 1.0f, 0.2f),
        makeMeshletBounds(0.0f, 0.0f, 0.0f, 0.4f, 0.0f, 0.0f, 1.0f, 0.2f)
    };

    // Instance 0 spans right side (+5.0) so InstanceCull P1 keeps it visible (minOccludingDepth = 0.0 on right).
    // Instance 1 is tightly bounded at (-3.0, 0, -10) so InstanceCull P1 occludes it and InstanceCullPass2 disoccludes
    // it.
    const gp::Vector<gp::Float32> instanceBounds = { 0.0f, 0.0f, -10.0f, 9.0f, -3.0f, 0.0f, -10.0f, 0.4f };

    GpuSceneInstanceData d0{};
    d0.indexCount = 495u;
    d0.materialIndex = 1u;
    d0.meshletRange[0] = 0u;
    d0.meshletRange[1] = 3u;

    GpuSceneInstanceData d1{};
    d1.indexCount = 264u;
    d1.materialIndex = 2u;
    d1.meshletRange[0] = 3u;
    d1.meshletRange[1] = 1u;

    const gp::Vector<GpuSceneInstanceData> instanceData = { d0, d1 };
    const gp::Vector<rendercore::PackedTransform3x4> transforms = { makeTranslationTransform(0.0f, 0.0f, -10.0f),
                                                                    makeTranslationTransform(-3.0f, 0.0f, -10.0f) };

    ClusterCullGpuHarness::RunResult result{};
    ASSERT_TRUE(harness.runTwoLevel(
        instanceBounds,
        instanceData,
        transforms,
        meshlets,
        meshletBounds,
        0.0f,
        0.0f,
        36u,
        12u,
        ClusterCullFlags::All,
        true,
        result
    ));

    // Pass 1: Cluster 0 visible; Clusters 1 & 2 queued as Pass-1-occluded.
    EXPECT_EQ(result.pass1VisibleClusters, 1u);
    EXPECT_EQ(result.pass1OccludedClusters, 2u);

    // Pass 2: Cluster 1 (Pass-1-occluded) + Cluster 3 (Pass-2-disoccluded instance) both recovered; Cluster 2 stays
    // culled.
    EXPECT_EQ(result.pass2DisoccludedClusters, 2u);
    EXPECT_EQ(result.totalVisibleClusters, 3u);
    EXPECT_EQ(result.finalStats.disoccludedClusters, 2u);
    EXPECT_EQ(result.finalStats.visibleClusters, 3u);
    EXPECT_EQ(result.finalStats.visibleTriangles, 44u + 55u + 88u);

    gp::UInt32 emittedTris = 0u;
    for (const rhi::command::DrawIndirectParameters& args: result.indirectArgs)
    {
        emittedTris += args.vertexCountPerInstance / 3u;
    }
    EXPECT_EQ(emittedTris, 44u + 55u + 88u);
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u);
}

}   // namespace gp::renderer::tests
