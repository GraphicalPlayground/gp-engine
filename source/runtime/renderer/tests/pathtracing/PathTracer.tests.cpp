// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "pathtracing/PathTracer.hpp"
#include "../support/EnergyLutTestBuilder.hpp"
#include "../support/RendererTestRHI.hpp"
#include "../support/ShaderProbe.hpp"
#include "../support/TestShaderCompiler.hpp"
#include "commands/CommandListImmediate.hpp"
#include "CoreMinimal.hpp"
#include "device/DynamicRHI.hpp"
#include "device/RHIGlobals.hpp"
#include "geometry/MeshLayout.hpp"
#include "geometry/VertexPacking.hpp"
#include "geometry/VertexStreams.hpp"
#include "lighting/LightTree.hpp"
#include "maths/matrix/Matrix3x4.hpp"
#include "memory/Memory.hpp"
#include "pipeline/ComputePipelineState.hpp"   // IWYU pragma: keep
#include "pipeline/SamplerStateDesc.hpp"
#include "resources/Buffer.hpp"                // IWYU pragma: keep
#include "resources/BufferCreateDesc.hpp"
#include "resources/GpuResourceManager.hpp"
#include "resources/MaterialDesc.hpp"
#include "resources/MeshUploadDesc.hpp"
#include "scene/GpuLight.hpp"
#include "scene/GpuScene.hpp"
#include "scene/RayTracingSceneManager.hpp"
#include "scene/RenderScene.hpp"
#include "shaders/ComputeShader.hpp"   // IWYU pragma: keep
#include "shaders/ShaderParameters.hpp"
#include "sync/TransitionDesc.hpp"
#include "validation/ValidationResource.hpp"   // IWYU pragma: keep
#include "views/ShaderResourceView.hpp"        // IWYU pragma: keep
#include "views/UnorderedAccessView.hpp"       // IWYU pragma: keep
#include "views/ViewDesc.hpp"
#include <cmath>                               // IWYU pragma: keep
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

/// @brief Samples per hit of the layered BSDF done gate.
constexpr UInt32 kLayeredGateSamples = 2048u;

/// @brief Relative raster vs path tracer gap the layered BSDF done gate allows.
/// @details Most cells agree within 1%. The split-sum residuals: the anisotropic lobe's projected-roughness LUT lookup
///          (about 5% dim at normal incidence) and the 32x32 table's interpolation of the steep grazing Fresnel term
///          (about 0.04 extra dielectric specular at N.V = 0.25). A wiring bug, such as a wrong material entry, misses
///          by 0.1 to 0.5.
constexpr Float32 kLayeredGateTolerance = 0.07f;

/// @brief Absolute slack of the done gate on dark channels.
constexpr Float32 kLayeredGateFloor = 0.02f;

[[nodiscard]] MeshHandle createQuadMesh(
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

[[nodiscard]] MaterialHandle
    createDiffuseMaterial(GpuResourceManager& resources, const Float32 r, const Float32 g, const Float32 b) noexcept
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

/// @brief Creates the bilinear clamp sampler the layered BSDF reads its energy tables with.
/// @return The sampler; invalid when creation failed.
[[nodiscard]] rhi::pipeline::SamplerStateRef createLinearClampSampler()
{
    return rhi::getDynamicRHI()->createSamplerState(
        rhi::pipeline::SamplerStateDesc(
            rhi::pipeline::SamplerFilter::Bilinear,
            rhi::pipeline::SamplerAddressMode::Clamp,
            rhi::pipeline::SamplerAddressMode::Clamp,
            rhi::pipeline::SamplerAddressMode::Clamp
        )
    );
}

/// @brief Creates a CPU-written structured buffer holding `bytes` of `data`.
/// @param[in,out] cmdList Immediate command list.
/// @param[in] name Debug name.
/// @param[in] data Initial contents.
/// @param[in] bytes Size of `data` in bytes.
/// @param[in] stride Element stride in bytes.
/// @return The buffer in `SRVCompute`.
[[nodiscard]] rhi::resource::BufferRef createUploadedStructuredBuffer(
    rhi::command::CommandListImmediate& cmdList,
    const char* const name,
    const void* const data,
    const UInt32 bytes,
    const UInt32 stride
)
{
    rhi::resource::BufferCreateDesc desc = rhi::resource::BufferCreateDesc::createStructured(name, bytes, stride);
    desc.usage |= rhi::resource::BufferUsageFlags::KeepCPUAccessible;
    desc.initialState = rhi::sync::ResourceAccess::SRVCompute;
    const rhi::resource::BufferRef buffer = cmdList.createBuffer(desc);
    void* const mapped = cmdList.lockBuffer(buffer.get(), 0u, bytes, rhi::resource::ResourceLockMode::WriteOnly);
    gp::memory::copyMemory(mapped, data, bytes);
    cmdList.unlockBuffer(buffer.get());
    return buffer;
}

/// @brief Creates a structured SRV over `count` elements of `buffer`.
/// @param[in,out] cmdList Immediate command list.
/// @param[in] buffer Buffer to view.
/// @param[in] stride Element stride in bytes.
/// @param[in] count Element count.
/// @return The view.
[[nodiscard]] rhi::view::ShaderResourceViewRef createStructuredSrv(
    rhi::command::CommandListImmediate& cmdList,
    rhi::resource::Buffer* const buffer,
    const UInt32 stride,
    const UInt32 count
)
{
    return cmdList.createShaderResourceView(
        buffer,
        rhi::view::ViewDesc::createBufferSRV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(stride)
            .setNumElements(count)
            .asViewDesc()
    );
}

}   // namespace

