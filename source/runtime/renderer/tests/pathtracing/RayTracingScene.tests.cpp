// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "../support/RendererTestRHI.hpp"
#include "../support/TestShaderCompiler.hpp"
#include "commands/CommandListImmediate.hpp"
#include "CoreMinimal.hpp"
#include "device/DynamicRHI.hpp"
#include "device/RHIGlobals.hpp"
#include "geometry/MeshLayout.hpp"
#include "geometry/VertexPacking.hpp"
#include "geometry/VertexStreams.hpp"
#include "maths/matrix/Matrix3x4.hpp"
#include "memory/Memory.hpp"
#include "pipeline/ComputePipelineState.hpp"
#include "pipeline/SamplerStateDesc.hpp"
#include "resources/Buffer.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "resources/GeometryPool.hpp"
#include "resources/GpuResourceManager.hpp"
#include "resources/MaterialDesc.hpp"
#include "resources/MeshUploadDesc.hpp"
#include "resources/TextureUploadDesc.hpp"
#include "scene/GpuScene.hpp"
#include "scene/RayTracingSceneManager.hpp"
#include "scene/RenderScene.hpp"
#include "shaders/ComputeShader.hpp"
#include "shaders/ShaderParameters.hpp"
#include "sync/TransitionDesc.hpp"
#include "texture/TextureLayout.hpp"
#include "validation/ValidationResource.hpp"   // IWYU pragma: keep
#include "views/ShaderResourceView.hpp"
#include "views/UnorderedAccessView.hpp"
#include "views/ViewDesc.hpp"
#include <cmath>   // IWYU pragma: keep
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

struct GeometryPoolBdaGpu
{
    UInt64 addresses[12]{};
};

static_assert(sizeof(GeometryPoolBdaGpu) == 96u);

struct RayHitTestParamsGpu
{
    GeometryPoolBdaGpu poolBda{};
    Float32 rayOrigin[3]{};
    UInt32 tlasIndex{ 0xFFFFFFFFu };
    Float32 rayDir[3]{};
    UInt32 samplerIndex{ 0xFFFFFFFFu };
};

static_assert(sizeof(RayHitTestParamsGpu) == 128u);

struct RayHitEvalOutputGpu
{
    UInt32 hit{ 0u };
    UInt32 instanceId{ 0xFFFFFFFFu };
    UInt32 primitiveId{ 0xFFFFFFFFu };
    Float32 tHit{ 0.0f };
    Float32 albedoAlpha[4]{};
    Float32 worldNormalRoughness[4]{};
    Float32 uvMetallicAo[4]{};
};

static_assert(sizeof(RayHitEvalOutputGpu) == 64u);

[[nodiscard]] GeometryPoolBdaGpu captureGeometryPoolBda(const GeometryPool& pool) noexcept
{
    GeometryPoolBdaGpu bda{};
    for (UInt32 i = 0u; i < 12u; ++i)
    {
        bda.addresses[i] = pool.getBufferDeviceAddress(static_cast<GeometryArena>(i));
    }
    return bda;
}

