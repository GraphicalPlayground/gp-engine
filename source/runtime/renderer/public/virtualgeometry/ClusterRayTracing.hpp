// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"      // IWYU pragma: keep
#include "containers/maps/Map.hpp"
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "core/RDGHandle.hpp"
#include "CoreMinimal.hpp"
#include "geometry/ClusterRayTracingLayouts.hpp"
#include "memory/allocators/OffsetAllocator.hpp"
#include "RDGForward.hpp"
#include "Renderer.hpp"
#include "resources/Buffer.hpp"   // IWYU pragma: keep
#include "resources/GpuResourceManager.hpp"
#include "resources/RayTracingAccelerationStructure.hpp"
#include "resources/RenderResourceHandles.hpp"

namespace gp::rdg
{
struct RDGComputeShader;
}   // namespace gp::rdg

namespace gp::rhi
{
class DynamicRHI;
}   // namespace gp::rhi

namespace gp::renderer
{

class GeometryPool;
class RenderScene;

/// @brief The view a frame's ray tracing cuts are picked for.
struct ClusterRayTracingView
{
    Float32 cameraPosition[3]{};      ///< World-space camera position.
    Float32 projScale{ 0.0f };        ///< `viewportHeight / (2 tan(fovY / 2))`, as `PackedView::lodParams.x`.
    Float32 pixelThreshold{ 1.0f };   ///< Error the primary view accepts, in pixels (`lodErrorThresholdPx`).
};

/// @brief Tuning of the ray tracing cuts (the extension fills it from the `r.RayTracing.VirtualGeometry.*` cvars).
struct ClusterRayTracingSettings
{
    bool isEnabled{ true };                           ///< False keeps every mesh on its fallback-LOD BLAS.
    Float32 lodBias{ 0.0f };                          ///< Log2 multiplier of the pixel threshold (1: twice coarser).
    Float32 relativeErrorTolerance{ 0.5f };           ///< Rebuild once the wanted error drifts past this fraction.
    UInt32 maxBuiltPrimitivesPerFrame{ 1u << 21u };   ///< Triangle budget of one frame's builds (one mesh always fits).
    bool useClusterOps{ true };   ///< Build from per-cluster acceleration structures when `supportsClusterOps`.
};

/// @brief A mesh's ray tracing cut: DAG clusters grouped by LOD 0 section, so section `s` becomes BLAS segment `s`.
struct ClusterRayTracingCut
{
    gp::Vector<UInt32> clusters{};               ///< Mesh-local DAG cluster indices, section by section.
    gp::Vector<UInt32> sectionFirstTriangle{};   ///< First cut triangle of each LOD 0 section.
    gp::Vector<UInt32> sectionTriangleCount{};   ///< Cut triangles of each LOD 0 section.
    UInt32 triangleCount{ 0u };                  ///< Triangles over every section.
};

/// @brief A built ray tracing cut of one mesh: its BLAS and the `Index32` range its triangles live in.
struct ClusterRayTracingMeshBlas
{
    rhi::resource::RayTracingGeometryRef blas{};   ///< Triangle path: one segment per LOD 0 section.
    rhi::resource::BufferRef clasData{};           ///< Cluster path: the cut's CLAS, one per cluster.
    rhi::resource::BufferRef blasData{};           ///< Cluster path: the BLAS over `clasData`.
    UInt64 deviceAddress{ 0u };                    ///< BLAS address for `RayTracingInstanceDesc`.
    memory::OffsetAllocation indexRange{};         ///< Cut indices in `GeometryArena::Index32`.
    gp::Vector<UInt32> sectionFirstTriangle{};     ///< First triangle of each segment in `indexRange`.
    gp::Vector<UInt32> sectionTriangleCount{};     ///< Triangles of each segment.
    Float32 error{ 0.0f };                         ///< Mesh-space error the cut was picked at.
    UInt32 triangleCount{ 0u };                    ///< Triangles over every segment.
    UInt32 dagClusterOffset{ 0u };                 ///< `GpuMesh::dagClusterOffset` the cut was built from.
    UInt32 lastUsedFrame{ 0u };                    ///< Last frame an instance of the mesh asked for the cut.
};

/// @brief Counters of the ray tracing cuts, for the CLI and editor.
struct ClusterRayTracingStats
{
    UInt32 readyMeshCount{ 0u };             ///< Meshes traced through a cut BLAS.
    UInt32 builtMeshesLastFrame{ 0u };       ///< Cut BLASes the last frame's graph built.
    UInt32 builtPrimitivesLastFrame{ 0u };   ///< Triangles the last frame's graph streamed out and built.
    UInt32 deferredMeshesLastFrame{ 0u };    ///< Rebuilds the budget pushed to a later frame.
    UInt64 residentPrimitives{ 0u };         ///< Triangles over every ready cut.
    UInt64 blasBytes{ 0u };                  ///< BLAS memory of every ready cut (CLAS included).
    UInt32 clusterOpsMeshCount{ 0u };        ///< Ready cuts built with hardware cluster operations.
};

/// @brief Mesh-space error a mesh can show at `distance` while staying under the view's pixel threshold.
/// @details Inverts `computeProjectedClusterError`: `error * maxScale * projScale / distance <= threshold * 2^lodBias`.
///          The distance is floored at 0.05 like `GpuScene::updateLodSelection`, so a camera inside a mesh still gets a
///          finite cut (the finest).
/// @param[in] view View of the frame.
/// @param[in] lodBias Log2 multiplier of the pixel threshold.
/// @param[in] distance World distance from the camera to the mesh's bounding sphere surface.
/// @param[in] maxScale Largest axis scale of the instance's transform.
/// @return Mesh-space error (0 when the view has no projection).
[[nodiscard]] GP_RENDERER_API Float32 computeClusterRayTracingError(
    const ClusterRayTracingView& view, const Float32 lodBias, const Float32 distance, const Float32 maxScale
) noexcept;

/// @brief Hysteresis of the cut BLAS cache: rebuild only when the wanted error left the tolerance band.
/// @param[in] builtError Error of the current cut (negative: no cut yet).
/// @param[in] desiredError Error the frame wants.
/// @param[in] relativeTolerance Allowed drift as a fraction of `builtError`.
/// @return True when there is no cut or `|desired - built| > tolerance * built`.
[[nodiscard]] GP_RENDERER_API bool needsClusterRayTracingRebuild(
    const Float32 builtError, const Float32 desiredError, const Float32 relativeTolerance
) noexcept;

/// @brief Picks the crack-free DAG cut at `error`: every cluster with `selfError <= error < parentError`.
/// @details The same per-cluster test `ClusterDagTraverse.hlsl` runs, with one error for the whole mesh. Clusters are
///          grouped by `GpuMeshDagCluster::lod0Section` in cluster order, so the output is deterministic.
/// @param[in] clusters CPU LOD table of the mesh (`GpuMesh::dagClusters`).
/// @param[in] error Mesh-space error.
/// @param[in] sectionCount LOD 0 sections; clusters naming a section past it are dropped.
/// @param[out] outCut Receives the cut.
GP_RENDERER_API void selectClusterRayTracingCut(
    const gp::ConstVectorView<GpuMeshDagCluster> clusters,
    const Float32 error,
    const UInt32 sectionCount,
    ClusterRayTracingCut& outCut
) noexcept;

/// @brief Graph inputs of the stream-out and BLAS build passes, from the frame's `CullingData`.
struct ClusterRayTracingPassInputs
{
    rdg::RDGBufferHandle meshlets{};           ///< `GeometryArena::Meshlet`.
    rdg::RDGBufferHandle meshletVertices{};    ///< `GeometryArena::MeshletVertex`.
    rdg::RDGBufferHandle meshletTriangles{};   ///< `GeometryArena::MeshletTriangle`.
    rdg::RDGBufferHandle positions{};          ///< `GeometryArena::Position`.
    UInt32 meshletCapacity{ 0u };              ///< Elements in the `Meshlet` arena.
};

/// @brief Ray tracing from the live virtual geometry cut: one BLAS per Cluster DAG mesh, rebuilt as the camera moves.
/// @details The hardware cannot build a BLAS from a GPU-counted triangle list on every vendor (`vkCmdBuild...Indirect`
///          is optional), so the CPU picks each mesh's cut from its `GpuMesh::dagClusters` table and knows every count:
///
///          1. `updateCuts` (frame N, before the passes): the closest instance of each DAG mesh gives the error
///             (`computeClusterRayTracingError`); a mesh is rebuilt when it has no cut or its error drifted past
///             `relativeErrorTolerance`, while the frame's triangle budget lasts. Each rebuild reserves an `Index32`
///             range and creates a `FastBuild` BLAS with one segment per LOD 0 section.
///          2. `addPasses` (frame N, after the passes): `ClusterStreamOut.hlsl` unpacks the cut clusters into the
///             ranges, then a ray tracing pass builds the BLASes.
///          3. `beginFrame` (frame N + 1, before the TLAS): the new cuts replace the old ones, which retire after the
///             frames in flight, and `RayTracingSceneManager` points the instances and hit records at them.
///
///          The cut indices are mesh-local vertex ids over the LOD 0 streams, so `RayHitFetch.hlsli` reads a cut hit
///          exactly like a LOD 0 hit (32-bit indices, the section's material). Each triangle also writes an auxiliary
///          `(cluster, triangle)` record (`getAuxBuffer`) that maps `PrimitiveIndex()` back to its source cluster.
///
///          With hardware cluster operations (`supportsClusterOps`, `useClusterOps`) the BLAS is built from one CLAS
///          per cluster instead of the streamed indices: the stream-out also writes each cluster's CLAS record (its
///          8-bit local triangles in place, its positions gathered), then one operation per mesh builds the CLAS and a
///          second builds the BLAS at an address the CPU chose. A CLAS hit reports `ClusterID` = the cluster's first
///          triangle in its section, so `RayHitFetch.hlsli` adds it to `PrimitiveIndex()` and reads the same `Index32`
///          triangle.
/// @note Render thread only. Needs a writable `GeometryPool` (`setGeometryPool`); without one every mesh keeps its
///       fallback-LOD BLAS.
class GP_RENDERER_API ClusterRayTracing final
{
public:
    /// @brief Constructs an empty cut cache.
    ClusterRayTracing() noexcept = default;