TEST(PathTracerTest, MultiBounceCornellBoxRendersColorBleedingReflectionsAndShadowsOnVulkan)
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

    // 1. Build Cornell Box walls: x in [-1, 1], y in [0, 2], z in [0, 2].
    const MaterialHandle whiteMat = createDiffuseMaterial(resources, 0.85f, 0.85f, 0.85f);
    const MaterialHandle redMat = createDiffuseMaterial(resources, 0.90f, 0.05f, 0.05f);
    const MaterialHandle greenMat = createDiffuseMaterial(resources, 0.05f, 0.90f, 0.05f);
    const MaterialHandle blockerMat = createDiffuseMaterial(resources, 0.40f, 0.40f, 0.40f);

    const auto addWall = [&](const MeshHandle mesh, const MaterialHandle mat)
    {
        RenderInstanceDesc d{};
        d.mesh = mesh;
        d.materials = gp::ConstVectorView<MaterialHandle>(&mat, 1u);
        d.worldFromLocal = math::Matrix3x4F::identity();
        ASSERT_TRUE(renderScene.addInstance(d).isValid());
    };

    // Floor (y = 0, N = +Y)
    addWall(
        createQuadMesh(resources, { -1, 0, 0 }, { 1, 0, 0 }, { 1, 0, 2 }, { -1, 0, 2 }, { 0, 1, 0 }, { 1, 0, 0 }),
        whiteMat
    );
    // Ceiling (y = 2, N = -Y)
    addWall(
        createQuadMesh(resources, { -1, 2, 0 }, { -1, 2, 2 }, { 1, 2, 2 }, { 1, 2, 0 }, { 0, -1, 0 }, { 1, 0, 0 }),
        whiteMat
    );
    // Back wall (z = 2, N = -Z)
    addWall(
        createQuadMesh(resources, { -1, 0, 2 }, { 1, 0, 2 }, { 1, 2, 2 }, { -1, 2, 2 }, { 0, 0, -1 }, { 1, 0, 0 }),
        whiteMat
    );
    // Red Left Wall (x = -1, N = +X)
    addWall(
        createQuadMesh(resources, { -1, 0, 0 }, { -1, 0, 2 }, { -1, 2, 2 }, { -1, 2, 0 }, { 1, 0, 0 }, { 0, 0, 1 }),
        redMat
    );
    // Green Right Wall (x = +1, N = -X)
    addWall(
        createQuadMesh(resources, { 1, 0, 0 }, { 1, 2, 0 }, { 1, 2, 2 }, { 1, 0, 2 }, { -1, 0, 0 }, { 0, 0, 1 }),
        greenMat
    );
    // Shadow-casting occluder quad hovering at y = 0.8 over [-0.35, +0.35] x [0.65, 1.35]
    addWall(
        createQuadMesh(
            resources,
            { -0.35f, 0.8f, 0.65f },
            { 0.35f, 0.8f, 0.65f },
            { 0.35f, 0.8f, 1.35f },
            { -0.35f, 0.8f, 1.35f },
            { 0, 1, 0 },
            { 1, 0, 0 }
        ),
        blockerMat
    );

    // Ceiling white light at (0, 1.65, 1.0).
    GpuLight ceilingLight{};
    ceilingLight.type = GpuLightType::Point;
    ceilingLight.position[0] = 0.0f;
    ceilingLight.position[1] = 1.65f;
    ceilingLight.position[2] = 1.0f;
    ceilingLight.range = 6.0f;
    ceilingLight.color[0] = 18.0f;
    ceilingLight.color[1] = 18.0f;
    ceilingLight.color[2] = 18.0f;
    static_cast<void>(renderScene.addLight(ceilingLight));

    gpuScene.sync(renderScene, resources);
    ASSERT_TRUE(rtScene.syncFromScene(renderScene, gpuScene, resources, cmdList));
    lightTree.addAnalyticLightsFromScene(renderScene);
    ASSERT_TRUE(lightTree.build());
    ASSERT_TRUE(lightTree.syncToGpu(cmdList));

    // 2. Upload GpuScene mirrors + 4 Visibility Buffer primary-hit AOV pixels (zero primary rays!).
    const UInt32 instCount = gpuScene.getInstanceCount();
    const UInt32 matCount = gpuScene.getMaterialCount();

    rhi::resource::BufferCreateDesc instDesc = rhi::resource::BufferCreateDesc::createStructured(
        "PtInstData", instCount * sizeof(GpuSceneInstanceData), sizeof(GpuSceneInstanceData)
    );
    instDesc.usage |= rhi::resource::BufferUsageFlags::KeepCPUAccessible;
    instDesc.initialState = rhi::sync::ResourceAccess::SRVCompute;
    const rhi::resource::BufferRef instBuf = cmdList.createBuffer(instDesc);

    rhi::resource::BufferCreateDesc worldDesc = rhi::resource::BufferCreateDesc::createStructured(
        "PtWorld", instCount * sizeof(rendercore::PackedTransform3x4), sizeof(rendercore::PackedTransform3x4)
    );
    worldDesc.usage |= rhi::resource::BufferUsageFlags::KeepCPUAccessible;
    worldDesc.initialState = rhi::sync::ResourceAccess::SRVCompute;
    const rhi::resource::BufferRef worldBuf = cmdList.createBuffer(worldDesc);

    rhi::resource::BufferCreateDesc matDesc = rhi::resource::BufferCreateDesc::createStructured(
        "PtMats", matCount * sizeof(GpuMaterial), sizeof(GpuMaterial)
    );
    matDesc.usage |= rhi::resource::BufferUsageFlags::KeepCPUAccessible;
    matDesc.initialState = rhi::sync::ResourceAccess::SRVCompute;
    const rhi::resource::BufferRef matBuf = cmdList.createBuffer(matDesc);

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

    constexpr UInt32 kPixelCount = 4u;
    PathTracerPrimaryHit hits[kPixelCount]{};

    // Pixel 0: Lit white floor next to the RED left wall -> expects RED color bleeding (R > G).
    hits[0].worldPosition[0] = -0.88f;
    hits[0].worldPosition[1] = 0.002f;
    hits[0].worldPosition[2] = 1.0f;
    hits[0].worldNormal[0] = 0.0f;
    hits[0].worldNormal[1] = 1.0f;
    hits[0].worldNormal[2] = 0.0f;
    hits[0].albedo[0] = 0.85f;
    hits[0].albedo[1] = 0.85f;
    hits[0].albedo[2] = 0.85f;
    hits[0].roughness = 0.95f;
    hits[0].valid = 1u;

    // Pixel 1: Lit white floor next to the GREEN right wall -> expects GREEN color bleeding (G > R).
    hits[1] = hits[0];
    hits[1].worldPosition[0] = 0.88f;

    // Pixel 2: Shadowed white floor directly under the occluder blocker -> expects dark shadow (0 direct, >0 GI).
    hits[2] = hits[0];
    hits[2].worldPosition[0] = 0.0f;
    hits[2].worldPosition[2] = 1.0f;

    // Pixel 3: Mirror metallic surface at (0, 1.0, 1.0) tilted 45 deg toward camera (0,1,-2) & RED left wall (-1,1,1)
    //          so reflection vector points straight at the RED left wall!
    const Float32 invSqrt2 = 0.70710678f;
    hits[3].worldPosition[0] = 0.0f;
    hits[3].worldPosition[1] = 1.0f;
    hits[3].worldPosition[2] = 1.0f;
    hits[3].worldNormal[0] = -invSqrt2;
    hits[3].worldNormal[1] = 0.0f;
    hits[3].worldNormal[2] = -invSqrt2;
    hits[3].albedo[0] = 0.95f;
    hits[3].albedo[1] = 0.95f;
    hits[3].albedo[2] = 0.95f;
    hits[3].metallic = 1.0f;
    hits[3].roughness = 0.04f;
    hits[3].valid = 1u;

    rhi::resource::BufferCreateDesc hitDesc =
        rhi::resource::BufferCreateDesc::createStructured("PtPrimaryHits", sizeof(hits), sizeof(PathTracerPrimaryHit));
    hitDesc.usage |= rhi::resource::BufferUsageFlags::KeepCPUAccessible;
    hitDesc.initialState = rhi::sync::ResourceAccess::SRVCompute;
    const rhi::resource::BufferRef hitBuf = cmdList.createBuffer(hitDesc);
    {
        void* p = cmdList.lockBuffer(hitBuf.get(), 0u, sizeof(hits), rhi::resource::ResourceLockMode::WriteOnly);
        gp::memory::copyMemory(p, hits, sizeof(hits));
        cmdList.unlockBuffer(hitBuf.get());
    }

    rhi::resource::BufferCreateDesc outDesc =
        rhi::resource::BufferCreateDesc::createStructured("PtOutRadiance", kPixelCount * 16u, 16u);
    outDesc.usage |=
        rhi::resource::BufferUsageFlags::UnorderedAccess | rhi::resource::BufferUsageFlags::KeepCPUAccessible;
    outDesc.initialState = rhi::sync::ResourceAccess::UAVCompute;
    const rhi::resource::BufferRef outBuf = cmdList.createBuffer(outDesc);

    const rhi::view::ShaderResourceViewRef hitSrv = cmdList.createShaderResourceView(
        hitBuf.get(),
        rhi::view::ViewDesc::createBufferSRV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(sizeof(PathTracerPrimaryHit))
            .setNumElements(kPixelCount)
            .asViewDesc()
    );
    const rhi::view::ShaderResourceViewRef instSrv = cmdList.createShaderResourceView(
        instBuf.get(),
        rhi::view::ViewDesc::createBufferSRV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(sizeof(GpuSceneInstanceData))
            .setNumElements(instCount)
            .asViewDesc()
    );
    const rhi::view::ShaderResourceViewRef worldSrv = cmdList.createShaderResourceView(
        worldBuf.get(),
        rhi::view::ViewDesc::createBufferSRV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(sizeof(rendercore::PackedTransform3x4))
            .setNumElements(instCount)
            .asViewDesc()
    );
    const rhi::view::ShaderResourceViewRef matSrv = cmdList.createShaderResourceView(
        matBuf.get(),
        rhi::view::ViewDesc::createBufferSRV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(sizeof(GpuMaterial))
            .setNumElements(matCount)
            .asViewDesc()
    );
    const rhi::view::ShaderResourceViewRef lightSrv = cmdList.createShaderResourceView(
        lightTree.getAnalyticLightsBuffer(),
        rhi::view::ViewDesc::createBufferSRV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(sizeof(GpuLight))
            .setNumElements(1u)
            .asViewDesc()
    );
    const rhi::view::ShaderResourceViewRef emissiveSrv = cmdList.createShaderResourceView(
        lightTree.getEmissiveTrianglesBuffer(),
        rhi::view::ViewDesc::createBufferSRV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(sizeof(EmissiveTriangle))
            .setNumElements(1u)
            .asViewDesc()
    );
    const rhi::view::ShaderResourceViewRef aliasSrv = cmdList.createShaderResourceView(
        lightTree.getAliasTableBuffer(),
        rhi::view::ViewDesc::createBufferSRV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(sizeof(LightAliasEntry))
            .setNumElements(1u)
            .asViewDesc()
    );
    const rhi::view::UnorderedAccessViewRef outUav = cmdList.createUnorderedAccessView(
        outBuf.get(),
        rhi::view::ViewDesc::createBufferUAV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(16u)
            .setNumElements(kPixelCount)
            .asViewDesc()
    );

    const rhi::shader::ShaderHash hash{};
    const rhi::shader::ComputeShaderRef ptCS = rhi->createComputeShader(
        compileTestShader(
            "pathtracing/PathTracer.hlsl", "mainCS", rhi::shader::ShaderFrequency::Compute, shaderc::ShaderModel::SM_6_6
        ),
        hash
    );
    ASSERT_TRUE(ptCS.isValid());
    const rhi::pipeline::ComputePipelineStateRef ptPSO = rhi->createComputePipelineState(ptCS.get());
    ASSERT_TRUE(ptPSO.isValid());
    EnergyLutTestBuilder energyLut{};
    ASSERT_TRUE(energyLut.build());
    const rhi::pipeline::SamplerStateRef linearClamp = createLinearClampSampler();
    ASSERT_TRUE(linearClamp.isValid());

    const auto runPathTracer = [&](const UInt32 maxBounces, const UInt32 spp, Float32 outRgba[kPixelCount][4])
    {
        PathTracerParams params{};
        params.poolBda = capturePathTracerGeometryBda(resources.getGeometryPool());
        params.cameraPosition[0] = 0.0f;
        params.cameraPosition[1] = 1.0f;
        params.cameraPosition[2] = -2.0f;
        params.pixelCount = kPixelCount;
        params.frameIndex = 0u;
        params.maxBounces = maxBounces;
        params.samplesPerPixel = spp;
        params.tlasIndex = rtScene.getTlasBindlessIndex();
        params.emitterCount = lightTree.getHeader().totalEmitterCount;
        params.analyticLightCount = lightTree.getHeader().analyticLightCount;
        params.flags = static_cast<UInt32>(PathTracerFlags::Default);
        params.width = kPixelCount;
        params.height = 1u;

        cmdList.setComputePipelineState(ptPSO.get());
        rhi::shader::BatchedShaderParameters& batched = cmdList.getScratchShaderParameters();
        batched.setShaderParameter(0u, 0u, sizeof(params), &params);
        batched.setShaderResourceViewParameter(1u, hitSrv.get());
        batched.setShaderResourceViewParameter(2u, instSrv.get());
        batched.setShaderResourceViewParameter(3u, worldSrv.get());
        batched.setShaderResourceViewParameter(4u, matSrv.get());
        batched.setShaderResourceViewParameter(5u, lightSrv.get());
        batched.setShaderResourceViewParameter(6u, emissiveSrv.get());
        batched.setShaderResourceViewParameter(7u, aliasSrv.get());
        batched.setUAVParameter(8u, outUav.get());
        batched.setShaderTexture(9u, energyLut.getLut().getTexture());
        batched.setShaderSampler(10u, linearClamp.get());
        cmdList.setBatchedShaderParameters(ptCS.get(), batched);
        cmdList.dispatchComputeShader(1u, 1u, 1u);

        cmdList.transition(
            rhi::sync::TransitionInfo(
                outBuf.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc
            )
        );
        cmdList.immediateFlush(rhi::command::ImmediateFlushType::FlushRHIThreadFlushResources);

        void* ptr = cmdList.lockBuffer(outBuf.get(), 0u, kPixelCount * 16u, rhi::resource::ResourceLockMode::ReadOnly);
        ASSERT_NE(ptr, nullptr);
        gp::memory::copyMemory(outRgba, ptr, kPixelCount * 16u);
        cmdList.unlockBuffer(outBuf.get());

        cmdList.transition(
            rhi::sync::TransitionInfo(
                outBuf.get(), rhi::sync::ResourceAccess::CopySrc, rhi::sync::ResourceAccess::UAVCompute
            )
        );
    };

    // 3. Direct-only pass (maxBounces = 1): shadowed floor must be 0, lit floor neutral white.
    Float32 direct[kPixelCount][4]{};
    runPathTracer(1u, 16u, direct);
    EXPECT_GT(direct[0][0], 0.1f);
    EXPECT_NEAR(direct[0][0], direct[0][1], 1e-3f);   // Direct lighting from white light has no color bleed yet.
    EXPECT_NEAR(direct[2][0], 0.0f, 1e-4f);           // Shadowed floor under occluder = 0 direct!

    // 4. Multi-bounce pass: color bleeding + specular reflection + GI in shadow! The light hangs close under the
    // ceiling, whose bounce needs thousands of samples to settle.
    Float32 gi[kPixelCount][4]{};
    runPathTracer(3u, 4096u, gi);

    // Pixel 0 (near RED wall): strong RED color bleeding!
    EXPECT_GT(gi[0][0], gi[0][1] * 1.15f);
    EXPECT_GT(gi[0][0], direct[0][0]);

    // Pixel 1 (near GREEN wall): strong GREEN color bleeding!
    EXPECT_GT(gi[1][1], gi[1][0] * 1.15f);
    EXPECT_GT(gi[1][1], direct[1][1]);

    // Pixel 2 (shadowed floor): indirect GI fills shadow (> 0), yet stays strictly darker than lit floor!
    EXPECT_GT(gi[2][0], 0.01f);
    EXPECT_LT(gi[2][0], gi[0][0] * 0.75f);

    // Pixel 3 (mirror facing RED wall): sharp specular reflection is strongly RED!
    EXPECT_GT(gi[3][0], 0.2f);
    EXPECT_GT(gi[3][0], gi[3][1] * 4.0f);

    lightTree.releaseGpuBuffers();
    rtScene.release();
    gpuScene.release();
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u);
}

