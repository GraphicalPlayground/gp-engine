// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"        // IWYU pragma: keep
#include "containers/maps/Map.hpp"
#include "containers/views/VectorView.hpp"     // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "memory/pointers/RefCountedPtr.hpp"   // IWYU pragma: keep
#include "Renderer.hpp"
#include "resources/Buffer.hpp"                // IWYU pragma: keep
#include "resources/RayTracingAccelerationStructure.hpp"
#include "resources/RenderResourceHandles.hpp"
#include "scene/GpuScene.hpp"

namespace gp::rhi::command
{
class CommandListImmediate;
}   // namespace gp::rhi::command

namespace gp::renderer
{

class ClusterRayTracing;
class SkinningSceneExtension;
class GpuResourceManager;
class RenderScene;

/// @brief Cached bottom-level acceleration structure (BLAS) built from a mesh's coarsest/fallback LOD proxy.
struct CachedMeshBlas
{
    /// @brief Hardware BLAS handle (compacted when supported).
    rhi::resource::RayTracingGeometryRef blas{};
    /// @brief 64-bit GPU device address of `blas` (`0` on non-RT backends).
    UInt64 deviceAddress{ 0u };
    /// @brief Uncompacted BLAS byte size before compaction.
    UInt64 originalBytes{ 0u };
    /// @brief Final BLAS byte size after compaction (or equal to `originalBytes` when uncompacted).
    UInt64 compactedBytes{ 0u };
    /// @brief LOD index selected as the RT proxy (coarsest available LOD).
    UInt32 proxyLodIndex{ 0u };
    /// @brief Triangle primitive count built into the BLAS.
    UInt32 primitiveCount{ 0u };
};

/// @brief Manages compacted per-mesh micropolygon RT proxy BLASes and synchronizes the scene TLAS from `GpuScene`.
/// @details
///   - **Proxy BLASes:** builds one `FastTrace | AllowCompaction` BLAS per `MeshHandle` from cooked `Float32x3`
///     positions in `GeometryPool` using the coarsest available LOD (avoiding per-frame micro-triangle BLAS rebuilds).
///   - **Zero-conversion TLAS sync:** copies `GpuScene`'s row-major `PackedTransform3x4` directly into
///     `RayTracingInstanceDesc::transform` (`VkTransformMatrixKHR` layout) and stamps `instanceCustomIndex` with the
///     exact `GpuScene` instance/draw ID so hit shaders index `GpuScene` buffers directly.
/// @note Render thread only.
class GP_RENDERER_API RayTracingSceneManager final
{
public:
    /// @brief Constructs an empty ray-tracing scene manager.
    RayTracingSceneManager() noexcept = default;

    /// @brief Releases cached BLASes, TLAS, and scratch/instance buffers.
    ~RayTracingSceneManager() noexcept;

    RayTracingSceneManager(const RayTracingSceneManager&) = delete;
    RayTracingSceneManager& operator=(const RayTracingSceneManager&) = delete;
    RayTracingSceneManager(RayTracingSceneManager&&) = delete;
    RayTracingSceneManager& operator=(RayTracingSceneManager&&) = delete;

    /// @brief Ensures a coarse/fallback LOD proxy BLAS exists and is built for `meshHandle`.
    /// @param[in] meshHandle Target mesh handle in `resources`.
    /// @param[in] resources Owner of `GeometryPool` and `GpuMesh` metadata.
    /// @param[in,out] cmdList Immediate command list used to build and transition the BLAS.
    /// @param[in] useFullDetail True to build LOD 0 instead of the fallback LOD; a cached BLAS of the other LOD is
    ///            replaced.
    /// @return Pointer to the cached BLAS entry, or `nullptr` if mesh has no triangles or RT is unsupported.
    [[nodiscard]] const CachedMeshBlas* ensureMeshBlas(
        MeshHandle meshHandle,
        const GpuResourceManager& resources,
        rhi::command::CommandListImmediate& cmdList,
        const bool useFullDetail = false
    ) noexcept;