    /// @brief Releases every cut.
    ~ClusterRayTracing() noexcept;

    ClusterRayTracing(const ClusterRayTracing&) = delete;
    ClusterRayTracing& operator=(const ClusterRayTracing&) = delete;
    ClusterRayTracing(ClusterRayTracing&&) = delete;
    ClusterRayTracing& operator=(ClusterRayTracing&&) = delete;

    /// @brief Sets the pool whose `Index32` arena hosts the cut ranges; changing it releases every cut.
    /// @param[in] pool Writable pool, or null to disable the cuts.
    void setGeometryPool(GeometryPool* const pool) noexcept;

    /// @brief Returns the pool the cuts live in.
    /// @return The pool, or null when the cuts are disabled.
    [[nodiscard]] GeometryPool* getGeometryPool() const noexcept
    {
        return m_pool;
    }

    /// @brief Starts a frame: promotes the cuts the previous frame's graph built and frees the retired ones.
    void beginFrame() noexcept;

    /// @brief Returns the ready cut of `mesh`, or null when the mesh traces its fallback-LOD BLAS.
    /// @param[in] mesh Mesh to look up.
    /// @param[in] dagClusterOffset `GpuMesh::dagClusterOffset` of the mesh now (a re-uploaded mesh has no cut).
    /// @return The cut, or null.
    [[nodiscard]] const ClusterRayTracingMeshBlas*
        findMeshBlas(const MeshHandle mesh, const UInt32 dagClusterOffset) const noexcept;