[[nodiscard]] MeshHandle createUnitQuadMesh(
    GpuResourceManager& resources, const math::Vector3<Float32>& normal, const math::Vector3<Float32>& tangent
) noexcept
{
    const rendercore::VertexPosition positions[4] = {
        { -0.5f, -0.5f, 0.0f },
        {  0.5f, -0.5f, 0.0f },
        {  0.5f,  0.5f, 0.0f },
        { -0.5f,  0.5f, 0.0f },
    };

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
    layout.bounds.center = { 0.0f, 0.0f, 0.0f };
    layout.bounds.extent = { 0.5f, 0.5f, 0.01f };
    layout.bounds.sphereRadius = 0.75f;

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

/// @brief Creates a unit quad split into two one-triangle sections.
/// @details `GpuScene` gives the mesh one draw slot per section, so the next instance starts two slots later.
/// @param[in,out] resources Resource manager receiving the mesh.
/// @return Handle of the uploaded mesh.
[[nodiscard]] MeshHandle createTwoSectionQuadMesh(GpuResourceManager& resources) noexcept
{
    const rendercore::VertexPosition positions[4] = {
        { -0.5f, -0.5f, 0.0f },
        {  0.5f, -0.5f, 0.0f },
        {  0.5f,  0.5f, 0.0f },
        { -0.5f,  0.5f, 0.0f },
    };
    const rendercore::VertexTangentFrame tf =
        rendercore::packTangentFrame({ 0.0f, 0.0f, -1.0f }, { 1.0f, 0.0f, 0.0f }, 1.0f);
    const rendercore::VertexTangentFrame tangentFrames[4] = { tf, tf, tf, tf };
    const rendercore::UVScaleBias uvSb{ 1.0f, 1.0f, 0.0f, 0.0f };
    const rendercore::VertexUV uv = rendercore::packUV({ 0.0f, 0.0f }, uvSb);
    const rendercore::VertexUV uvs[4] = { uv, uv, uv, uv };
    const UInt32 indices[6] = { 0u, 1u, 2u, 0u, 2u, 3u };

    rendercore::MeshLayoutHeader layout{};
    layout.vertexCount = 4u;
    layout.indexCount = 6u;
    layout.lodCount = 1u;
    layout.sectionCount = 2u;
    layout.indexFormat = rendercore::IndexFormat::UInt32;
    layout.streams = rendercore::VertexStreamMask::Position | rendercore::VertexStreamMask::TangentFrame |
                     rendercore::VertexStreamMask::UV0;
    layout.bounds.center = { 0.0f, 0.0f, 0.0f };
    layout.bounds.extent = { 0.5f, 0.5f, 0.01f };
    layout.bounds.sphereRadius = 0.75f;

    rendercore::MeshLod lod{};
    lod.firstIndex = 0u;
    lod.indexCount = 6u;
    lod.firstVertex = 0u;
    lod.vertexCount = 4u;
    lod.firstSection = 0u;
    lod.sectionCount = 2u;

    rendercore::MeshSection sections[2]{};
    for (UInt32 s = 0u; s < 2u; ++s)
    {
        sections[s].firstIndex = s * 3u;
        sections[s].indexCount = 3u;
        sections[s].materialSlot = 0u;
        sections[s].uv0ScaleBias = uvSb;
    }

    MeshUploadDesc upload{};
    upload.layout = layout;
    upload.lods = gp::ConstVectorView<rendercore::MeshLod>(&lod, 1u);
    upload.sections = gp::ConstVectorView<rendercore::MeshSection>(sections, 2u);
    upload.vertexStreams[static_cast<UInt32>(rendercore::VertexStream::Position)] =
        gp::ConstVectorView<UInt8>(reinterpret_cast<const UInt8*>(positions), sizeof(positions));
    upload.vertexStreams[static_cast<UInt32>(rendercore::VertexStream::TangentFrame)] =
        gp::ConstVectorView<UInt8>(reinterpret_cast<const UInt8*>(tangentFrames), sizeof(tangentFrames));
    upload.vertexStreams[static_cast<UInt32>(rendercore::VertexStream::UV0)] =
        gp::ConstVectorView<UInt8>(reinterpret_cast<const UInt8*>(uvs), sizeof(uvs));
    upload.indices = gp::ConstVectorView<UInt8>(reinterpret_cast<const UInt8*>(indices), sizeof(indices));
    return resources.createMesh(upload);
}

/// @brief Creates a unit quad with two LODs of two one-triangle sections each.
/// @details LOD 0 faces -Z and LOD 1 faces +Y, so a hit resolved against the wrong LOD reports the wrong normal.
/// @param[in,out] resources Resource manager receiving the mesh.
/// @return Handle of the uploaded mesh.
[[nodiscard]] MeshHandle createTwoLodTwoSectionQuadMesh(GpuResourceManager& resources) noexcept
{
    const rendercore::VertexPosition positions[8] = {
        { -0.5f, -0.5f, 0.0f },
        {  0.5f, -0.5f, 0.0f },
        {  0.5f,  0.5f, 0.0f },
        { -0.5f,  0.5f, 0.0f },
        { -0.5f, -0.5f, 0.0f },
        {  0.5f, -0.5f, 0.0f },
        {  0.5f,  0.5f, 0.0f },
        { -0.5f,  0.5f, 0.0f },
    };
    const rendercore::VertexTangentFrame lod0Frame =
        rendercore::packTangentFrame({ 0.0f, 0.0f, -1.0f }, { 1.0f, 0.0f, 0.0f }, 1.0f);
    const rendercore::VertexTangentFrame lod1Frame =
        rendercore::packTangentFrame({ 0.0f, 1.0f, 0.0f }, { 1.0f, 0.0f, 0.0f }, 1.0f);
    const rendercore::VertexTangentFrame tangentFrames[8] = { lod0Frame, lod0Frame, lod0Frame, lod0Frame,
                                                              lod1Frame, lod1Frame, lod1Frame, lod1Frame };
    const rendercore::UVScaleBias uvSb{ 1.0f, 1.0f, 0.0f, 0.0f };
    const rendercore::VertexUV uv = rendercore::packUV({ 0.0f, 0.0f }, uvSb);
    const rendercore::VertexUV uvs[8] = { uv, uv, uv, uv, uv, uv, uv, uv };
    // Indices are LOD-local: each LOD draws from its own `firstVertex`.
    const UInt32 indices[12] = { 0u, 1u, 2u, 0u, 2u, 3u, 0u, 1u, 2u, 0u, 2u, 3u };

    rendercore::MeshLayoutHeader layout{};
    layout.vertexCount = 8u;
    layout.indexCount = 12u;
    layout.lodCount = 2u;
    layout.sectionCount = 4u;
    layout.indexFormat = rendercore::IndexFormat::UInt32;
    layout.streams = rendercore::VertexStreamMask::Position | rendercore::VertexStreamMask::TangentFrame |
                     rendercore::VertexStreamMask::UV0;
    layout.bounds.center = { 0.0f, 0.0f, 0.0f };
    layout.bounds.extent = { 0.5f, 0.5f, 0.01f };
    layout.bounds.sphereRadius = 0.75f;

    rendercore::MeshLod lods[2]{};
    rendercore::MeshSection sections[4]{};
    for (UInt32 l = 0u; l < 2u; ++l)
    {
        lods[l].firstIndex = l * 6u;
        lods[l].indexCount = 6u;
        lods[l].firstVertex = l * 4u;
        lods[l].vertexCount = 4u;
        lods[l].firstSection = l * 2u;
        lods[l].sectionCount = 2u;
        for (UInt32 s = 0u; s < 2u; ++s)
        {
            rendercore::MeshSection& section = sections[l * 2u + s];
            section.firstIndex = l * 6u + s * 3u;
            section.indexCount = 3u;
            section.materialSlot = 0u;
            section.uv0ScaleBias = uvSb;
        }
    }

    MeshUploadDesc upload{};
    upload.layout = layout;
    upload.lods = gp::ConstVectorView<rendercore::MeshLod>(lods, 2u);
    upload.sections = gp::ConstVectorView<rendercore::MeshSection>(sections, 4u);
    upload.vertexStreams[static_cast<UInt32>(rendercore::VertexStream::Position)] =
        gp::ConstVectorView<UInt8>(reinterpret_cast<const UInt8*>(positions), sizeof(positions));
    upload.vertexStreams[static_cast<UInt32>(rendercore::VertexStream::TangentFrame)] =
        gp::ConstVectorView<UInt8>(reinterpret_cast<const UInt8*>(tangentFrames), sizeof(tangentFrames));
    upload.vertexStreams[static_cast<UInt32>(rendercore::VertexStream::UV0)] =
        gp::ConstVectorView<UInt8>(reinterpret_cast<const UInt8*>(uvs), sizeof(uvs));
    upload.indices = gp::ConstVectorView<UInt8>(reinterpret_cast<const UInt8*>(indices), sizeof(indices));
    return resources.createMesh(upload);
}

[[nodiscard]] math::Matrix3x4F makeTranslation(const Float32 x, const Float32 y, const Float32 z) noexcept
{
    math::Matrix3x4F m = math::Matrix3x4F::identity();
    m.setTranslation(math::Vector3<Float32>{ x, y, z });
    return m;
}

/// @brief Mirrors what the ray tracing passes bind: the manager's LOD 0 hit instances, transforms and materials.
/// @param[in] gpuScene Synced GPU scene (transforms, materials).
/// @param[in] rtScene Synced ray tracing scene (hit instances).
/// @param[in,out] cmdList Command list writing the buffers.
/// @param[in] instDataBuf Receives the hit instances.
/// @param[in] worldBuf Receives the draw slot transforms.
/// @param[in] matBuf Receives the material table.
void uploadGpuSceneMirrorsToGpu(
    GpuScene& gpuScene,
    const RayTracingSceneManager& rtScene,
    rhi::command::CommandListImmediate& cmdList,
    rhi::resource::Buffer* const instDataBuf,
    rhi::resource::Buffer* const worldBuf,
    rhi::resource::Buffer* const matBuf
) noexcept
{
    const UInt32 instCount = gpuScene.getInstanceCount();
    if (instCount > 0u)
    {
        const gp::ConstVectorView<GpuSceneInstanceData> instMirror = rtScene.getHitInstances();
        EXPECT_EQ(instMirror.size(), instCount);
        gp::Vector<rendercore::PackedTransform3x4> xformMirror(instCount);
        for (UInt32 i = 0u; i < instCount; ++i)
        {
            xformMirror[i] = gpuScene.getInstance(i).worldFromLocal;
        }
        {
            void* const dst = cmdList.lockBuffer(
                instDataBuf,
                0u,
                instCount * static_cast<UInt32>(sizeof(GpuSceneInstanceData)),
                rhi::resource::ResourceLockMode::WriteOnly
            );
            gp::memory::copyMemory(dst, instMirror.data(), instCount * sizeof(GpuSceneInstanceData));
            cmdList.unlockBuffer(instDataBuf);
        }
        {
            void* const dst = cmdList.lockBuffer(
                worldBuf,
                0u,
                instCount * static_cast<UInt32>(sizeof(rendercore::PackedTransform3x4)),
                rhi::resource::ResourceLockMode::WriteOnly
            );
            gp::memory::copyMemory(dst, xformMirror.data(), instCount * sizeof(rendercore::PackedTransform3x4));
            cmdList.unlockBuffer(worldBuf);
        }
    }

    const UInt32 matCount = gpuScene.getMaterialCount();
    if (matCount > 0u)
    {
        gp::Vector<GpuMaterial> mats(matCount);
        gpuScene.writeMaterialTable(mats.data());
        void* const dst = cmdList.lockBuffer(
            matBuf, 0u, matCount * static_cast<UInt32>(sizeof(GpuMaterial)), rhi::resource::ResourceLockMode::WriteOnly
        );
        gp::memory::copyMemory(dst, mats.data(), matCount * sizeof(GpuMaterial));
        cmdList.unlockBuffer(matBuf);
    }
}

[[nodiscard]] RayHitEvalOutputGpu traceRayProbe(
    rhi::command::CommandListImmediate& cmdList,
    rhi::shader::ComputeShader* const cs,
    rhi::pipeline::ComputePipelineState* const pso,
    const RayHitTestParamsGpu& params,
    rhi::view::ShaderResourceView* const instDataSrv,
    rhi::view::ShaderResourceView* const worldSrv,
    rhi::view::ShaderResourceView* const matSrv,
    rhi::resource::Buffer* const outBuf,
    rhi::view::UnorderedAccessView* const outUav
) noexcept
{
    cmdList.setComputePipelineState(pso);
    rhi::shader::BatchedShaderParameters& batched = cmdList.getScratchShaderParameters();
    batched.setShaderParameter(0u, 0u, static_cast<UInt32>(sizeof(params)), &params);
    batched.setShaderResourceViewParameter(1u, instDataSrv);
    batched.setShaderResourceViewParameter(2u, worldSrv);
    batched.setShaderResourceViewParameter(3u, matSrv);
    batched.setUAVParameter(4u, outUav);
    cmdList.setBatchedShaderParameters(cs, batched);
    cmdList.dispatchComputeShader(1u, 1u, 1u);

    cmdList.transition(
        rhi::sync::TransitionInfo(outBuf, rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc)
    );
    cmdList.immediateFlush(rhi::command::ImmediateFlushType::FlushRHIThreadFlushResources);

    RayHitEvalOutputGpu out{};
    void* const ptr = cmdList.lockBuffer(outBuf, 0u, sizeof(out), rhi::resource::ResourceLockMode::ReadOnly);
    if (ptr != nullptr)
    {
        gp::memory::copyMemory(&out, ptr, sizeof(out));
        cmdList.unlockBuffer(outBuf);
    }
    cmdList.transition(
        rhi::sync::TransitionInfo(outBuf, rhi::sync::ResourceAccess::CopySrc, rhi::sync::ResourceAccess::UAVCompute)
    );
    return out;
}

}   // namespace