    /// @brief Evicts a cached mesh BLAS when the mesh is unloaded or replaced.
    /// @param[in] meshHandle Mesh handle to evict.
    void evictMeshBlas(MeshHandle meshHandle) noexcept;

    /// @brief Synchronizes the scene TLAS from `scene`, `gpuScene`, and `resources`, handling add/move/remove deltas.
    /// @details Ensures every referenced mesh has a built proxy BLAS, packs one `RayTracingInstanceDesc` per live
    ///          `GpuScene` draw slot with `instanceCustomIndex = drawId` and `transform = gpuInst.worldFromLocal`,
    ///          uploads the instance buffer, and rebuilds the hardware TLAS transitioning `BVHWrite -> BVHRead`.
    /// @param[in] scene CPU render scene providing per-instance `MeshHandle`s.
    /// @param[in] gpuScene Synchronized GPU Scene providing dense `PackedTransform3x4` and draw IDs.
    /// @param[in] resources Mesh and `GeometryPool` owner.
    /// @param[in,out] cmdList Immediate command list recording BLAS/TLAS builds and barriers.
    /// @param[in] clusterRayTracing Live virtual geometry cuts: a mesh with a ready cut traces it instead of its
    ///            fallback-LOD BLAS, and its hit records point at the cut's `Index32` range. Null: fallback only.
    /// @param[in] skinning Posed skinned instances: one with a built skinned BLAS traces it before any cut, and keeps
    ///            the TLAS refitting every frame. Null: skinned instances trace their bind-pose BLAS.
    /// @param[in] useFullDetail True to trace LOD 0 of every mesh instead of its fallback LOD (path tracing reference).
    /// @return True when the TLAS was built or updated cleanly (or 0 live instances).
    [[nodiscard]] bool syncFromScene(
        const RenderScene& scene,
        const GpuScene& gpuScene,
        const GpuResourceManager& resources,
        rhi::command::CommandListImmediate& cmdList,
        const ClusterRayTracing* const clusterRayTracing = nullptr,
        const SkinningSceneExtension* const skinning = nullptr,
        const bool useFullDetail = false
    ) noexcept;

    /// @brief Returns a counter that advances whenever the traced instances or their hit data change.
    /// @return Revision of the traced scene.
    [[nodiscard]] UInt64 getRevision() const noexcept
    {
        return m_revision;
    }

    /// @brief Releases all GPU acceleration structures, scratch buffers, and cached BLAS entries.
    void release() noexcept;

    /// @brief Returns the active hardware TLAS (`nullptr` before first non-empty sync or when RT is unavailable).
    /// @return Non-owning pointer to `rhi::resource::RayTracingScene`.
    [[nodiscard]] rhi::resource::RayTracingScene* getTlas() const noexcept
    {
        return m_tlas.get();
    }

    /// @brief Returns the bindless heap slot index of the active TLAS (`0xFFFFFFFFu` when unavailable).
    /// @return Bindless `Binding::AccelerationStructure` index.
    [[nodiscard]] UInt32 getTlasBindlessIndex() const noexcept
    {
        return (m_tlas.isValid() && m_tlas->getBindlessHandle().isValid()) ? m_tlas->getBindlessHandle().getIndex()
                                                                           : 0xFFFFFFFFu;
    }

    /// @brief Returns the number of live instances built into the TLAS on the most recent `syncFromScene()`.
    /// @return Active TLAS instance count.
    [[nodiscard]] UInt32 getActiveInstanceCount() const noexcept
    {
        return static_cast<UInt32>(m_cpuInstances.size());
    }

    /// @brief Returns the number of cached per-mesh proxy BLASes.
    /// @return Cached BLAS count.
    [[nodiscard]] UInt32 getCachedBlasCount() const noexcept
    {
        return static_cast<UInt32>(m_blasCache.size());
    }

    /// @brief Returns the total GPU memory (bytes) occupied by all currently cached mesh BLASes.
    /// @return Sum of `CachedMeshBlas::compactedBytes` across all cached entries.
    [[nodiscard]] UInt64 getTotalBlasBytes() const noexcept;