/// @brief Done gate of the layered BSDF: under a uniform unit sky, the path tracer and the raster passes return the
///        same light from every closure type at grazing, mid and normal view angles.
/// @details The raster response is the split-sum environment term (`debug/MaterialEnvironmentProbe.hlsl`); the path
///          tracer integrates `evaluateMaterialLayers` over the hemisphere with `sampleMaterialLayers`. Every hit faces
///          `+Z` toward an empty sky (the scene's only quad sits far behind it), so one bounce sees the sky alone.
TEST(PathTracerTest, LayeredMaterialGridMatchesRasterEnvironmentResponse)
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

    // 1. One closure type per row: base, metal, coat, sheen, anisotropy, dual specular, thin film.
    constexpr UInt32 kMaterialCount = 7u;
    MaterialDesc descs[kMaterialCount]{};
    for (MaterialDesc& desc: descs)
    {
        desc.baseColorFactor[0] = 0.8f;
        desc.baseColorFactor[1] = 0.35f;
        desc.baseColorFactor[2] = 0.2f;
        desc.metallicFactor = 0.0f;
        desc.roughnessFactor = 0.5f;
    }
    descs[1].metallicFactor = 1.0f;
    descs[1].roughnessFactor = 0.3f;
    descs[2].clearcoatFactor = 1.0f;
    descs[2].clearcoatRoughnessFactor = 0.15f;
    descs[3].sheenColorFactor[0] = 0.6f;
    descs[3].sheenColorFactor[1] = 0.8f;
    descs[3].sheenColorFactor[2] = 1.0f;
    descs[3].sheenRoughnessFactor = 0.5f;
    descs[4].metallicFactor = 1.0f;
    descs[4].roughnessFactor = 0.4f;
    descs[4].anisotropyStrength = 0.8f;
    descs[5].roughnessFactor = 0.2f;
    descs[5].secondSpecularRoughness = 0.8f;
    descs[5].secondSpecularWeight = 0.5f;
    descs[6].roughnessFactor = 0.3f;
    descs[6].thinFilmFactor = 1.0f;
    descs[6].thinFilmThickness = 450.0f;
    descs[6].thinFilmIor = 1.33f;

    GpuResourceManager resources{};
    GpuMaterial materials[kMaterialCount]{};
    for (UInt32 m = 0u; m < kMaterialCount; ++m)
    {
        materials[m] = resources.packMaterial(descs[m]);
    }

    // 2. The ray tracing scene: one small quad far behind every hit, so the sky is all a bounce sees.
    RenderScene renderScene{};
    GpuScene gpuScene{};
    ASSERT_TRUE(gpuScene.initialize());
    RayTracingSceneManager rtScene{};
    LightTreeManager lightTree{};
    const MaterialHandle quadMat = createDiffuseMaterial(resources, 0.5f, 0.5f, 0.5f);
    RenderInstanceDesc quad{};
    quad.mesh = createQuadMesh(
        resources, { -1, -1, -100 }, { 1, -1, -100 }, { 1, 1, -100 }, { -1, 1, -100 }, { 0, 0, 1 }, { 1, 0, 0 }
    );
    quad.materials = gp::ConstVectorView<MaterialHandle>(&quadMat, 1u);
    quad.worldFromLocal = math::Matrix3x4F::identity();
    ASSERT_TRUE(renderScene.addInstance(quad).isValid());
    GpuLight light{};   // Keeps the light tree buffers valid; `emitterCount = 0` turns next event estimation off.
    light.type = GpuLightType::Point;
    light.range = 1.0f;
    static_cast<void>(renderScene.addLight(light));
    gpuScene.sync(renderScene, resources);
    ASSERT_TRUE(rtScene.syncFromScene(renderScene, gpuScene, resources, cmdList));
    lightTree.addAnalyticLightsFromScene(renderScene);
    ASSERT_TRUE(lightTree.build());
    ASSERT_TRUE(lightTree.syncToGpu(cmdList));

    // 3. Hits on `N = +Z`, placed so the camera sees each at its row's N.V.
    constexpr Float32 kNoV[] = { 0.95f, 0.6f, 0.25f };
    constexpr UInt32 kNoVCount = sizeof(kNoV) / sizeof(kNoV[0]);
    constexpr UInt32 kCaseCount = kMaterialCount * kNoVCount;
    constexpr Float32 kCameraDistance = 2.0f;
    PathTracerPrimaryHit hits[kCaseCount]{};
    gp::Vector<Float32> probeInputs{};
    for (UInt32 m = 0u; m < kMaterialCount; ++m)
    {
        for (UInt32 v = 0u; v < kNoVCount; ++v)
        {
            const Float32 sinTheta = std::sqrt(1.0f - kNoV[v] * kNoV[v]);
            PathTracerPrimaryHit& hit = hits[m * kNoVCount + v];
            hit.worldPosition[0] = -kCameraDistance * sinTheta;
            hit.worldPosition[2] = kCameraDistance * (1.0f - kNoV[v]);
            hit.worldNormal[1] = 0.0f;
            hit.worldNormal[2] = 1.0f;
            gp::memory::copyMemory(hit.albedo, descs[m].baseColorFactor, sizeof(hit.albedo));
            hit.metallic = descs[m].metallicFactor;
            hit.roughness = descs[m].roughnessFactor;
            hit.valid = 1u;
            hit.materialSlot = m + 1u;

            const Float32* const packed = reinterpret_cast<const Float32*>(&materials[m]);
            for (UInt32 f = 0u; f < sizeof(GpuMaterial) / sizeof(Float32); ++f)
            {
                probeInputs.pushBack(packed[f]);
            }
            appendFloat4(probeInputs, kNoV[v]);
        }
    }

    // 4. Raster response.
    EnergyLutTestBuilder energyLut{};
    ASSERT_TRUE(energyLut.build());
    const rhi::pipeline::SamplerStateRef linearClamp = createLinearClampSampler();
    ASSERT_TRUE(linearClamp.isValid());
    rhi::resource::Texture* const probeTextures[1] = { energyLut.getLut().getTexture() };
    ShaderProbeDesc probe{};
    probe.path = "debug/MaterialEnvironmentProbe.hlsl";
    probe.caseCount = kCaseCount;
    probe.inputsPerCase = sizeof(GpuMaterial) / 16u + 1u;
    probe.resultsPerCase = 1u;
    probe.textures = gp::ConstVectorView<rhi::resource::Texture*>(probeTextures, 1u);
    probe.sampler = linearClamp.get();
    gp::Vector<Float32> raster{};
    ASSERT_TRUE(runShaderProbe(probe, probeInputs, raster));

    // 5. Path traced response: one sky bounce per sample, no direct light.
    const UInt32 instCount = gpuScene.getInstanceCount();
    gp::Vector<GpuSceneInstanceData> instMirror(instCount);
    gp::Vector<rendercore::PackedTransform3x4> xformMirror(instCount);
    for (UInt32 i = 0u; i < instCount; ++i)
    {
        instMirror[i] = gpuScene.getInstance(i).instanceData;
        xformMirror[i] = gpuScene.getInstance(i).worldFromLocal;
    }
    const rhi::resource::BufferRef hitBuf =
        createUploadedStructuredBuffer(cmdList, "PtLayeredHits", hits, sizeof(hits), sizeof(PathTracerPrimaryHit));
    const rhi::resource::BufferRef instBuf = createUploadedStructuredBuffer(
        cmdList,
        "PtLayeredInst",
        instMirror.data(),
        instCount * sizeof(GpuSceneInstanceData),
        sizeof(GpuSceneInstanceData)
    );
    const rhi::resource::BufferRef worldBuf = createUploadedStructuredBuffer(
        cmdList,
        "PtLayeredWorld",
        xformMirror.data(),
        instCount * sizeof(rendercore::PackedTransform3x4),
        sizeof(rendercore::PackedTransform3x4)
    );
    // Hit `m` reads entry `m` (`materialSlot = m + 1`); the never-hit quad indexes the same table.
    const rhi::resource::BufferRef matBuf =
        createUploadedStructuredBuffer(cmdList, "PtLayeredMats", materials, sizeof(materials), sizeof(GpuMaterial));
    rhi::resource::BufferCreateDesc outDesc =
        rhi::resource::BufferCreateDesc::createStructured("PtLayeredRadiance", kCaseCount * 16u, 16u);
    outDesc.usage |=
        rhi::resource::BufferUsageFlags::UnorderedAccess | rhi::resource::BufferUsageFlags::KeepCPUAccessible;
    outDesc.initialState = rhi::sync::ResourceAccess::UAVCompute;
    const rhi::resource::BufferRef outBuf = cmdList.createBuffer(outDesc);

    const rhi::view::ShaderResourceViewRef hitSrv =
        createStructuredSrv(cmdList, hitBuf.get(), sizeof(PathTracerPrimaryHit), kCaseCount);
    const rhi::view::ShaderResourceViewRef instSrv =
        createStructuredSrv(cmdList, instBuf.get(), sizeof(GpuSceneInstanceData), instCount);
    const rhi::view::ShaderResourceViewRef worldSrv =
        createStructuredSrv(cmdList, worldBuf.get(), sizeof(rendercore::PackedTransform3x4), instCount);
    const rhi::view::ShaderResourceViewRef matSrv =
        createStructuredSrv(cmdList, matBuf.get(), sizeof(GpuMaterial), kMaterialCount);
    const rhi::view::ShaderResourceViewRef lightSrv =
        createStructuredSrv(cmdList, lightTree.getAnalyticLightsBuffer(), sizeof(GpuLight), 1u);
    const rhi::view::ShaderResourceViewRef emissiveSrv =
        createStructuredSrv(cmdList, lightTree.getEmissiveTrianglesBuffer(), sizeof(EmissiveTriangle), 1u);
    const rhi::view::ShaderResourceViewRef aliasSrv =
        createStructuredSrv(cmdList, lightTree.getAliasTableBuffer(), sizeof(LightAliasEntry), 1u);
    const rhi::view::UnorderedAccessViewRef outUav = cmdList.createUnorderedAccessView(
        outBuf.get(),
        rhi::view::ViewDesc::createBufferUAV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(16u)
            .setNumElements(kCaseCount)
            .asViewDesc()
    );

    const rhi::shader::ShaderHash hash{};
    const rhi::shader::ComputeShaderRef ptCS = rhi->createComputeShader(
        compileTestShader(
            "pathtracing/PathTracer.hlsl", "mainCS", rhi::shader::ShaderFrequency::Compute, shaderc::ShaderModel::SM_6_6
        ),
        hash
    );
    ASSERT_TRUE(ptCS.isValid());
    const rhi::pipeline::ComputePipelineStateRef ptPSO = rhi->createComputePipelineState(ptCS.get());
    ASSERT_TRUE(ptPSO.isValid());

    PathTracerParams params{};
    params.poolBda = capturePathTracerGeometryBda(resources.getGeometryPool());
    params.cameraPosition[2] = kCameraDistance;
    params.pixelCount = kCaseCount;
    params.skyRadiance[0] = 1.0f;
    params.skyRadiance[1] = 1.0f;
    params.skyRadiance[2] = 1.0f;
    params.maxBounces = 2u;
    params.samplesPerPixel = kLayeredGateSamples;
    params.tlasIndex = rtScene.getTlasBindlessIndex();
    params.flags = static_cast<UInt32>(PathTracerFlags::Default);
    params.width = kCaseCount;
    params.height = 1u;

    cmdList.setComputePipelineState(ptPSO.get());
    rhi::shader::BatchedShaderParameters& batched = cmdList.getScratchShaderParameters();
    batched.setShaderParameter(0u, 0u, sizeof(params), &params);
    batched.setShaderResourceViewParameter(1u, hitSrv.get());
    batched.setShaderResourceViewParameter(2u, instSrv.get());
    batched.setShaderResourceViewParameter(3u, worldSrv.get());
    batched.setShaderResourceViewParameter(4u, matSrv.get());
    batched.setShaderResourceViewParameter(5u, lightSrv.get());
    batched.setShaderResourceViewParameter(6u, emissiveSrv.get());
    batched.setShaderResourceViewParameter(7u, aliasSrv.get());
    batched.setUAVParameter(8u, outUav.get());
    batched.setShaderTexture(9u, energyLut.getLut().getTexture());
    batched.setShaderSampler(10u, linearClamp.get());
    cmdList.setBatchedShaderParameters(ptCS.get(), batched);
    cmdList.dispatchComputeShader(1u, 1u, 1u);
    cmdList.transition(
        rhi::sync::TransitionInfo(
            outBuf.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc
        )
    );
    cmdList.immediateFlush(rhi::command::ImmediateFlushType::FlushRHIThreadFlushResources);

    Float32 traced[kCaseCount][4]{};
    void* const mapped =
        cmdList.lockBuffer(outBuf.get(), 0u, kCaseCount * 16u, rhi::resource::ResourceLockMode::ReadOnly);
    ASSERT_NE(mapped, nullptr);
    gp::memory::copyMemory(traced, mapped, kCaseCount * 16u);
    cmdList.unlockBuffer(outBuf.get());

    // 6. Compare: the split-sum approximations and the Monte Carlo noise both stay inside the gate.
    for (UInt32 caseIndex = 0u; caseIndex < kCaseCount; ++caseIndex)
    {
        for (UInt32 c = 0u; c < 3u; ++c)
        {
            const Float32 expected = raster[caseIndex * 4u + c];
            EXPECT_NEAR(traced[caseIndex][c], expected, kLayeredGateTolerance * expected + kLayeredGateFloor)
                << "material " << caseIndex / kNoVCount << " NoV " << kNoV[caseIndex % kNoVCount] << " ch " << c;
        }
    }

    lightTree.releaseGpuBuffers();
    rtScene.release();
    gpuScene.release();
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u);
}

}   // namespace gp::renderer::tests