TEST(RayTracingSceneTest, TlasTracksAddMoveRemoveAndReturnsExactGpuSceneInstanceId)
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

    const MeshHandle quadMesh = createUnitQuadMesh(resources, { 0.0f, 0.0f, -1.0f }, { 1.0f, 0.0f, 0.0f });
    ASSERT_TRUE(quadMesh.isValid());
    const MaterialHandle defaultMat = resources.getDefaultMaterial();

    // Create GPU buffers mirroring GpuScene for the probe compute shader.
    constexpr UInt32 kMaxProbeInst = 16u;
    rhi::resource::BufferCreateDesc instDesc = rhi::resource::BufferCreateDesc::createStructured(
        "RtProbeInstData",
        kMaxProbeInst * static_cast<UInt32>(sizeof(GpuSceneInstanceData)),
        sizeof(GpuSceneInstanceData)
    );
    instDesc.usage |= rhi::resource::BufferUsageFlags::KeepCPUAccessible;
    instDesc.initialState = rhi::sync::ResourceAccess::SRVCompute;
    const rhi::resource::BufferRef instDataBuf = cmdList.createBuffer(instDesc);

    rhi::resource::BufferCreateDesc worldDesc = rhi::resource::BufferCreateDesc::createStructured(
        "RtProbeWorld",
        kMaxProbeInst * static_cast<UInt32>(sizeof(rendercore::PackedTransform3x4)),
        sizeof(rendercore::PackedTransform3x4)
    );
    worldDesc.usage |= rhi::resource::BufferUsageFlags::KeepCPUAccessible;
    worldDesc.initialState = rhi::sync::ResourceAccess::SRVCompute;
    const rhi::resource::BufferRef worldBuf = cmdList.createBuffer(worldDesc);

    rhi::resource::BufferCreateDesc matDesc = rhi::resource::BufferCreateDesc::createStructured(
        "RtProbeMats", 16u * static_cast<UInt32>(sizeof(GpuMaterial)), sizeof(GpuMaterial)
    );
    matDesc.usage |= rhi::resource::BufferUsageFlags::KeepCPUAccessible;
    matDesc.initialState = rhi::sync::ResourceAccess::SRVCompute;
    const rhi::resource::BufferRef matBuf = cmdList.createBuffer(matDesc);

    rhi::resource::BufferCreateDesc outDesc = rhi::resource::BufferCreateDesc::createStructured(
        "RtProbeOut", sizeof(RayHitEvalOutputGpu), sizeof(RayHitEvalOutputGpu)
    );
    outDesc.usage |=
        rhi::resource::BufferUsageFlags::UnorderedAccess | rhi::resource::BufferUsageFlags::KeepCPUAccessible;
    outDesc.initialState = rhi::sync::ResourceAccess::UAVCompute;
    const rhi::resource::BufferRef outBuf = cmdList.createBuffer(outDesc);

    const rhi::view::ShaderResourceViewRef instSrv = cmdList.createShaderResourceView(
        instDataBuf.get(),
        rhi::view::ViewDesc::createBufferSRV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(sizeof(GpuSceneInstanceData))
            .setNumElements(kMaxProbeInst)
            .asViewDesc()
    );
    const rhi::view::ShaderResourceViewRef worldSrv = cmdList.createShaderResourceView(
        worldBuf.get(),
        rhi::view::ViewDesc::createBufferSRV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(sizeof(rendercore::PackedTransform3x4))
            .setNumElements(kMaxProbeInst)
            .asViewDesc()
    );
    const rhi::view::ShaderResourceViewRef matSrv = cmdList.createShaderResourceView(
        matBuf.get(),
        rhi::view::ViewDesc::createBufferSRV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(sizeof(GpuMaterial))
            .setNumElements(16u)
            .asViewDesc()
    );
    const rhi::view::UnorderedAccessViewRef outUav = cmdList.createUnorderedAccessView(
        outBuf.get(),
        rhi::view::ViewDesc::createBufferUAV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(sizeof(RayHitEvalOutputGpu))
            .setNumElements(1u)
            .asViewDesc()
    );

    const rhi::shader::ShaderHash hash{};
    const rhi::shader::ComputeShaderRef probeCS = rhi->createComputeShader(
        compileTestShader(
            "/Engine/RendererTests/pathtracing/RayHitFetchProbe.hlsl",
            "mainCS",
            rhi::shader::ShaderFrequency::Compute,
            shaderc::ShaderModel::SM_6_6
        ),
        hash
    );
    ASSERT_TRUE(probeCS.isValid());
    const rhi::pipeline::ComputePipelineStateRef probePSO = rhi->createComputePipelineState(probeCS.get());
    ASSERT_TRUE(probePSO.isValid());

    const GeometryPoolBdaGpu poolBda = captureGeometryPoolBda(resources.getGeometryPool());

    // 1. ADD two instances: A at (-2, 0, 3), B at (+2, 0, 3).
    RenderInstanceDesc descA{};
    descA.mesh = quadMesh;
    descA.materials = gp::ConstVectorView<MaterialHandle>(&defaultMat, 1u);
    descA.worldFromLocal = makeTranslation(-2.0f, 0.0f, 3.0f);
    const RenderInstanceHandle handleA = renderScene.addInstance(descA);

    RenderInstanceDesc descB = descA;
    descB.worldFromLocal = makeTranslation(2.0f, 0.0f, 3.0f);
    const RenderInstanceHandle handleB = renderScene.addInstance(descB);
    ASSERT_TRUE(handleA.isValid() && handleB.isValid());

    gpuScene.sync(renderScene, resources);
    ASSERT_TRUE(rtScene.syncFromScene(renderScene, gpuScene, resources, cmdList));
    EXPECT_EQ(rtScene.getCachedBlasCount(), 1u);
    EXPECT_EQ(rtScene.getActiveInstanceCount(), 2u);
    ASSERT_NE(rtScene.getTlasBindlessIndex(), 0xFFFFFFFFu);

    uploadGpuSceneMirrorsToGpu(gpuScene, rtScene, cmdList, instDataBuf.get(), worldBuf.get(), matBuf.get());

    RayHitTestParamsGpu params{};
    params.poolBda = poolBda;
    params.tlasIndex = rtScene.getTlasBindlessIndex();
    params.rayDir[0] = 0.0f;
    params.rayDir[1] = 0.0f;
    params.rayDir[2] = 1.0f;

    params.rayOrigin[0] = -2.0f;
    params.rayOrigin[1] = 0.0f;
    params.rayOrigin[2] = 0.0f;
    const RayHitEvalOutputGpu hitA = traceRayProbe(
        cmdList,
        probeCS.get(),
        probePSO.get(),
        params,
        instSrv.get(),
        worldSrv.get(),
        matSrv.get(),
        outBuf.get(),
        outUav.get()
    );
    EXPECT_EQ(hitA.hit, 1u);
    EXPECT_EQ(hitA.instanceId, 0u);
    EXPECT_NEAR(hitA.tHit, 3.0f, 1e-3f);

    params.rayOrigin[0] = 2.0f;
    const RayHitEvalOutputGpu hitB = traceRayProbe(
        cmdList,
        probeCS.get(),
        probePSO.get(),
        params,
        instSrv.get(),
        worldSrv.get(),
        matSrv.get(),
        outBuf.get(),
        outUav.get()
    );
    EXPECT_EQ(hitB.hit, 1u);
    EXPECT_EQ(hitB.instanceId, 1u);
    EXPECT_NEAR(hitB.tHit, 3.0f, 1e-3f);

    // 2. MOVE A from (-2, 0, 3) to (0, 0, 4).
    renderScene.beginFrame();
    const math::Matrix3x4F movedA = makeTranslation(0.0f, 0.0f, 4.0f);
    renderScene.updateInstanceTransforms(
        gp::ConstVectorView<RenderInstanceHandle>(&handleA, 1u), gp::ConstVectorView<math::Matrix3x4F>(&movedA, 1u)
    );
    gpuScene.sync(renderScene, resources);
    ASSERT_TRUE(rtScene.syncFromScene(renderScene, gpuScene, resources, cmdList));
    uploadGpuSceneMirrorsToGpu(gpuScene, rtScene, cmdList, instDataBuf.get(), worldBuf.get(), matBuf.get());

    params.tlasIndex = rtScene.getTlasBindlessIndex();
    params.rayOrigin[0] = -2.0f;
    const RayHitEvalOutputGpu missOldA = traceRayProbe(
        cmdList,
        probeCS.get(),
        probePSO.get(),
        params,
        instSrv.get(),
        worldSrv.get(),
        matSrv.get(),
        outBuf.get(),
        outUav.get()
    );
    EXPECT_EQ(missOldA.hit, 0u);

    params.rayOrigin[0] = 0.0f;
    const RayHitEvalOutputGpu hitMovedA = traceRayProbe(
        cmdList,
        probeCS.get(),
        probePSO.get(),
        params,
        instSrv.get(),
        worldSrv.get(),
        matSrv.get(),
        outBuf.get(),
        outUav.get()
    );
    EXPECT_EQ(hitMovedA.hit, 1u);
    EXPECT_EQ(hitMovedA.instanceId, 0u);
    EXPECT_NEAR(hitMovedA.tHit, 4.0f, 1e-3f);

    // 3. REMOVE A -> B swap-moves into GpuScene slot 0.
    renderScene.beginFrame();
    renderScene.removeInstance(handleA);
    gpuScene.sync(renderScene, resources);
    ASSERT_TRUE(rtScene.syncFromScene(renderScene, gpuScene, resources, cmdList));
    EXPECT_EQ(rtScene.getActiveInstanceCount(), 1u);
    uploadGpuSceneMirrorsToGpu(gpuScene, rtScene, cmdList, instDataBuf.get(), worldBuf.get(), matBuf.get());

    params.tlasIndex = rtScene.getTlasBindlessIndex();
    params.rayOrigin[0] = 2.0f;
    const RayHitEvalOutputGpu hitBAfterRemove = traceRayProbe(
        cmdList,
        probeCS.get(),
        probePSO.get(),
        params,
        instSrv.get(),
        worldSrv.get(),
        matSrv.get(),
        outBuf.get(),
        outUav.get()
    );
    EXPECT_EQ(hitBAfterRemove.hit, 1u);
    EXPECT_EQ(hitBAfterRemove.instanceId, 0u);

    rtScene.release();
    gpuScene.release();
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u);
}

