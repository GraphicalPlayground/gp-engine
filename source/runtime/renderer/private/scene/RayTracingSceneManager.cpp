// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "scene/RayTracingSceneManager.hpp"
#include "commands/CommandListImmediate.hpp"
#include "device/DynamicRHI.hpp"
#include "device/RHIGlobals.hpp"
#include "geometry/VertexStreams.hpp"
#include "memory/Memory.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "resources/GeometryPool.hpp"
#include "resources/GpuResourceManager.hpp"
#include "scene/GpuScene.hpp"
#include "scene/RenderScene.hpp"
#include "sync/TransitionDesc.hpp"

namespace gp::renderer
{

namespace
{

[[nodiscard]] UInt64 meshHandleKey(const MeshHandle handle) noexcept
{
    return (static_cast<UInt64>(handle.generation) << 32u) | static_cast<UInt64>(handle.index);
}

}   // namespace

RayTracingSceneManager::~RayTracingSceneManager() noexcept
{
    release();
}

void RayTracingSceneManager::release() noexcept
{
    m_blasCache.clear();
    m_cpuInstances.clear();
    m_prevCpuInstances.clear();
    m_tlas.reset();
    m_instanceBuffer.reset();
    m_scratchBuffer.reset();
    m_hitInstances.clear();
    m_uploadedHitInstances.clear();
    m_hitInstanceBuffer.reset();
    m_hitInstanceCapacity = 0u;
    m_tlasCapacity = 0u;
    m_scratchCapacity = 0u;
    m_tlasInBvhRead = false;
}

void RayTracingSceneManager::evictMeshBlas(const MeshHandle meshHandle) noexcept
{
    if (!meshHandle.isValid())
    {
        return;
    }
    m_blasCache.erase(meshHandleKey(meshHandle));
}

UInt64 RayTracingSceneManager::getTotalBlasBytes() const noexcept
{
    UInt64 totalBytes = 0ULL;
    for (const auto& [key, entry]: m_blasCache)
    {
        static_cast<void>(key);
        totalBytes += entry.compactedBytes;
    }
    return totalBytes;
}

const CachedMeshBlas* RayTracingSceneManager::findCachedBlas(const MeshHandle meshHandle) const noexcept
{
    if (!meshHandle.isValid())
    {
        return nullptr;
    }
    return m_blasCache.findPtr(meshHandleKey(meshHandle));
}

bool RayTracingSceneManager::ensureScratchBuffer(
    const UInt64 requiredBytes, rhi::command::CommandListImmediate& cmdList
) noexcept
{
    const UInt64 padded = requiredBytes + 4096u;
    if (m_scratchBuffer.isValid() && (m_scratchCapacity >= padded))
    {
        return true;
    }

    const UInt64 newCap = (m_scratchCapacity > 0u) ? gp::math::max(m_scratchCapacity * 2u, padded) : padded;
    rhi::resource::BufferCreateDesc desc = rhi::resource::BufferCreateDesc::create(
        "RayTracingScene.Scratch",
        static_cast<UInt32>(newCap),
        0u,
        rhi::resource::BufferUsageFlags::RayTracingScratch | rhi::resource::BufferUsageFlags::ShaderDeviceAddress
    );
    desc.initialState = rhi::sync::ResourceAccess::UAVCompute;
    m_scratchBuffer = cmdList.createBuffer(desc);
    if (!m_scratchBuffer.isValid())
    {
        m_scratchCapacity = 0u;
        return false;
    }
    m_scratchCapacity = newCap;
    return true;
}

bool RayTracingSceneManager::ensureTlasCapacity(
    const UInt32 requiredInstances, rhi::command::CommandListImmediate& cmdList
) noexcept
{
    const UInt32 minCap = (requiredInstances > 0u) ? requiredInstances : 1u;
    if (m_tlas.isValid() && m_instanceBuffer.isValid() && (m_tlasCapacity >= minCap))
    {
        return true;
    }

    rhi::DynamicRHI* const rhi = rhi::getDynamicRHI();
    if (rhi == nullptr || !rhi::getRHIGlobals().rayTracing.supported)
    {
        return false;
    }

    UInt32 newCap = (m_tlasCapacity > 0u) ? m_tlasCapacity : 64u;
    while (newCap < minCap)
    {
        newCap *= 2u;
    }

    rhi::resource::RayTracingSceneInitializer tlasInit{};
    tlasInit.debugName = gp::Name("RayTracingScene.TLAS");
    tlasInit.buildFlags =
        rhi::resource::RayTracingBuildFlags::FastTrace | rhi::resource::RayTracingBuildFlags::AllowUpdate;
    tlasInit.maxInstances = newCap;

    rhi::resource::RayTracingSceneRef newTlas = rhi->createRayTracingScene(tlasInit);
    if (!newTlas.isValid())
    {
        return false;
    }

    const UInt32 instBytes = newCap * static_cast<UInt32>(sizeof(rhi::resource::RayTracingInstanceDesc));
    rhi::resource::BufferCreateDesc instDesc = rhi::resource::BufferCreateDesc::create(
        "RayTracingScene.Instances",
        instBytes,
        static_cast<UInt32>(sizeof(rhi::resource::RayTracingInstanceDesc)),
        rhi::resource::BufferUsageFlags::StructuredBuffer | rhi::resource::BufferUsageFlags::ShaderDeviceAddress |
            rhi::resource::BufferUsageFlags::KeepCPUAccessible
    );
    instDesc.initialState = rhi::sync::ResourceAccess::BVHRead;
    rhi::resource::BufferRef newInstBuf = cmdList.createBuffer(instDesc);
    if (!newInstBuf.isValid())
    {
        return false;
    }

    m_tlas = std::move(newTlas);
    m_instanceBuffer = std::move(newInstBuf);
    m_tlasCapacity = newCap;
    m_tlasInBvhRead = false;
    return true;
}

const CachedMeshBlas* RayTracingSceneManager::ensureMeshBlas(
    const MeshHandle meshHandle, const GpuResourceManager& resources, rhi::command::CommandListImmediate& cmdList
) noexcept
{
    if (!meshHandle.isValid())
    {
        return nullptr;
    }

    const UInt64 key = meshHandleKey(meshHandle);
    if (const auto it = m_blasCache.find(key); it != m_blasCache.end())
    {
        return &it->second;
    }

    const GpuMesh& mesh = resources.getMesh(meshHandle);
    if (!mesh.ready || !mesh.geometry.isValid() || mesh.lods.isEmpty())
    {
        return nullptr;
    }

    // Build the BLAS from the cooked RT fallback LOD (`MeshLayoutHeader::rtFallbackLodIndex`, defaulting to LOD 0),
    // one geometry per section: `CommittedGeometryIndex()` picks the section's hit entry and
    // `CommittedPrimitiveIndex()` counts from that section's first index, as `RayHitFetch.hlsli` expects.
    UInt32 proxyLodIndex = 0u;
    if ((mesh.layout.rtFallbackLodIndex < mesh.lods.size()) &&
        (mesh.lods[mesh.layout.rtFallbackLodIndex].indexCount >= 3u) &&
        (mesh.lods[mesh.layout.rtFallbackLodIndex].vertexCount > 0u))
    {
        proxyLodIndex = static_cast<UInt32>(mesh.layout.rtFallbackLodIndex);
    }
    const rendercore::MeshLod& proxyLod = mesh.lods[proxyLodIndex];
    if ((proxyLod.indexCount < 3u) || (proxyLod.vertexCount == 0u))
    {
        return nullptr;
    }

    const GeometryPool& pool = resources.getGeometryPool();
    rhi::resource::Buffer* const posBuf = pool.getBuffer(GeometryArena::Position);
    const bool useIndex16 = (mesh.layout.indexFormat == rendercore::IndexFormat::UInt16);
    rhi::resource::Buffer* const idxBuf = pool.getBuffer(useIndex16 ? GeometryArena::Index16 : GeometryArena::Index32);
    if ((posBuf == nullptr) || (idxBuf == nullptr))
    {
        return nullptr;
    }

    const UInt32 posBaseElem =
        mesh.geometry.streamTable.vertexOffsets[static_cast<UInt32>(rendercore::VertexStream::Position)] +
        proxyLod.firstVertex;
    const UInt32 idxStride = useIndex16 ? 2u : 4u;

    CachedMeshBlas entry{};
    entry.proxyLodIndex = proxyLodIndex;
    entry.primitiveCount = proxyLod.indexCount / 3u;

    rhi::DynamicRHI* const rhi = rhi::getDynamicRHI();
    if ((rhi != nullptr) && rhi::getRHIGlobals().rayTracing.supported)
    {
        rhi::resource::RayTracingGeometryInitializer blasInit{};
        blasInit.debugName = gp::Name("RayTracingScene.ProxyBLAS");
        blasInit.buildFlags =
            rhi::resource::RayTracingBuildFlags::FastTrace | rhi::resource::RayTracingBuildFlags::AllowCompaction;

        for (UInt32 s = 0u; s < proxyLod.sectionCount; ++s)
        {
            const rendercore::MeshSection& section = mesh.sections[proxyLod.firstSection + s];
            rhi::resource::RayTracingGeometrySegment seg{};
            seg.vertexBuffer = posBuf;
            seg.vertexBufferOffset = static_cast<UInt64>(posBaseElem) * 12u;
            seg.vertexStride = 12u;
            seg.vertexCount = proxyLod.vertexCount;
            seg.vertexFormat = rhi::PixelFormat::R32G32B32_Float;
            seg.indexBuffer = idxBuf;
            seg.indexBufferOffset =
                static_cast<UInt64>(mesh.geometry.streamTable.indexOffset + section.firstIndex) * idxStride;
            seg.indexStride = idxStride;
            seg.primitiveCount = section.indexCount / 3u;
            seg.flags = rhi::resource::RayTracingGeometryFlags::Opaque;
            blasInit.segments.pushBack(seg);
        }

        rhi::resource::RayTracingGeometryRef blas = rhi->createRayTracingGeometry(blasInit);
        if (!blas.isValid())
        {
            return nullptr;
        }
        if (!ensureScratchBuffer(blas->getSizeInfo().buildScratchSize, cmdList))
        {
            return nullptr;
        }

        const rhi::resource::RayTracingGeometryBuildParams buildParam{ blas.get(),
                                                                       rhi::resource::RayTracingBuildMode::Build,
                                                                       nullptr };
        cmdList.buildAccelerationStructures(
            gp::ConstVectorView<rhi::resource::RayTracingGeometryBuildParams>(&buildParam, 1u),
            m_scratchBuffer.get(),
            0u
        );
        cmdList.transition(
            rhi::sync::TransitionInfo(
                blas.get(), rhi::sync::ResourceAccess::BVHWrite, rhi::sync::ResourceAccess::BVHRead
            )
        );

        entry.originalBytes = blas->getSizeInBytes();
        entry.compactedBytes = entry.originalBytes;
        entry.deviceAddress = blas->getDeviceAddress();
        entry.blas = std::move(blas);
    }

    auto [it, inserted] = m_blasCache.emplace(key, std::move(entry));
    return &it->second;
}

bool RayTracingSceneManager::uploadHitInstances(
    const UInt32 capacity, rhi::command::CommandListImmediate& cmdList
) noexcept
{
    const UInt32 count = static_cast<UInt32>(m_hitInstances.size());
    const UInt32 minCapacity = gp::math::max(gp::math::max(capacity, count), 1u);
    const bool grew = !m_hitInstanceBuffer.isValid() || (m_hitInstanceCapacity < minCapacity);
    if (grew)
    {
        rhi::resource::BufferCreateDesc desc = rhi::resource::BufferCreateDesc::create(
            "RayTracingScene.HitInstances",
            minCapacity * static_cast<UInt32>(sizeof(GpuSceneInstanceData)),
            static_cast<UInt32>(sizeof(GpuSceneInstanceData)),
            rhi::resource::BufferUsageFlags::StructuredBuffer | rhi::resource::BufferUsageFlags::ShaderResource |
                rhi::resource::BufferUsageFlags::KeepCPUAccessible
        );
        desc.initialState = rhi::sync::ResourceAccess::SRVCompute;
        m_hitInstanceBuffer = cmdList.createBuffer(desc);
        m_hitInstanceCapacity = m_hitInstanceBuffer.isValid() ? minCapacity : 0u;
        m_uploadedHitInstances.clear();
        if (!m_hitInstanceBuffer.isValid())
        {
            return false;
        }
    }

    const USize bytes = static_cast<USize>(count) * sizeof(GpuSceneInstanceData);
    if (!grew && (m_uploadedHitInstances.size() == m_hitInstances.size()) &&
        (gp::memory::compareMemory(m_uploadedHitInstances.data(), m_hitInstances.data(), bytes) == 0))
    {
        return true;
    }
    if (count > 0u)
    {
        void* const dst = cmdList.lockBuffer(
            m_hitInstanceBuffer.get(), 0u, static_cast<UInt32>(bytes), rhi::resource::ResourceLockMode::WriteOnly
        );
        if (dst == nullptr)
        {
            return false;
        }
        gp::memory::copyMemory(dst, m_hitInstances.data(), bytes);
        cmdList.unlockBuffer(m_hitInstanceBuffer.get());
    }
    m_uploadedHitInstances.resize(count);
    gp::memory::copyMemory(m_uploadedHitInstances.data(), m_hitInstances.data(), bytes);
    return true;
}

bool RayTracingSceneManager::syncFromScene(
    const RenderScene& scene,
    const GpuScene& gpuScene,
    const GpuResourceManager& resources,
    rhi::command::CommandListImmediate& cmdList
) noexcept
{
    m_cpuInstances.clear();

    const UInt32 sceneInstCount = scene.getInstanceCount();
    const gp::ConstVectorView<RenderInstanceData> sceneData = scene.getInstanceData();

    const UInt32 gpuDrawCount = gpuScene.getInstanceCount();
    m_hitInstances.clear();
    m_hitInstances.resize(gpuDrawCount);

    for (UInt32 i = 0u; i < sceneInstCount; ++i)
    {
        // The GPU scene owns the instance -> draw slot mapping (one slot per section only for 32-bit indices):
        // recounting sections here drifts the custom index off the slot the hit shader reads.
        UInt32 firstDrawSlot = 0u;
        UInt32 drawCount = 0u;
        if (!gpuScene.findDrawRange(i, firstDrawSlot, drawCount))
        {
            continue;
        }

        const MeshHandle meshHandle = sceneData[i].mesh;
        const CachedMeshBlas* const cachedBlas = ensureMeshBlas(meshHandle, resources, cmdList);

        // Emit ONE TLAS instance per RenderScene mesh instance (the BLAS already contains the entire mesh;
        // duplicating it per section would stack N overlapping copies of the same geometry, e.g. 103x in Sponza!).
        if ((firstDrawSlot >= gpuDrawCount) || (cachedBlas == nullptr))
        {
            continue;
        }
        const GpuSceneInstance& gpuInst = gpuScene.getInstance(firstDrawSlot);
        if (gpuInst.instanceData.indexCount == 0u)
        {
            continue;
        }

        rhi::resource::RayTracingInstanceDesc desc{};
        static_assert(
            sizeof(desc.transform) == sizeof(gpuInst.worldFromLocal.rows),
            "PackedTransform3x4 must match VkTransformMatrixKHR (3x4 row-major float) layout."
        );
        gp::memory::copyMemory(desc.transform, gpuInst.worldFromLocal.rows, sizeof(desc.transform));
        desc.setCustomIndexAndMask(firstDrawSlot, 0xFFu);
        desc.setSbtOffsetAndFlags(0u, rhi::resource::RayTracingInstanceFlags::TriangleCullDisable);
        desc.accelerationStructureReference = cachedBlas->deviceAddress;
        m_cpuInstances.pushBack(desc);

        const UInt32 slotEnd = gp::math::min(firstDrawSlot + drawCount, gpuDrawCount);
        for (UInt32 slot = firstDrawSlot; slot < slotEnd; ++slot)
        {
            gpuScene.packLodInstanceData(
                scene, i, slot - firstDrawSlot, cachedBlas->proxyLodIndex, resources, m_hitInstances[slot]
            );
        }
    }

    if (m_cpuInstances.isEmpty() || !rhi::getRHIGlobals().rayTracing.supported)
    {
        return true;
    }
    if (!uploadHitInstances(gpuScene.getCapacity(), cmdList))
    {
        return false;
    }

    const UInt32 activeCount = static_cast<UInt32>(m_cpuInstances.size());
    // Skip TLAS lock + rebuild completely on static frames (zero CPU-GPU sync and 0.00 ms BVH overhead!).
    if (m_tlasInBvhRead && m_tlas.isValid() && (activeCount == static_cast<UInt32>(m_prevCpuInstances.size())) &&
        (gp::memory::compareMemory(
             m_cpuInstances.data(),
             m_prevCpuInstances.data(),
             static_cast<USize>(activeCount) * sizeof(rhi::resource::RayTracingInstanceDesc)
         ) == 0))
    {
        return true;
    }

    if (!ensureTlasCapacity(activeCount, cmdList))
    {
        return false;
    }
    if (!ensureScratchBuffer(m_tlas->getSizeInfo().buildScratchSize, cmdList))
    {
        return false;
    }

    const UInt32 uploadBytes = activeCount * static_cast<UInt32>(sizeof(rhi::resource::RayTracingInstanceDesc));
    void* const dst =
        cmdList.lockBuffer(m_instanceBuffer.get(), 0u, uploadBytes, rhi::resource::ResourceLockMode::WriteOnly);
    if (dst == nullptr)
    {
        return false;
    }
    gp::memory::copyMemory(dst, m_cpuInstances.data(), uploadBytes);
    cmdList.unlockBuffer(m_instanceBuffer.get());

    const bool canRefit = m_tlasInBvhRead && (activeCount == static_cast<UInt32>(m_prevCpuInstances.size()));
    if (m_tlasInBvhRead)
    {
        cmdList.transition(
            rhi::sync::TransitionInfo(
                m_tlas.get(), rhi::sync::ResourceAccess::BVHRead, rhi::sync::ResourceAccess::BVHWrite
            )
        );
    }

    const rhi::resource::RayTracingSceneBuildParams tlasBuild{ m_tlas.get(),
                                                               m_instanceBuffer.get(),
                                                               0u,
                                                               activeCount,
                                                               canRefit ? rhi::resource::RayTracingBuildMode::Update
                                                                        : rhi::resource::RayTracingBuildMode::Build };
    cmdList.buildRayTracingScene(tlasBuild, m_scratchBuffer.get(), 0u);
    cmdList.transition(
        rhi::sync::TransitionInfo(m_tlas.get(), rhi::sync::ResourceAccess::BVHWrite, rhi::sync::ResourceAccess::BVHRead)
    );
    m_prevCpuInstances.resize(activeCount);
    gp::memory::copyMemory(m_prevCpuInstances.data(), m_cpuInstances.data(), uploadBytes);
    m_tlasInBvhRead = true;
    return true;
}

}   // namespace gp::renderer