    /// @brief Picks the cut of every DAG mesh of `scene` and queues the rebuilds the budget allows.
    /// @param[in] scene Host scene of the frame.
    /// @param[in] resources Meshes of the scene; must own the pool given to `setGeometryPool`.
    /// @param[in] view View the cuts are picked for.
    /// @param[in] settings Tuning of the frame.
    /// @return Number of rebuilds queued for `addPasses`.
    UInt32 updateCuts(
        const RenderScene& scene,
        const GpuResourceManager& resources,
        const ClusterRayTracingView& view,
        const ClusterRayTracingSettings& settings
    ) noexcept;

    /// @brief Adds the stream-out and BLAS build passes of the queued rebuilds; drops them when an input is missing.
    /// @param[in,out] builder Builder with an active graph.
    /// @param[in] streamOut `ClusterStreamOut.hlsl:mainCS`.
    /// @param[in] inputs Geometry arenas imported by the frame.
    /// @return True when passes were added (the rebuilds become ready next `beginFrame`).
    bool addPasses(
        rdg::RDGBuilder& builder, const rdg::RDGComputeShader& streamOut, const ClusterRayTracingPassInputs& inputs
    ) noexcept;

    /// @brief Frees every cut, queued rebuild and buffer (GPU idle or about to be).
    void release() noexcept;