    /// @brief Looks up the cached BLAS entry for `meshHandle` without building it.
    /// @param[in] meshHandle Target mesh handle.
    /// @return Pointer to the cached entry, or `nullptr` if not cached.
    [[nodiscard]] const CachedMeshBlas* findCachedBlas(MeshHandle meshHandle) const noexcept;

    /// @brief Returns the CPU mirror of the packed 64-byte `RayTracingInstanceDesc` array uploaded to the TLAS.
    /// @return Read-only view of packed TLAS instance descriptors.
    [[nodiscard]] gp::ConstVectorView<rhi::resource::RayTracingInstanceDesc> getCpuInstances() const noexcept
    {
        return gp::ConstVectorView<rhi::resource::RayTracingInstanceDesc>(m_cpuInstances.data(), m_cpuInstances.size());
    }

    /// @brief Returns the instance data rays resolve hits against: LOD 0, one entry per `GpuScene` draw slot.
    /// @details A hit's entry is `CommittedInstanceID() + CommittedGeometryIndex()` (the BLAS holds one geometry per
    ///          LOD 0 section). `GpuSceneBuffer::InstanceData` cannot serve: it follows the raster's LOD selection.
    /// @return CPU mirror of `getHitInstanceBuffer()`, as of the last `syncFromScene()`.
    [[nodiscard]] gp::ConstVectorView<GpuSceneInstanceData> getHitInstances() const noexcept
    {
        return gp::ConstVectorView<GpuSceneInstanceData>(m_hitInstances.data(), m_hitInstances.size());
    }

    /// @brief Returns the GPU copy of `getHitInstances()`, sized to `GpuScene::getCapacity()` entries.
    /// @return Structured buffer in `SRVCompute`, or nullptr before the first `syncFromScene()` with instances.
    [[nodiscard]] rhi::resource::Buffer* getHitInstanceBuffer() const noexcept
    {
        return m_hitInstanceBuffer.get();
    }

private:
    /// @brief Ensures `m_scratchBuffer` is at least `requiredBytes` large.
    [[nodiscard]] bool ensureScratchBuffer(UInt64 requiredBytes, rhi::command::CommandListImmediate& cmdList) noexcept;

    /// @brief Ensures `m_tlas` and `m_instanceBuffer` hold at least `requiredInstances` entries.
    [[nodiscard]] bool
        ensureTlasCapacity(UInt32 requiredInstances, rhi::command::CommandListImmediate& cmdList) noexcept;

    /// @brief Uploads `m_hitInstances` when it changed, (re)creating the buffer at `capacity` entries.
    /// @param[in] capacity Entry count of the buffer (`GpuScene::getCapacity()`).
    /// @param[in,out] cmdList Command list creating and writing the buffer.
    /// @return False when the buffer could not be created or locked.
    [[nodiscard]] bool uploadHitInstances(UInt32 capacity, rhi::command::CommandListImmediate& cmdList) noexcept;

    gp::Map<UInt64, CachedMeshBlas> m_blasCache{};
    gp::Vector<rhi::resource::RayTracingInstanceDesc> m_cpuInstances{};
    gp::Vector<rhi::resource::RayTracingInstanceDesc> m_prevCpuInstances{};
    rhi::resource::RayTracingSceneRef m_tlas{};
    rhi::resource::BufferRef m_instanceBuffer{};
    rhi::resource::BufferRef m_scratchBuffer{};
    gp::Vector<GpuSceneInstanceData> m_hitInstances{};
    gp::Vector<GpuSceneInstanceData> m_uploadedHitInstances{};
    rhi::resource::BufferRef m_hitInstanceBuffer{};
    UInt32 m_hitInstanceCapacity{ 0u };
    UInt32 m_tlasCapacity{ 0u };
    UInt64 m_scratchCapacity{ 0u };
    UInt64 m_revision{ 0u };
    bool m_tlasInBvhRead{ false };
};

}   // namespace gp::renderer
