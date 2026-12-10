// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "lighting/Restir.hpp"
#include "../support/RendererTestRHI.hpp"
#include "../support/TestShaderCompiler.hpp"
#include "commands/CommandListImmediate.hpp"
#include "device/DynamicRHI.hpp"
#include "device/RHIGlobals.hpp"
#include "geometry/MeshLayout.hpp"
#include "geometry/VertexPacking.hpp"
#include "geometry/VertexStreams.hpp"
#include "lighting/LightTree.hpp"
#include "maths/matrix/Matrix3x4.hpp"
#include "memory/Memory.hpp"
#include "pathtracing/PathTracer.hpp"
#include "pipeline/ComputePipelineState.hpp"   // IWYU pragma: keep
#include "resources/Buffer.hpp"                // IWYU pragma: keep
#include "resources/BufferCreateDesc.hpp"
#include "resources/GpuResourceManager.hpp"
#include "resources/MaterialDesc.hpp"
#include "resources/MeshUploadDesc.hpp"
#include "scene/GpuLight.hpp"
#include "scene/GpuScene.hpp"
#include "scene/RayTracingSceneManager.hpp"
#include "scene/RenderScene.hpp"
#include <cmath>
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

[[nodiscard]] MeshHandle createRestirQuadMesh(
    GpuResourceManager& resources,
    const math::Vector3<Float32>& p0,
    const math::Vector3<Float32>& p1,
    const math::Vector3<Float32>& p2,
    const math::Vector3<Float32>& p3,
    const math::Vector3<Float32>& normal,
    const math::Vector3<Float32>& tangent
) noexcept
{
    const rendercore::VertexPosition positions[4] = { p0, p1, p2, p3 };
    const rendercore::VertexTangentFrame tf = rendercore::packTangentFrame(normal, tangent, 1.0f);
    const rendercore::VertexTangentFrame tangentFrames[4] = { tf, tf, tf, tf };
    const rendercore::UVScaleBias uvSb{ 1.0f, 1.0f, 0.0f, 0.0f };
    const rendercore::VertexUV uvs[4] = {
        rendercore::packUV({ 0.0f, 0.0f }, uvSb),
        rendercore::packUV({ 1.0f, 0.0f }, uvSb),
        rendercore::packUV({ 1.0f, 1.0f }, uvSb),
        rendercore::packUV({ 0.0f, 1.0f }, uvSb),
    };
    const UInt32 indices[6] = { 0u, 1u, 2u, 0u, 2u, 3u };

    rendercore::MeshLayoutHeader layout{};
    layout.vertexCount = 4u;
    layout.indexCount = 6u;
    layout.lodCount = 1u;
    layout.sectionCount = 1u;
    layout.indexFormat = rendercore::IndexFormat::UInt32;
    layout.streams = rendercore::VertexStreamMask::Position | rendercore::VertexStreamMask::TangentFrame |
                     rendercore::VertexStreamMask::UV0;
    layout.bounds.center = { 0.0f, 1.0f, 1.0f };
    layout.bounds.extent = { 2.0f, 2.0f, 2.0f };
    layout.bounds.sphereRadius = 3.5f;

    rendercore::MeshLod lod{};
    lod.firstIndex = 0u;
    lod.indexCount = 6u;
    lod.firstVertex = 0u;
    lod.vertexCount = 4u;
    lod.firstSection = 0u;
    lod.sectionCount = 1u;

    rendercore::MeshSection sec{};
    sec.firstIndex = 0u;
    sec.indexCount = 6u;
    sec.materialSlot = 0u;
    sec.uv0ScaleBias = uvSb;

    MeshUploadDesc upload{};
    upload.layout = layout;
    upload.lods = gp::ConstVectorView<rendercore::MeshLod>(&lod, 1u);
    upload.sections = gp::ConstVectorView<rendercore::MeshSection>(&sec, 1u);
    upload.vertexStreams[static_cast<UInt32>(rendercore::VertexStream::Position)] =
        gp::ConstVectorView<UInt8>(reinterpret_cast<const UInt8*>(positions), sizeof(positions));
    upload.vertexStreams[static_cast<UInt32>(rendercore::VertexStream::TangentFrame)] =
        gp::ConstVectorView<UInt8>(reinterpret_cast<const UInt8*>(tangentFrames), sizeof(tangentFrames));
    upload.vertexStreams[static_cast<UInt32>(rendercore::VertexStream::UV0)] =
        gp::ConstVectorView<UInt8>(reinterpret_cast<const UInt8*>(uvs), sizeof(uvs));
    upload.indices = gp::ConstVectorView<UInt8>(reinterpret_cast<const UInt8*>(indices), sizeof(indices));
    return resources.createMesh(upload);
}

[[nodiscard]] MaterialHandle createRestirDiffuseMaterial(
    GpuResourceManager& resources, const Float32 r, const Float32 g, const Float32 b
) noexcept
{
    MaterialDesc desc{};
    desc.baseColorFactor[0] = r;
    desc.baseColorFactor[1] = g;
    desc.baseColorFactor[2] = b;
    desc.baseColorFactor[3] = 1.0f;
    desc.metallicFactor = 0.0f;
    desc.roughnessFactor = 0.9f;
    return resources.createMaterial(desc);
}

}   // namespace