    /// @brief Returns the counters of the last frames.
    /// @return Statistics.
    [[nodiscard]] ClusterRayTracingStats getStats() const noexcept;

    /// @brief Returns the auxiliary table: one `packClusterRayTracingAux` record per `Index32` triangle slot.
    /// @return The buffer, or null before the first rebuild.
    [[nodiscard]] rhi::resource::Buffer* getAuxBuffer() const noexcept
    {
        return m_auxBuffer.get();
    }

private:
    /// @brief A rebuild between `updateCuts` and the `beginFrame` that publishes it.
    struct PendingBuild
    {
        UInt64 key{ 0u };                                                  ///< Mesh handle key.
        ClusterRayTracingMeshBlas entry{};                                 ///< The new cut.
        UInt32 firstJob{ 0u };                                             ///< First record in `m_jobs`.
        UInt32 jobCount{ 0u };                                             ///< Records of the cut.
        rhi::resource::RayTracingClusterOperationInitializer clasInit{};   ///< Cluster path: CLAS bounds.
        rhi::resource::RayTracingClusterOperationInitializer blasInit{};   ///< Cluster path: BLAS bounds.
        UInt64 scratchBytes{ 0u };   ///< Cluster path: scratch of the larger operation.
    };

    /// @brief A replaced cut waiting for the frames in flight.
    struct RetiredBlas
    {
        ClusterRayTracingMeshBlas entry{};   ///< The old cut.
        UInt32 freeFrame{ 0u };              ///< Frame from which nothing reads it.
    };

    /// @brief Queues a cut for freeing after the frames in flight.
    void retire(ClusterRayTracingMeshBlas&& entry) noexcept;

    /// @brief Frees a cut's range now (GPU done with it, or never written).
    void freeNow(ClusterRayTracingMeshBlas& entry) noexcept;

    /// @brief Grows the scratch, auxiliary and cluster work buffers for this frame's builds.
    /// @param[in] scratchBytes Scratch the frame's builds need.
    /// @param[in] workBytes Cluster work buffer the frame needs (0: triangle path).
    /// @return True when every buffer exists.
    [[nodiscard]] bool ensureBuffers(const UInt64 scratchBytes, const UInt64 workBytes) noexcept;

    /// @brief Creates the CLAS and BLAS storage of a cluster-path rebuild.
    /// @param[in] rhi Device.
    /// @param[in] cut Picked cut of the mesh.
    /// @param[in,out] build Rebuild whose `entry` receives the storage and address.
    /// @return False when the device refused an operation or a buffer.
    [[nodiscard]] bool
        createClusterStorage(rhi::DynamicRHI& rhi, const ClusterRayTracingCut& cut, PendingBuild& build) noexcept;

    GeometryPool* m_pool{ nullptr };
    gp::Map<UInt64, ClusterRayTracingMeshBlas> m_ready{};
    gp::Vector<PendingBuild> m_queued{};
    gp::Vector<PendingBuild> m_built{};
    gp::Vector<RetiredBlas> m_retired{};
    gp::Vector<rendercore::ClusterStreamOutJobGpu> m_jobs{};
    gp::Vector<rhi::resource::RayTracingGeometryBuildParams> m_buildParams{};
    gp::Vector<rhi::resource::RayTracingClusterOperationParams> m_clusterOps{};
    gp::Vector<UInt8> m_workRecords{};         ///< CPU-written head of the cluster work buffer (counts, BLAS records).
    rhi::resource::BufferRef m_workBuffer{};   ///< Cluster path: build records, CLAS addresses, gathered positions.
    rhi::resource::BufferRef m_scratchBuffer{};
    rhi::resource::BufferRef m_auxBuffer{};
    UInt64 m_auxCommittedBytes{ 0u };
    UInt32 m_frameIndex{ 0u };
    ClusterRayTracingStats m_stats{};
    ClusterRayTracingCut m_cutScratch{};
};

}   // namespace gp::renderer