TEST(RayTracingSceneTest, MultiSectionMeshGetsOneTlasInstanceAndTheNextInstanceKeepsItsSlot)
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

    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    GpuResourceManager resources{};
    RenderScene renderScene{};
    GpuScene gpuScene{};
    ASSERT_TRUE(gpuScene.initialize());
    RayTracingSceneManager rtScene{};

    const MeshHandle splitMesh = createTwoSectionQuadMesh(resources);
    const MeshHandle quadMesh = createUnitQuadMesh(resources, { 0.0f, 0.0f, -1.0f }, { 1.0f, 0.0f, 0.0f });
    ASSERT_TRUE(splitMesh.isValid() && quadMesh.isValid());
    const MaterialHandle defaultMat = resources.getDefaultMaterial();

    RenderInstanceDesc descA{};
    descA.mesh = splitMesh;
    descA.materials = gp::ConstVectorView<MaterialHandle>(&defaultMat, 1u);
    descA.worldFromLocal = makeTranslation(-2.0f, 0.0f, 3.0f);
    RenderInstanceDesc descB = descA;
    descB.mesh = quadMesh;
    descB.worldFromLocal = makeTranslation(2.0f, 0.0f, 3.0f);
    ASSERT_TRUE(renderScene.addInstance(descA).isValid());
    ASSERT_TRUE(renderScene.addInstance(descB).isValid());

    gpuScene.sync(renderScene, resources);
    ASSERT_EQ(gpuScene.getInstanceCount(), 3u);
    ASSERT_TRUE(rtScene.syncFromScene(renderScene, gpuScene, resources, cmdList));

    // One TLAS instance per scene instance: the BLAS holds every section, so one per section would stack copies.
    EXPECT_EQ(rtScene.getCachedBlasCount(), 2u);
    EXPECT_EQ(rtScene.getActiveInstanceCount(), 2u);

    rtScene.release();
    gpuScene.release();
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u);
}