TEST(RestirTest, ReStirDiReducesVarianceOver1SppUnderComplexManyLightSceneOnVulkan)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }
    if (!rhi::getRHIGlobals().rayTracing.supported || !rhi::getRHIGlobals().rayTracing.supportsInlineRayTracing)
    {
        GTEST_SKIP() << "Vulkan hardware ray tracing / VK_KHR_ray_query unavailable on this GPU.";
    }

    rhi::DynamicRHI* const rhi = rhi::getDynamicRHI();
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();

    GpuResourceManager resources{};
    RenderScene renderScene{};
    GpuScene gpuScene{};
    ASSERT_TRUE(gpuScene.initialize());
    RayTracingSceneManager rtScene{};
    LightTreeManager lightTree{};

    const MaterialHandle floorMat = createRestirDiffuseMaterial(resources, 0.85f, 0.85f, 0.85f);
    const MaterialHandle blockerMat = createRestirDiffuseMaterial(resources, 0.30f, 0.30f, 0.30f);

    const auto addQuad = [&](const MeshHandle mesh, const MaterialHandle mat)
    {
        RenderInstanceDesc d{};
        d.mesh = mesh;
        d.materials = gp::ConstVectorView<MaterialHandle>(&mat, 1u);
        d.worldFromLocal = math::Matrix3x4F::identity();
        ASSERT_TRUE(renderScene.addInstance(d).isValid());
    };

    // Floor receiver + overhead occluder covering the bottom-right quadrant (x in [0.35, 0.95], z in [1.25, 1.85]).
    addQuad(
        createRestirQuadMesh(
            resources, { -2, 0, -1 }, { 2, 0, -1 }, { 2, 0, 3 }, { -2, 0, 3 }, { 0, 1, 0 }, { 1, 0, 0 }
        ),
        floorMat
    );
    addQuad(
        createRestirQuadMesh(
            resources,
            { 0.30f, 0.6f, 1.20f },
            { 1.00f, 0.6f, 1.20f },
            { 1.00f, 0.6f, 1.90f },
            { 0.30f, 0.6f, 1.90f },
            { 0, 1, 0 },
            { 1, 0, 0 }
        ),
        blockerMat
    );

    // Complex 256-light rig: 250 dim scattered lights + 6 bright overhead key lights (massive variance at 1 spp).
    for (UInt32 i = 0u; i < 250u; ++i)
    {
        const Float32 angle = static_cast<Float32>(i) * 0.6180339f * 6.2831853f;
        const Float32 r = 2.5f + 2.0f * static_cast<Float32>(i % 5u);
        GpuLight l{};
        l.type = GpuLightType::Point;
        l.position[0] = std::cos(angle) * r;
        l.position[1] = 0.35f + 0.1f * static_cast<Float32>(i % 4u);
        l.position[2] = 1.0f + std::sin(angle) * r;
        l.range = 12.0f;
        l.color[0] = 0.25f;
        l.color[1] = 0.22f;
        l.color[2] = 0.20f;
        static_cast<void>(renderScene.addLight(l));
    }
    for (UInt32 i = 0u; i < 6u; ++i)
    {
        GpuLight key{};
        key.type = GpuLightType::Point;
        key.position[0] = -0.35f + 0.14f * static_cast<Float32>(i);
        key.position[1] = 1.60f;
        key.position[2] = 0.85f + 0.08f * static_cast<Float32>(i % 3u);
        key.range = 8.0f;
        key.color[0] = 12.0f;
        key.color[1] = 11.5f;
        key.color[2] = 11.0f;
        static_cast<void>(renderScene.addLight(key));
    }

    gpuScene.sync(renderScene, resources);
    ASSERT_TRUE(rtScene.syncFromScene(renderScene, gpuScene, resources, cmdList));
    lightTree.addAnalyticLightsFromScene(renderScene);
    ASSERT_TRUE(lightTree.build());
    ASSERT_TRUE(lightTree.syncToGpu(cmdList));

    constexpr UInt32 kW = 16u;
    constexpr UInt32 kH = 16u;
    constexpr UInt32 kPixelCount = kW * kH;

    gp::Vector<RestirSurface> currSurfaces(kPixelCount);
    for (UInt32 y = 0u; y < kH; ++y)
    {
        for (UInt32 x = 0u; x < kW; ++x)
        {
            RestirSurface& s = currSurfaces[y * kW + x];
            s.worldPosition[0] = -0.75f + 1.50f * (static_cast<Float32>(x) / static_cast<Float32>(kW - 1u));
            s.worldPosition[1] = 0.002f;
            s.worldPosition[2] = 0.25f + 1.50f * (static_cast<Float32>(y) / static_cast<Float32>(kH - 1u));
            s.linearDepth = 2.0f + s.worldPosition[2];
            s.worldNormal[0] = 0.0f;
            s.worldNormal[1] = 1.0f;
            s.worldNormal[2] = 0.0f;
            s.roughness = 0.90f;
            s.albedo[0] = 0.85f;
            s.albedo[1] = 0.85f;
            s.albedo[2] = 0.85f;
            s.metallic = 0.0f;
            s.motionVector[0] = 0.0f;
            s.motionVector[1] = 0.0f;
            s.valid = 1u;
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
        makeBuf("RestirDiCurrSurf", kPixelCount * sizeof(RestirSurface), sizeof(RestirSurface), false);
    const rhi::resource::BufferRef prevSurfBuf =
        makeBuf("RestirDiPrevSurf", kPixelCount * sizeof(RestirSurface), sizeof(RestirSurface), false);
    const rhi::resource::BufferRef resBufA =
        makeBuf("RestirDiResA", kPixelCount * sizeof(DiReservoir), sizeof(DiReservoir), true);
    const rhi::resource::BufferRef resBufB =
        makeBuf("RestirDiResB", kPixelCount * sizeof(DiReservoir), sizeof(DiReservoir), true);
    const rhi::resource::BufferRef outRadBuf = makeBuf("RestirDiOutRad", kPixelCount * 16u, 16u, true);

    const auto uploadSurfaces = [&](rhi::resource::Buffer* dst, const gp::Vector<RestirSurface>& data)
    {
        void* p = cmdList.lockBuffer(
            dst, 0u, data.size() * sizeof(RestirSurface), rhi::resource::ResourceLockMode::WriteOnly
        );
        gp::memory::copyMemory(p, data.data(), data.size() * sizeof(RestirSurface));
        cmdList.unlockBuffer(dst);
    };
    uploadSurfaces(currSurfBuf.get(), currSurfaces);
    uploadSurfaces(prevSurfBuf.get(), currSurfaces);

    // Zero-init reservoirs.
    {
        gp::Vector<DiReservoir> empty(kPixelCount);
        void* pA = cmdList.lockBuffer(
            resBufA.get(), 0u, kPixelCount * sizeof(DiReservoir), rhi::resource::ResourceLockMode::WriteOnly
        );
        gp::memory::copyMemory(pA, empty.data(), kPixelCount * sizeof(DiReservoir));
        cmdList.unlockBuffer(resBufA.get());
        void* pB = cmdList.lockBuffer(
            resBufB.get(), 0u, kPixelCount * sizeof(DiReservoir), rhi::resource::ResourceLockMode::WriteOnly
        );
        gp::memory::copyMemory(pB, empty.data(), kPixelCount * sizeof(DiReservoir));
        cmdList.unlockBuffer(resBufB.get());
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
    const rhi::view::ShaderResourceViewRef lightSrv =
        makeSrv(lightTree.getAnalyticLightsBuffer(), sizeof(GpuLight), 256u);
    const rhi::view::ShaderResourceViewRef emissiveSrv =
        makeSrv(lightTree.getEmissiveTrianglesBuffer(), sizeof(EmissiveTriangle), 1u);
    const rhi::view::ShaderResourceViewRef aliasSrv =
        makeSrv(lightTree.getAliasTableBuffer(), sizeof(LightAliasEntry), lightTree.getHeader().totalEmitterCount);
    const rhi::view::ShaderResourceViewRef resASrv = makeSrv(resBufA.get(), sizeof(DiReservoir), kPixelCount);
    const rhi::view::ShaderResourceViewRef resBSrv = makeSrv(resBufB.get(), sizeof(DiReservoir), kPixelCount);
    const rhi::view::UnorderedAccessViewRef resAUav = makeUav(resBufA.get(), sizeof(DiReservoir), kPixelCount);
    const rhi::view::UnorderedAccessViewRef resBUav = makeUav(resBufB.get(), sizeof(DiReservoir), kPixelCount);
    const rhi::view::UnorderedAccessViewRef outRadUav = makeUav(outRadBuf.get(), 16u, kPixelCount);

    // Transition resBufA to SRVCompute so it starts as the read-only history buffer.
    cmdList.transition(
        rhi::sync::TransitionInfo(
            resBufA.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::SRVCompute
        )
    );

    const rhi::shader::ShaderHash hash{};
    const rhi::shader::ComputeShaderRef diInitCS = rhi->createComputeShader(
        compileTestShader(
            "lighting/restir/RestirDi.hlsl",
            "mainDiInitialTemporalCS",
            rhi::shader::ShaderFrequency::Compute,
            shaderc::ShaderModel::SM_6_6
        ),
        hash
    );
    const rhi::shader::ComputeShaderRef diSpatialCS = rhi->createComputeShader(
        compileTestShader(
            "lighting/restir/RestirDi.hlsl",
            "mainDiSpatialResolveCS",
            rhi::shader::ShaderFrequency::Compute,
            shaderc::ShaderModel::SM_6_6
        ),
        hash
    );
    ASSERT_TRUE(diInitCS.isValid());
    ASSERT_TRUE(diSpatialCS.isValid());
    const rhi::pipeline::ComputePipelineStateRef diInitPSO = rhi->createComputePipelineState(diInitCS.get());
    const rhi::pipeline::ComputePipelineStateRef diSpatialPSO = rhi->createComputePipelineState(diSpatialCS.get());
    ASSERT_TRUE(diInitPSO.isValid());
    ASSERT_TRUE(diSpatialPSO.isValid());

    const auto runDiFrame = [&](const UInt32 frameIdx,
                                const UInt32 initialCandidates,
                                const UInt32 spatialNeighbors,
                                const RestirFlags flags,
                                const bool hasPrev,
                                Float32 outRgba[kPixelCount][4])
    {
        RestirParams params{};
        params.poolBda = capturePathTracerGeometryBda(resources.getGeometryPool());
        params.cameraPosition[0] = 0.0f;
        params.cameraPosition[1] = 1.5f;
        params.cameraPosition[2] = -2.0f;
        params.width = kW;
        params.height = kH;
        params.frameIndex = frameIdx;
        params.tlasIndex = rtScene.getTlasBindlessIndex();
        params.emitterCount = lightTree.getHeader().totalEmitterCount;
        params.initialCandidateCount = initialCandidates;
        params.spatialNeighborCount = spatialNeighbors;
        params.spatialRadius = 4.0f;
        params.maxTemporalM = 20.0f;
        params.depthThreshold = 0.10f;
        params.normalThreshold = 0.9063f;
        params.flags = static_cast<UInt32>(flags);
        params.hasPreviousFrame = hasPrev ? 1u : 0u;

        // Pass 0: Initial RIS + Temporal Reuse (reads resBufA, writes resBufB).
        cmdList.setComputePipelineState(diInitPSO.get());
        {
            rhi::shader::BatchedShaderParameters& b = cmdList.getScratchShaderParameters();
            b.setShaderParameter(0u, 0u, sizeof(params), &params);
            b.setShaderResourceViewParameter(1u, currSurfSrv.get());
            b.setShaderResourceViewParameter(2u, prevSurfSrv.get());
            b.setShaderResourceViewParameter(3u, lightSrv.get());
            b.setShaderResourceViewParameter(4u, emissiveSrv.get());
            b.setShaderResourceViewParameter(5u, aliasSrv.get());
            b.setShaderResourceViewParameter(6u, resASrv.get());
            b.setUAVParameter(7u, resBUav.get());
            b.setUAVParameter(8u, outRadUav.get());
            cmdList.setBatchedShaderParameters(diInitCS.get(), b);
            cmdList.dispatchComputeShader(kW / 8u, kH / 8u, 1u);
        }

        // Barrier: resBufB UAV -> SRV, resBufA SRV -> UAV.
        cmdList.transition(
            rhi::sync::TransitionInfo(
                resBufB.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::SRVCompute
            )
        );
        cmdList.transition(
            rhi::sync::TransitionInfo(
                resBufA.get(), rhi::sync::ResourceAccess::SRVCompute, rhi::sync::ResourceAccess::UAVCompute
            )
        );

        // Pass 1: Spatial Reuse + Final Shadow-Ray Shading (reads resBufB, writes resBufA + outRadBuf).
        cmdList.setComputePipelineState(diSpatialPSO.get());
        {
            rhi::shader::BatchedShaderParameters& b = cmdList.getScratchShaderParameters();
            b.setShaderParameter(0u, 0u, sizeof(params), &params);
            b.setShaderResourceViewParameter(1u, currSurfSrv.get());
            b.setShaderResourceViewParameter(2u, prevSurfSrv.get());
            b.setShaderResourceViewParameter(3u, lightSrv.get());
            b.setShaderResourceViewParameter(4u, emissiveSrv.get());
            b.setShaderResourceViewParameter(5u, aliasSrv.get());
            b.setShaderResourceViewParameter(6u, resBSrv.get());
            b.setUAVParameter(7u, resAUav.get());
            b.setUAVParameter(8u, outRadUav.get());
            cmdList.setBatchedShaderParameters(diSpatialCS.get(), b);
            cmdList.dispatchComputeShader(kW / 8u, kH / 8u, 1u);
        }

        // Prepare resBufA as SRV for next frame's temporal history, resBufB back to UAV, and copy outRadBuf.
        cmdList.transition(
            rhi::sync::TransitionInfo(
                resBufA.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::SRVCompute
            )
        );
        cmdList.transition(
            rhi::sync::TransitionInfo(
                resBufB.get(), rhi::sync::ResourceAccess::SRVCompute, rhi::sync::ResourceAccess::UAVCompute
            )
        );
        cmdList.transition(
            rhi::sync::TransitionInfo(
                outRadBuf.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc
            )
        );
        cmdList.immediateFlush(rhi::command::ImmediateFlushType::FlushRHIThreadFlushResources);

        void* ptr =
            cmdList.lockBuffer(outRadBuf.get(), 0u, kPixelCount * 16u, rhi::resource::ResourceLockMode::ReadOnly);
        ASSERT_NE(ptr, nullptr);
        gp::memory::copyMemory(outRgba, ptr, kPixelCount * 16u);
        cmdList.unlockBuffer(outRadBuf.get());

        cmdList.transition(
            rhi::sync::TransitionInfo(
                outRadBuf.get(), rhi::sync::ResourceAccess::CopySrc, rhi::sync::ResourceAccess::UAVCompute
            )
        );
    };

    // Extract the unoccluded 8x8 lit patch (x in 0..7, y in 0..7) for variance comparison.
    const auto extractLitPatch = [](const Float32 full[kPixelCount][4], Float32 patch[64][4])
    {
        for (UInt32 y = 0u; y < 8u; ++y)
        {
            for (UInt32 x = 0u; x < 8u; ++x)
            {
                gp::memory::copyMemory(patch[y * 8u + x], full[y * kW + x], 16u);
            }
        }
    };

    // 1. Baseline: Naive 1-spp direct lighting (1 LightTree sample, no temporal/spatial reuse).
    Float32 naive1Spp[kPixelCount][4]{};
    runDiFrame(0u, 1u, 0u, RestirFlags::EnableVisibilityReuse, false, naive1Spp);
    Float32 naivePatch[64][4]{};
    extractLitPatch(naive1Spp, naivePatch);
    Float32 naiveMean = 0.0f;
    Float32 naiveVar = 0.0f;
    computeRadianceLuminanceStats(naivePatch, 64u, naiveMean, naiveVar);

    // 2. ReSTIR DI: 32 initial candidates + 4 frames of temporal reuse + 6-neighbor spatial reuse.
    Float32 restirDi[kPixelCount][4]{};
    for (UInt32 f = 0u; f < 4u; ++f)
    {
        runDiFrame(10u + f, 32u, 6u, RestirFlags::Default, f > 0u, restirDi);
    }
    Float32 restirPatch[64][4]{};
    extractLitPatch(restirDi, restirPatch);
    Float32 restirMean = 0.0f;
    Float32 restirVar = 0.0f;
    computeRadianceLuminanceStats(restirPatch, 64u, restirMean, restirVar);

    // ReSTIR DI must converge to strong positive radiance and dramatically cut variance vs naive 1-spp!
    EXPECT_GT(restirMean, 0.2f);
    EXPECT_GT(naiveVar, 0.0f);
    EXPECT_LT(restirVar, naiveVar * 0.25f) << "naiveVar=" << naiveVar << ", restirVar=" << restirVar;

    // Shadowed pixel directly under the occluder (x = 13, y = 13 -> world ~(0.55, 0, 1.55)) must stay dark!
    const UInt32 shadowIdx = 13u * kW + 13u;
    const Float32 shadowLum =
        0.2126f * restirDi[shadowIdx][0] + 0.7152f * restirDi[shadowIdx][1] + 0.0722f * restirDi[shadowIdx][2];
    EXPECT_LT(shadowLum, restirMean * 0.35f);

    // 3. Disocclusion rejection test: rotate normal to -Z (facing camera, away from key lights at z >= 0.85)
    //    and jump depth on pixel (2, 2) with a motion vector pointing to bright neighbor (3, 3).
    currSurfaces[2u * kW + 2u].linearDepth = 12.0f;
    currSurfaces[2u * kW + 2u].worldNormal[0] = 0.0f;
    currSurfaces[2u * kW + 2u].worldNormal[1] = 0.0f;
    currSurfaces[2u * kW + 2u].worldNormal[2] = -1.0f;
    currSurfaces[2u * kW + 2u].motionVector[0] = 1.0f / static_cast<Float32>(kW);
    currSurfaces[2u * kW + 2u].motionVector[1] = 1.0f / static_cast<Float32>(kH);
    uploadSurfaces(currSurfBuf.get(), currSurfaces);

    Float32 disoccOut[kPixelCount][4]{};
    runDiFrame(15u, 32u, 6u, RestirFlags::Default, true, disoccOut);
    // Disoccluded pixel must reject bright temporal/spatial history (zero ghosting!).
    const Float32 disoccLum = 0.2126f * disoccOut[2u * kW + 2u][0] + 0.7152f * disoccOut[2u * kW + 2u][1] +
                              0.0722f * disoccOut[2u * kW + 2u][2];
    EXPECT_LT(disoccLum, restirMean * 0.15f);

    lightTree.releaseGpuBuffers();
    rtScene.release();
    gpuScene.release();
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u);
}

TEST(RestirTest, ReStirGiConvergesIndirectColorBleedingWithLowerVarianceThan1SppOnVulkan)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }
    if (!rhi::getRHIGlobals().rayTracing.supported || !rhi::getRHIGlobals().rayTracing.supportsInlineRayTracing)
    {
        GTEST_SKIP() << "Vulkan hardware ray tracing / VK_KHR_ray_query unavailable on this GPU.";
    }

    rhi::DynamicRHI* const rhi = rhi::getDynamicRHI();
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();

    GpuResourceManager resources{};
    RenderScene renderScene{};
    GpuScene gpuScene{};
    ASSERT_TRUE(gpuScene.initialize());
    RayTracingSceneManager rtScene{};
    LightTreeManager lightTree{};

    // Cornell Box walls for indirect GI color bleeding.
    const MaterialHandle whiteMat = createRestirDiffuseMaterial(resources, 0.85f, 0.85f, 0.85f);
    const MaterialHandle redMat = createRestirDiffuseMaterial(resources, 0.92f, 0.04f, 0.04f);
    const MaterialHandle greenMat = createRestirDiffuseMaterial(resources, 0.04f, 0.92f, 0.04f);

    const auto addWall = [&](const MeshHandle mesh, const MaterialHandle mat)
    {
        RenderInstanceDesc d{};
        d.mesh = mesh;
        d.materials = gp::ConstVectorView<MaterialHandle>(&mat, 1u);
        d.worldFromLocal = math::Matrix3x4F::identity();
        ASSERT_TRUE(renderScene.addInstance(d).isValid());
    };

    addWall(
        createRestirQuadMesh(resources, { -1, 0, 0 }, { 1, 0, 0 }, { 1, 0, 2 }, { -1, 0, 2 }, { 0, 1, 0 }, { 1, 0, 0 }),
        whiteMat
    );
    addWall(
        createRestirQuadMesh(
            resources, { -1, 2, 0 }, { -1, 2, 2 }, { 1, 2, 2 }, { 1, 2, 0 }, { 0, -1, 0 }, { 1, 0, 0 }
        ),
        whiteMat
    );
    addWall(
        createRestirQuadMesh(
            resources, { -1, 0, 2 }, { 1, 0, 2 }, { 1, 2, 2 }, { -1, 2, 2 }, { 0, 0, -1 }, { 1, 0, 0 }
        ),
        whiteMat
    );
    addWall(
        createRestirQuadMesh(
            resources, { -1, 0, 0 }, { -1, 0, 2 }, { -1, 2, 2 }, { -1, 2, 0 }, { 1, 0, 0 }, { 0, 0, 1 }
        ),
        redMat
    );
    addWall(
        createRestirQuadMesh(resources, { 1, 0, 0 }, { 1, 2, 0 }, { 1, 2, 2 }, { 1, 0, 2 }, { -1, 0, 0 }, { 0, 0, 1 }),
        greenMat
    );

    GpuLight ceilingLight{};
    ceilingLight.type = GpuLightType::Point;
    ceilingLight.position[0] = 0.0f;
    ceilingLight.position[1] = 1.65f;
    ceilingLight.position[2] = 1.0f;
    ceilingLight.range = 6.0f;
    ceilingLight.color[0] = 20.0f;
    ceilingLight.color[1] = 20.0f;
    ceilingLight.color[2] = 20.0f;
    static_cast<void>(renderScene.addLight(ceilingLight));

    gpuScene.sync(renderScene, resources);
    ASSERT_TRUE(rtScene.syncFromScene(renderScene, gpuScene, resources, cmdList));
    lightTree.addAnalyticLightsFromScene(renderScene);
    ASSERT_TRUE(lightTree.build());
    ASSERT_TRUE(lightTree.syncToGpu(cmdList));

    const UInt32 instCount = gpuScene.getInstanceCount();
    const UInt32 matCount = gpuScene.getMaterialCount();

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

    const rhi::resource::BufferRef instBuf =
        makeBuf("RestirGiInst", instCount * sizeof(GpuSceneInstanceData), sizeof(GpuSceneInstanceData), false);
    const rhi::resource::BufferRef worldBuf = makeBuf(
        "RestirGiWorld",
        instCount * sizeof(rendercore::PackedTransform3x4),
        sizeof(rendercore::PackedTransform3x4),
        false
    );
    const rhi::resource::BufferRef matBuf =
        makeBuf("RestirGiMat", matCount * sizeof(GpuMaterial), sizeof(GpuMaterial), false);
    {
        gp::Vector<GpuSceneInstanceData> instMirror(instCount);
        gp::Vector<rendercore::PackedTransform3x4> xformMirror(instCount);
        for (UInt32 i = 0u; i < instCount; ++i)
        {
            instMirror[i] = gpuScene.getInstance(i).instanceData;
            xformMirror[i] = gpuScene.getInstance(i).worldFromLocal;
        }
        void* p0 = cmdList.lockBuffer(
            instBuf.get(), 0u, instCount * sizeof(GpuSceneInstanceData), rhi::resource::ResourceLockMode::WriteOnly
        );
        gp::memory::copyMemory(p0, instMirror.data(), instCount * sizeof(GpuSceneInstanceData));
        cmdList.unlockBuffer(instBuf.get());
        void* p1 = cmdList.lockBuffer(
            worldBuf.get(),
            0u,
            instCount * sizeof(rendercore::PackedTransform3x4),
            rhi::resource::ResourceLockMode::WriteOnly
        );
        gp::memory::copyMemory(p1, xformMirror.data(), instCount * sizeof(rendercore::PackedTransform3x4));
        cmdList.unlockBuffer(worldBuf.get());

        gp::Vector<GpuMaterial> matMirror(matCount);
        gpuScene.writeMaterialTable(matMirror.data());
        void* p2 = cmdList.lockBuffer(
            matBuf.get(), 0u, matCount * sizeof(GpuMaterial), rhi::resource::ResourceLockMode::WriteOnly
        );
        gp::memory::copyMemory(p2, matMirror.data(), matCount * sizeof(GpuMaterial));
        cmdList.unlockBuffer(matBuf.get());
    }

    constexpr UInt32 kW = 16u;
    constexpr UInt32 kH = 16u;
    constexpr UInt32 kPixelCount = kW * kH;

    // 16x16 white floor patch right beside the RED left wall (x in [-0.92, -0.72], z in [0.75, 1.25]).
    gp::Vector<RestirSurface> surfaces(kPixelCount);
    for (UInt32 y = 0u; y < kH; ++y)
    {
        for (UInt32 x = 0u; x < kW; ++x)
        {
            RestirSurface& s = surfaces[y * kW + x];
            s.worldPosition[0] = -0.92f + 0.20f * (static_cast<Float32>(x) / static_cast<Float32>(kW - 1u));
            s.worldPosition[1] = 0.002f;
            s.worldPosition[2] = 0.75f + 0.50f * (static_cast<Float32>(y) / static_cast<Float32>(kH - 1u));
            s.linearDepth = 2.0f + s.worldPosition[2];
            s.worldNormal[0] = 0.0f;
            s.worldNormal[1] = 1.0f;
            s.worldNormal[2] = 0.0f;
            s.roughness = 0.95f;
            s.albedo[0] = 0.85f;
            s.albedo[1] = 0.85f;
            s.albedo[2] = 0.85f;
            s.metallic = 0.0f;
            s.valid = 1u;
        }
    }

    const rhi::resource::BufferRef surfBuf =
        makeBuf("RestirGiSurf", kPixelCount * sizeof(RestirSurface), sizeof(RestirSurface), false);
    const rhi::resource::BufferRef giResA =
        makeBuf("RestirGiResA", kPixelCount * sizeof(GiReservoir), sizeof(GiReservoir), true);
    const rhi::resource::BufferRef giResB =
        makeBuf("RestirGiResB", kPixelCount * sizeof(GiReservoir), sizeof(GiReservoir), true);
    const rhi::resource::BufferRef outRadBuf = makeBuf("RestirGiOutRad", kPixelCount * 16u, 16u, true);

    {
        void* ps = cmdList.lockBuffer(
            surfBuf.get(), 0u, kPixelCount * sizeof(RestirSurface), rhi::resource::ResourceLockMode::WriteOnly
        );
        gp::memory::copyMemory(ps, surfaces.data(), kPixelCount * sizeof(RestirSurface));
        cmdList.unlockBuffer(surfBuf.get());

        gp::Vector<GiReservoir> empty(kPixelCount);
        void* pA = cmdList.lockBuffer(
            giResA.get(), 0u, kPixelCount * sizeof(GiReservoir), rhi::resource::ResourceLockMode::WriteOnly
        );
        gp::memory::copyMemory(pA, empty.data(), kPixelCount * sizeof(GiReservoir));
        cmdList.unlockBuffer(giResA.get());
        void* pB = cmdList.lockBuffer(
            giResB.get(), 0u, kPixelCount * sizeof(GiReservoir), rhi::resource::ResourceLockMode::WriteOnly
        );
        gp::memory::copyMemory(pB, empty.data(), kPixelCount * sizeof(GiReservoir));
        cmdList.unlockBuffer(giResB.get());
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
    const rhi::view::ShaderResourceViewRef instSrv = makeSrv(instBuf.get(), sizeof(GpuSceneInstanceData), instCount);
    const rhi::view::ShaderResourceViewRef worldSrv =
        makeSrv(worldBuf.get(), sizeof(rendercore::PackedTransform3x4), instCount);
    const rhi::view::ShaderResourceViewRef matSrv = makeSrv(matBuf.get(), sizeof(GpuMaterial), matCount);
    const rhi::view::ShaderResourceViewRef lightSrv =
        makeSrv(lightTree.getAnalyticLightsBuffer(), sizeof(GpuLight), 1u);
    const rhi::view::ShaderResourceViewRef emissiveSrv =
        makeSrv(lightTree.getEmissiveTrianglesBuffer(), sizeof(EmissiveTriangle), 1u);
    const rhi::view::ShaderResourceViewRef aliasSrv =
        makeSrv(lightTree.getAliasTableBuffer(), sizeof(LightAliasEntry), 1u);
    const rhi::view::ShaderResourceViewRef giASrv = makeSrv(giResA.get(), sizeof(GiReservoir), kPixelCount);
    const rhi::view::ShaderResourceViewRef giBSrv = makeSrv(giResB.get(), sizeof(GiReservoir), kPixelCount);
    const rhi::view::UnorderedAccessViewRef giAUav = makeUav(giResA.get(), sizeof(GiReservoir), kPixelCount);
    const rhi::view::UnorderedAccessViewRef giBUav = makeUav(giResB.get(), sizeof(GiReservoir), kPixelCount);
    const rhi::view::UnorderedAccessViewRef outRadUav = makeUav(outRadBuf.get(), 16u, kPixelCount);

    cmdList.transition(
        rhi::sync::TransitionInfo(
            giResA.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::SRVCompute
        )
    );

    const rhi::shader::ShaderHash hash{};
    const rhi::shader::ComputeShaderRef giInitCS = rhi->createComputeShader(
        compileTestShader(
            "lighting/restir/RestirGi.hlsl",
            "mainGiInitialTemporalCS",
            rhi::shader::ShaderFrequency::Compute,
            shaderc::ShaderModel::SM_6_6
        ),
        hash
    );
    const rhi::shader::ComputeShaderRef giSpatialCS = rhi->createComputeShader(
        compileTestShader(
            "lighting/restir/RestirGi.hlsl",
            "mainGiSpatialResolveCS",
            rhi::shader::ShaderFrequency::Compute,
            shaderc::ShaderModel::SM_6_6
        ),
        hash
    );
    ASSERT_TRUE(giInitCS.isValid());
    ASSERT_TRUE(giSpatialCS.isValid());
    const rhi::pipeline::ComputePipelineStateRef giInitPSO = rhi->createComputePipelineState(giInitCS.get());
    const rhi::pipeline::ComputePipelineStateRef giSpatialPSO = rhi->createComputePipelineState(giSpatialCS.get());
    ASSERT_TRUE(giInitPSO.isValid());
    ASSERT_TRUE(giSpatialPSO.isValid());

    const auto runGiFrame = [&](const UInt32 frameIdx,
                                const UInt32 spatialNeighbors,
                                const RestirFlags flags,
                                const bool hasPrev,
                                Float32 outRgba[kPixelCount][4])
    {
        RestirParams params{};
        params.poolBda = capturePathTracerGeometryBda(resources.getGeometryPool());
        params.cameraPosition[0] = 0.0f;
        params.cameraPosition[1] = 1.0f;
        params.cameraPosition[2] = -2.0f;
        params.width = kW;
        params.height = kH;
        params.frameIndex = frameIdx;
        params.tlasIndex = rtScene.getTlasBindlessIndex();
        params.emitterCount = lightTree.getHeader().totalEmitterCount;
        params.initialCandidateCount = 1u;
        params.spatialNeighborCount = spatialNeighbors;
        params.spatialRadius = 4.0f;
        params.maxTemporalM = 20.0f;
        params.depthThreshold = 0.15f;
        params.normalThreshold = 0.9063f;
        params.flags = static_cast<UInt32>(flags);
        params.hasPreviousFrame = hasPrev ? 1u : 0u;

        cmdList.setComputePipelineState(giInitPSO.get());
        {
            rhi::shader::BatchedShaderParameters& b = cmdList.getScratchShaderParameters();
            b.setShaderParameter(0u, 0u, sizeof(params), &params);
            b.setShaderResourceViewParameter(1u, surfSrv.get());
            b.setShaderResourceViewParameter(2u, surfSrv.get());
            b.setShaderResourceViewParameter(3u, instSrv.get());
            b.setShaderResourceViewParameter(4u, worldSrv.get());
            b.setShaderResourceViewParameter(5u, matSrv.get());
            b.setShaderResourceViewParameter(6u, lightSrv.get());
            b.setShaderResourceViewParameter(7u, emissiveSrv.get());
            b.setShaderResourceViewParameter(8u, aliasSrv.get());
            b.setShaderResourceViewParameter(9u, giASrv.get());
            b.setUAVParameter(10u, giBUav.get());
            b.setUAVParameter(11u, outRadUav.get());
            cmdList.setBatchedShaderParameters(giInitCS.get(), b);
            cmdList.dispatchComputeShader(kW / 8u, kH / 8u, 1u);
        }

        cmdList.transition(
            rhi::sync::TransitionInfo(
                giResB.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::SRVCompute
            )
        );
        cmdList.transition(
            rhi::sync::TransitionInfo(
                giResA.get(), rhi::sync::ResourceAccess::SRVCompute, rhi::sync::ResourceAccess::UAVCompute
            )
        );

        cmdList.setComputePipelineState(giSpatialPSO.get());
        {
            rhi::shader::BatchedShaderParameters& b = cmdList.getScratchShaderParameters();
            b.setShaderParameter(0u, 0u, sizeof(params), &params);
            b.setShaderResourceViewParameter(1u, surfSrv.get());
            b.setShaderResourceViewParameter(2u, surfSrv.get());
            b.setShaderResourceViewParameter(3u, instSrv.get());
            b.setShaderResourceViewParameter(4u, worldSrv.get());
            b.setShaderResourceViewParameter(5u, matSrv.get());
            b.setShaderResourceViewParameter(6u, lightSrv.get());
            b.setShaderResourceViewParameter(7u, emissiveSrv.get());
            b.setShaderResourceViewParameter(8u, aliasSrv.get());
            b.setShaderResourceViewParameter(9u, giBSrv.get());
            b.setUAVParameter(10u, giAUav.get());
            b.setUAVParameter(11u, outRadUav.get());
            cmdList.setBatchedShaderParameters(giSpatialCS.get(), b);
            cmdList.dispatchComputeShader(kW / 8u, kH / 8u, 1u);
        }

        cmdList.transition(
            rhi::sync::TransitionInfo(
                giResA.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::SRVCompute
            )
        );
        cmdList.transition(
            rhi::sync::TransitionInfo(
                giResB.get(), rhi::sync::ResourceAccess::SRVCompute, rhi::sync::ResourceAccess::UAVCompute
            )
        );
        cmdList.transition(
            rhi::sync::TransitionInfo(
                outRadBuf.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc
            )
        );
        cmdList.immediateFlush(rhi::command::ImmediateFlushType::FlushRHIThreadFlushResources);

        void* ptr =
            cmdList.lockBuffer(outRadBuf.get(), 0u, kPixelCount * 16u, rhi::resource::ResourceLockMode::ReadOnly);
        ASSERT_NE(ptr, nullptr);
        gp::memory::copyMemory(outRgba, ptr, kPixelCount * 16u);
        cmdList.unlockBuffer(outRadBuf.get());

        cmdList.transition(
            rhi::sync::TransitionInfo(
                outRadBuf.get(), rhi::sync::ResourceAccess::CopySrc, rhi::sync::ResourceAccess::UAVCompute
            )
        );
    };

    // 1. Naive 1-spp GI (no temporal or spatial reuse).
    Float32 naiveGi[kPixelCount][4]{};
    runGiFrame(0u, 0u, RestirFlags::EnableVisibilityReuse, false, naiveGi);
    Float32 naiveMean = 0.0f;
    Float32 naiveVar = 0.0f;
    computeRadianceLuminanceStats(naiveGi, kPixelCount, naiveMean, naiveVar);

    // 2. ReSTIR GI (4 temporal frames + 6-neighbor spatial reuse + Jacobian shift + visibility reuse).
    Float32 restirGi[kPixelCount][4]{};
    for (UInt32 f = 0u; f < 4u; ++f)
    {
        runGiFrame(20u + f, 6u, RestirFlags::Default, f > 0u, restirGi);
    }
    Float32 restirMean = 0.0f;
    Float32 restirVar = 0.0f;
    computeRadianceLuminanceStats(restirGi, kPixelCount, restirMean, restirVar);

    Float64 avgR = 0.0;
    Float64 avgG = 0.0;
    for (UInt32 i = 0u; i < kPixelCount; ++i)
    {
        avgR += static_cast<Float64>(restirGi[i][0]);
        avgG += static_cast<Float64>(restirGi[i][1]);
    }
    avgR /= static_cast<Float64>(kPixelCount);
    avgG /= static_cast<Float64>(kPixelCount);

    // Strong RED indirect color bleeding + significantly lower variance than naive 1-spp GI!
    EXPECT_GT(restirMean, 0.05f);
    EXPECT_GT(avgR, avgG * 1.15);
    EXPECT_GT(naiveVar, 0.0f);
    EXPECT_LT(restirVar, naiveVar * 0.50f) << "naiveVar=" << naiveVar << ", restirVar=" << restirVar;

    lightTree.releaseGpuBuffers();
    rtScene.release();
    gpuScene.release();
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u);
}

}   // namespace gp::renderer::tests