TEST(RayTracingSceneTest, HitsResolveLod0SectionsWhileTheRasterDrawsAnotherLod)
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

    const MeshHandle lodMesh = createTwoLodTwoSectionQuadMesh(resources);
    ASSERT_TRUE(lodMesh.isValid());
    const MaterialHandle defaultMat = resources.getDefaultMaterial();
    RenderInstanceDesc desc{};
    desc.mesh = lodMesh;
    desc.materials = gp::ConstVectorView<MaterialHandle>(&defaultMat, 1u);
    desc.worldFromLocal = makeTranslation(0.0f, 0.0f, 3.0f);
    ASSERT_TRUE(renderScene.addInstance(desc).isValid());

    // The raster draws LOD 1 in both draw slots.
    gpuScene.sync(renderScene, resources);
    const Float32 cameraPosition[3] = { 0.0f, 0.0f, 0.0f };
    gpuScene.updateLodSelection(renderScene, resources, cameraPosition, 0.57735f, 720u, 1.0f, true, 1);
    ASSERT_EQ(gpuScene.getInstanceCount(), 2u);
    ASSERT_TRUE(rtScene.syncFromScene(renderScene, gpuScene, resources, cmdList));

    // Rays see LOD 0: each slot holds its LOD 0 section, 6 indices and 4 vertices before the raster's LOD 1 data.
    const gp::ConstVectorView<GpuSceneInstanceData> hitInstances = rtScene.getHitInstances();
    ASSERT_EQ(hitInstances.size(), 2u);
    for (UInt32 slot = 0u; slot < 2u; ++slot)
    {
        const GpuSceneInstanceData& raster = gpuScene.getInstance(slot).instanceData;
        EXPECT_EQ(hitInstances[slot].firstIndex + 6u, raster.firstIndex);
        EXPECT_EQ(hitInstances[slot].vertexOffsets[0] + 4u, raster.vertexOffsets[0]);
        EXPECT_EQ(hitInstances[slot].vertexOffsets[1] + 4u, raster.vertexOffsets[1]);
    }
    EXPECT_EQ(hitInstances[1].firstIndex, hitInstances[0].firstIndex + 3u);

    rhi::resource::BufferCreateDesc instDesc = rhi::resource::BufferCreateDesc::createStructured(
        "RtLodProbeInstData", 2u * static_cast<UInt32>(sizeof(GpuSceneInstanceData)), sizeof(GpuSceneInstanceData)
    );
    instDesc.usage |= rhi::resource::BufferUsageFlags::KeepCPUAccessible;
    instDesc.initialState = rhi::sync::ResourceAccess::SRVCompute;
    const rhi::resource::BufferRef instDataBuf = cmdList.createBuffer(instDesc);
    rhi::resource::BufferCreateDesc worldDesc = rhi::resource::BufferCreateDesc::createStructured(
        "RtLodProbeWorld",
        2u * static_cast<UInt32>(sizeof(rendercore::PackedTransform3x4)),
        sizeof(rendercore::PackedTransform3x4)
    );
    worldDesc.usage |= rhi::resource::BufferUsageFlags::KeepCPUAccessible;
    worldDesc.initialState = rhi::sync::ResourceAccess::SRVCompute;
    const rhi::resource::BufferRef worldBuf = cmdList.createBuffer(worldDesc);
    rhi::resource::BufferCreateDesc matDesc = rhi::resource::BufferCreateDesc::createStructured(
        "RtLodProbeMats", 16u * static_cast<UInt32>(sizeof(GpuMaterial)), sizeof(GpuMaterial)
    );
    matDesc.usage |= rhi::resource::BufferUsageFlags::KeepCPUAccessible;
    matDesc.initialState = rhi::sync::ResourceAccess::SRVCompute;
    const rhi::resource::BufferRef matBuf = cmdList.createBuffer(matDesc);
    rhi::resource::BufferCreateDesc outDesc = rhi::resource::BufferCreateDesc::createStructured(
        "RtLodProbeOut", sizeof(RayHitEvalOutputGpu), sizeof(RayHitEvalOutputGpu)
    );
    outDesc.usage |=
        rhi::resource::BufferUsageFlags::UnorderedAccess | rhi::resource::BufferUsageFlags::KeepCPUAccessible;
    outDesc.initialState = rhi::sync::ResourceAccess::UAVCompute;
    const rhi::resource::BufferRef outBuf = cmdList.createBuffer(outDesc);

    const rhi::view::ShaderResourceViewRef instSrv = cmdList.createShaderResourceView(
        instDataBuf.get(),
        rhi::view::ViewDesc::createBufferSRV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(sizeof(GpuSceneInstanceData))
            .setNumElements(2u)
            .asViewDesc()
    );
    const rhi::view::ShaderResourceViewRef worldSrv = cmdList.createShaderResourceView(
        worldBuf.get(),
        rhi::view::ViewDesc::createBufferSRV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(sizeof(rendercore::PackedTransform3x4))
            .setNumElements(2u)
            .asViewDesc()
    );
    const rhi::view::ShaderResourceViewRef matSrv = cmdList.createShaderResourceView(
        matBuf.get(),
        rhi::view::ViewDesc::createBufferSRV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(sizeof(GpuMaterial))
            .setNumElements(16u)
            .asViewDesc()
    );
    const rhi::view::UnorderedAccessViewRef outUav = cmdList.createUnorderedAccessView(
        outBuf.get(),
        rhi::view::ViewDesc::createBufferUAV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(sizeof(RayHitEvalOutputGpu))
            .setNumElements(1u)
            .asViewDesc()
    );
    const rhi::shader::ShaderHash hash{};
    const rhi::shader::ComputeShaderRef probeCS = rhi->createComputeShader(
        compileTestShader(
            "/Engine/RendererTests/pathtracing/RayHitFetchProbe.hlsl",
            "mainCS",
            rhi::shader::ShaderFrequency::Compute,
            shaderc::ShaderModel::SM_6_6
        ),
        hash
    );
    ASSERT_TRUE(probeCS.isValid());
    const rhi::pipeline::ComputePipelineStateRef probePSO = rhi->createComputePipelineState(probeCS.get());
    ASSERT_TRUE(probePSO.isValid());
    uploadGpuSceneMirrorsToGpu(gpuScene, rtScene, cmdList, instDataBuf.get(), worldBuf.get(), matBuf.get());

    RayHitTestParamsGpu params{};
    params.poolBda = captureGeometryPoolBda(resources.getGeometryPool());
    params.tlasIndex = rtScene.getTlasBindlessIndex();
    params.rayDir[2] = 1.0f;

    // Section 0 is the triangle below the quad's diagonal, section 1 the one above it.
    const Float32 sectionProbeY[2] = { -0.25f, 0.25f };
    const Float32 sectionProbeX[2] = { 0.25f, -0.25f };
    for (UInt32 s = 0u; s < 2u; ++s)
    {
        params.rayOrigin[0] = sectionProbeX[s];
        params.rayOrigin[1] = sectionProbeY[s];
        const RayHitEvalOutputGpu hit = traceRayProbe(
            cmdList,
            probeCS.get(),
            probePSO.get(),
            params,
            instSrv.get(),
            worldSrv.get(),
            matSrv.get(),
            outBuf.get(),
            outUav.get()
        );
        EXPECT_EQ(hit.hit, 1u);
        EXPECT_EQ(hit.instanceId, s);
        EXPECT_EQ(hit.primitiveId, 0u);
        EXPECT_NEAR(hit.worldNormalRoughness[2], -1.0f, 1e-2f);
    }

    rtScene.release();
    gpuScene.release();
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u);
}

TEST(RayHitFetchTest, PrimaryRayTracedAlbedoAndNormalMatchVisibilityBuffer)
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

    // Build a quad with a tilted normal (0, 0.6, -0.8) and tangent (1, 0, 0).
    const math::Vector3<Float32> expectedNormal{ 0.0f, 0.6f, -0.8f };
    const math::Vector3<Float32> expectedTangent{ 1.0f, 0.0f, 0.0f };
    const MeshHandle quadMesh = createUnitQuadMesh(resources, expectedNormal, expectedTangent);
    ASSERT_TRUE(quadMesh.isValid());

    // Create a 2x2 RGBA8 solid texture (204, 128, 102, 255) ~= (0.8, 0.502, 0.4, 1.0) in linear UNorm.
    const UInt8 texels[16] = {
        204u, 128u, 102u, 255u, 204u, 128u, 102u, 255u, 204u, 128u, 102u, 255u, 204u, 128u, 102u, 255u,
    };
    rendercore::TextureLayoutHeader texLayout{};
    texLayout.width = 2u;
    texLayout.height = 2u;
    texLayout.depthOrArraySize = 1u;
    texLayout.mipCount = 1u;
    texLayout.format = rhi::PixelFormat::R8G8B8A8_UNorm;
    texLayout.dimension = rendercore::TextureDimension::Texture2D;
    TextureUploadDesc texUpload{};
    texUpload.layout = texLayout;
    const gp::ConstVectorView<UInt8> mip0(texels, sizeof(texels));
    texUpload.mips = gp::ConstVectorView<gp::ConstVectorView<UInt8>>(&mip0, 1u);
    const TextureHandle albedoTex = resources.createTexture(texUpload);
    ASSERT_TRUE(albedoTex.isValid());

    MaterialDesc matDescIn{};
    matDescIn.baseColorTexture = albedoTex;
    matDescIn.baseColorFactor[0] = 0.5f;
    matDescIn.baseColorFactor[1] = 0.8f;
    matDescIn.baseColorFactor[2] = 1.0f;
    matDescIn.baseColorFactor[3] = 1.0f;
    matDescIn.metallicFactor = 0.35f;
    matDescIn.roughnessFactor = 0.45f;
    matDescIn.occlusionStrength = 0.90f;
    const MaterialHandle matHandle = resources.createMaterial(matDescIn);
    ASSERT_TRUE(matHandle.isValid());

    const rhi::pipeline::SamplerStateRef linearSampler = rhi->createSamplerState(rhi::pipeline::SamplerStateDesc{});
    ASSERT_TRUE(linearSampler.isValid());

    RenderInstanceDesc instDescIn{};
    instDescIn.mesh = quadMesh;
    instDescIn.materials = gp::ConstVectorView<MaterialHandle>(&matHandle, 1u);
    instDescIn.worldFromLocal = makeTranslation(0.0f, 0.0f, 2.0f);
    ASSERT_TRUE(renderScene.addInstance(instDescIn).isValid());

    gpuScene.sync(renderScene, resources);
    ASSERT_TRUE(rtScene.syncFromScene(renderScene, gpuScene, resources, cmdList));

    // Create probe buffers & views.
    rhi::resource::BufferCreateDesc instDesc = rhi::resource::BufferCreateDesc::createStructured(
        "RayHitInstData", sizeof(GpuSceneInstanceData), sizeof(GpuSceneInstanceData)
    );
    instDesc.usage |= rhi::resource::BufferUsageFlags::KeepCPUAccessible;
    instDesc.initialState = rhi::sync::ResourceAccess::SRVCompute;
    const rhi::resource::BufferRef instDataBuf = cmdList.createBuffer(instDesc);

    rhi::resource::BufferCreateDesc worldDesc = rhi::resource::BufferCreateDesc::createStructured(
        "RayHitWorld", sizeof(rendercore::PackedTransform3x4), sizeof(rendercore::PackedTransform3x4)
    );
    worldDesc.usage |= rhi::resource::BufferUsageFlags::KeepCPUAccessible;
    worldDesc.initialState = rhi::sync::ResourceAccess::SRVCompute;
    const rhi::resource::BufferRef worldBuf = cmdList.createBuffer(worldDesc);

    rhi::resource::BufferCreateDesc matBufDesc = rhi::resource::BufferCreateDesc::createStructured(
        "RayHitMats", 8u * static_cast<UInt32>(sizeof(GpuMaterial)), sizeof(GpuMaterial)
    );
    matBufDesc.usage |= rhi::resource::BufferUsageFlags::KeepCPUAccessible;
    matBufDesc.initialState = rhi::sync::ResourceAccess::SRVCompute;
    const rhi::resource::BufferRef matBuf = cmdList.createBuffer(matBufDesc);

    rhi::resource::BufferCreateDesc outDesc = rhi::resource::BufferCreateDesc::createStructured(
        "RayHitOut", sizeof(RayHitEvalOutputGpu), sizeof(RayHitEvalOutputGpu)
    );
    outDesc.usage |=
        rhi::resource::BufferUsageFlags::UnorderedAccess | rhi::resource::BufferUsageFlags::KeepCPUAccessible;
    outDesc.initialState = rhi::sync::ResourceAccess::UAVCompute;
    const rhi::resource::BufferRef outBuf = cmdList.createBuffer(outDesc);

    uploadGpuSceneMirrorsToGpu(gpuScene, rtScene, cmdList, instDataBuf.get(), worldBuf.get(), matBuf.get());

    const rhi::view::ShaderResourceViewRef instSrv = cmdList.createShaderResourceView(
        instDataBuf.get(),
        rhi::view::ViewDesc::createBufferSRV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(sizeof(GpuSceneInstanceData))
            .setNumElements(1u)
            .asViewDesc()
    );
    const rhi::view::ShaderResourceViewRef worldSrv = cmdList.createShaderResourceView(
        worldBuf.get(),
        rhi::view::ViewDesc::createBufferSRV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(sizeof(rendercore::PackedTransform3x4))
            .setNumElements(1u)
            .asViewDesc()
    );
    const rhi::view::ShaderResourceViewRef matSrv = cmdList.createShaderResourceView(
        matBuf.get(),
        rhi::view::ViewDesc::createBufferSRV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(sizeof(GpuMaterial))
            .setNumElements(8u)
            .asViewDesc()
    );
    const rhi::view::UnorderedAccessViewRef outUav = cmdList.createUnorderedAccessView(
        outBuf.get(),
        rhi::view::ViewDesc::createBufferUAV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(sizeof(RayHitEvalOutputGpu))
            .setNumElements(1u)
            .asViewDesc()
    );

    const rhi::shader::ShaderHash hash{};
    const rhi::shader::ComputeShaderRef probeCS = rhi->createComputeShader(
        compileTestShader(
            "/Engine/RendererTests/pathtracing/RayHitFetchProbe.hlsl",
            "mainCS",
            rhi::shader::ShaderFrequency::Compute,
            shaderc::ShaderModel::SM_6_6
        ),
        hash
    );
    ASSERT_TRUE(probeCS.isValid());
    const rhi::pipeline::ComputePipelineStateRef probePSO = rhi->createComputePipelineState(probeCS.get());
    ASSERT_TRUE(probePSO.isValid());

    RayHitTestParamsGpu params{};
    params.poolBda = captureGeometryPoolBda(resources.getGeometryPool());
    params.rayOrigin[0] = 0.0f;
    params.rayOrigin[1] = 0.0f;
    params.rayOrigin[2] = 0.0f;
    params.tlasIndex = rtScene.getTlasBindlessIndex();
    params.rayDir[0] = 0.0f;
    params.rayDir[1] = 0.0f;
    params.rayDir[2] = 1.0f;
    params.samplerIndex = linearSampler->getBindlessHandle().getIndex();

    const RayHitEvalOutputGpu res = traceRayProbe(
        cmdList,
        probeCS.get(),
        probePSO.get(),
        params,
        instSrv.get(),
        worldSrv.get(),
        matSrv.get(),
        outBuf.get(),
        outUav.get()
    );

    ASSERT_EQ(res.hit, 1u);
    EXPECT_EQ(res.instanceId, 0u);
    EXPECT_NEAR(res.tHit, 2.0f, 1e-3f);

    // Primary ray-traced albedo = baseColorFactor * bindless texture sample (exact parity with Visibility Buffer).
    const Float32 expR = 0.5f * (204.0f / 255.0f);
    const Float32 expG = 0.8f * (128.0f / 255.0f);
    const Float32 expB = 1.0f * (102.0f / 255.0f);
    EXPECT_NEAR(res.albedoAlpha[0], expR, 1e-2f);
    EXPECT_NEAR(res.albedoAlpha[1], expG, 1e-2f);
    EXPECT_NEAR(res.albedoAlpha[2], expB, 1e-2f);
    EXPECT_NEAR(res.albedoAlpha[3], 1.0f, 1e-2f);

    // Primary ray-traced world normal matches packed octahedral tangent-frame normal from Visibility Buffer.
    EXPECT_NEAR(res.worldNormalRoughness[0], expectedNormal.x, 1e-2f);
    EXPECT_NEAR(res.worldNormalRoughness[1], expectedNormal.y, 1e-2f);
    EXPECT_NEAR(res.worldNormalRoughness[2], expectedNormal.z, 1e-2f);
    EXPECT_NEAR(res.worldNormalRoughness[3], 0.45f, 1e-3f);

    // Center of [-0.5, +0.5]^2 quad -> UV = (0.5, 0.5), metallic = 0.35, ao = 0.90.
    EXPECT_NEAR(res.uvMetallicAo[0], 0.5f, 1e-2f);
    EXPECT_NEAR(res.uvMetallicAo[1], 0.5f, 1e-2f);
    EXPECT_NEAR(res.uvMetallicAo[2], 0.35f, 1e-3f);
    EXPECT_NEAR(res.uvMetallicAo[3], 0.90f, 1e-3f);

    rtScene.release();
    gpuScene.release();
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u);
}

}   // namespace gp::renderer::tests
