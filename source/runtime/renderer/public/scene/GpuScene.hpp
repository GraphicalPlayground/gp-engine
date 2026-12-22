// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/BitArray.hpp"
#include "containers/arrays/Vector.hpp"      // IWYU pragma: keep
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "core/RDGHandle.hpp"
#include "CoreMinimal.hpp"
#include "memory/pointers/RefCountedPtr.hpp"   // IWYU pragma: keep
#include "memory/pointers/UniquePtr.hpp"
#include "Renderer.hpp"
#include "resources/Buffer.hpp"   // IWYU pragma: keep
#include "resources/GpuTlsfAllocator.hpp"
#include "resources/GpuTlsfCopyPass.hpp"
#include "resources/MaterialDesc.hpp"
#include "resources/RDGReservedBuffer.hpp"
#include "scene/GpuSceneLayouts.hpp"
#include "scene/PackedTransform.hpp"
#include "scene/RenderSceneTypes.hpp"
#include "virtualgeometry/ClusterDagTraversal.hpp"
#include <cstddef>

namespace gp::renderer
{

class GpuResourceManager;
class RenderScene;
class SkinningSceneExtension;
struct SkinnedInstance;

/// @brief Draw range, material table index, vertex streams, meshlet range, and payload header of one GPU draw
///        (`SceneInstanceData` in `GpuScene.hlsli`, 80 bytes).
/// @details Indices are mesh-local, so the draw's base vertex is 0 and the vertex stages add the per-stream offsets
///          themselves: each `GeometryPool` stream has its own allocator, so a mesh's streams start at different
///          elements (`rendercore::MeshStreamTable::vertexOffsets`). Multi-section meshes expand to one entry per
///          `(instance, section)`.
struct GpuSceneInstanceData
{
    UInt32 indexCount{ 0u };      //<! Indices drawn (0: nothing to draw).
    UInt32 firstIndex{ 0u };      //<! First index in the pool's `Index32` buffer.
    UInt32 flags{ 0u };           //<! `RenderInstanceFlags` bits.
    UInt32 materialIndex{ 0u };   //<! Zero-based index into the global `GpuMaterial` table.
    UInt32 vertexOffsets[4]{};    //<! First element in `Position`, `TangentFrame`, `UV0`; w unused.
    Float32 uv0ScaleBias[4]{ 1.0f, 1.0f, 0.0f, 0.0f };   //<! `UV0` decode: scale U, scale V, bias U, bias V.
    UInt32 meshletRange[4]{};   //<! x: first meshlet in pool, y: meshlet count, z: meshletVertexOffset, w:
                                // meshletTriangleOffset.
    rendercore::InstancePayloadHeader payload{};   //<! Slice of `GpuScene::getPayloadBuffer()` (none when static).
};

/// @brief One GPU draw entry across every GPU Scene buffer: the CPU mirror entry and the body of an upload record.
struct GpuSceneInstance
{
    Float32 bounds[4]{};                               //<! World bounding sphere: xyz center, w radius.
    rendercore::PackedTransform3x4 worldFromLocal{};   //<! This frame's transform.
    GpuSceneInstanceData instanceData{};               //<! Draw range, material index, stream offsets, payload header.
};

/// @brief One `float4` element of the instance payload buffer (`StructuredBuffer<float4>`, 16 bytes).
struct GpuSceneInstancePayloadElement
{
    Float32 values[4]{};   //<! Raw lanes; integer blocks store their bit pattern.
};

/// @brief One dirty draw in the upload buffer, scattered to its slot by `SceneScatterUpload.hlsl` (160 bytes).
/// @details The draw's payload slice travels separately, as `payloadSize` `float4`s starting at `payloadUploadOffset`
///          in the payload upload buffer, so a record stays fixed-size whatever blocks the instance carries.
struct GpuSceneUploadRecord
{
    UInt32 instanceIndex{ 0u };         //<! Destination slot in every GPU Scene buffer.
    UInt32 payloadUploadOffset{ 0u };   //<! First `float4` of the slice in the payload upload buffer.
    UInt32 payloadSize{ 0u };           //<! `float4`s to copy to `instance.instanceData.payload.payloadOffset`.
    UInt32 reserved{ 0u };              //<! Keeps `instance` 16-byte aligned for the structured buffer.
    GpuSceneInstance instance{};        //<! Data to write.
};

/// @brief Previous and current world bounding spheres for one draw slot whose transform, bounds, or flags changed
///        during `GpuScene::sync()` (48 bytes, GPU-compatible with `VsmCacheInvalidation.hlsl`).
struct GpuSceneDirtyBoundsRecord
{
    Float32 prevBounds[4]{};   ///< Previous world sphere `(cx, cy, cz, radius)`; `w == 0` for newly added slots.
    Float32 currBounds[4]{};   ///< Current world sphere `(cx, cy, cz, radius)`; `w == 0` for removed slots.
    UInt32 drawSlot{ 0u };     ///< GPU draw slot index.
    UInt32 flags{ 0u };        ///< `RenderInstanceFlags` (`CastShadows`, `Dynamic`).
    UInt32 reserved[2]{};      ///< Explicit 16-byte alignment padding.
};

static_assert(sizeof(GpuSceneInstanceData) == 80u, "Must match SceneInstanceData in GpuScene.hlsli.");
static_assert(offsetof(GpuSceneInstanceData, payload) == 64u, "Must match SceneInstanceData::payloadHeader.");
static_assert(sizeof(GpuSceneInstancePayloadElement) == 16u, "Must match the float4 payload element.");
static_assert(sizeof(GpuSceneUploadRecord) == 160u, "Must match SceneUploadRecord in SceneScatterUpload.hlsl.");
static_assert(
    sizeof(GpuSceneDirtyBoundsRecord) == 48u, "Must match VsmInvalidationBounds in VsmCacheInvalidation.hlsl."
);

/// @brief Per-slot GPU Scene buffers, one per draw attribute (SoA): each pass binds only what it reads.
/// @note Optional per-draw data (last frame's transform, ...) is not a slot buffer: it lives in the variable-size
///       instance payload buffer (`GpuScene::getPayloadBuffer()`), so static draws pay nothing for it.
enum class GpuSceneBuffer : UInt32
{
    Bounds = 0,           //<! `float4` spheres, read by `InstanceCull`.
    WorldFromLocal = 1,   //<! `PackedTransform3x4`, read by every scene vertex stage.
    InstanceData = 2,     //<! `GpuSceneInstanceData`, read by `InstanceCull` and every scene vertex stage.
    Count = 3
};

/// @brief Per-frame Virtualized Geometry LOD selection telemetry reported by `GpuScene::updateLodSelection`.
struct GpuSceneLodStats
{
    static constexpr UInt32 kMaxTrackedLods = 4u;

    UInt32 instanceCount{ 0u };                  ///< Total scene instances evaluated.
    UInt32 instancesPerLod[kMaxTrackedLods]{};   ///< Instances currently at LOD 0, 1, 2, 3+.
    UInt32 activeMeshletCount{ 0u };             ///< Total meshlets across active LODs.
    UInt32 lod0MeshletCount{ 0u };               ///< Baseline meshlet count if all instances used LOD 0.
    UInt32 activeTriangleCount{ 0u };            ///< Total triangles across active LODs.
    UInt32 lod0TriangleCount{ 0u };              ///< Baseline triangle count if all instances used LOD 0.
};

/// @brief Instance payload memory telemetry reported by `GpuScene::getPayloadStats` (`stats gpuscene`, Scene panel).
struct GpuScenePayloadStats
{
    bool isSparse{ false };              ///< Backed by reserved (sparse) pages rather than grow-by-copy.
    UInt64 reservedBytes{ 0u };          ///< Virtual size of the payload buffer.
    UInt64 committedBytes{ 0u };         ///< Bytes with physical memory behind them.
    UInt32 allocatedBytes{ 0u };         ///< Bytes held by live slices.
    UInt32 usedExtentBytes{ 0u };        ///< End of the highest live slice.
    Float32 fragmentation{ 0.0f };       ///< Share of the used extent that is holes, in `[0, 1]`.
    UInt32 lastDefragMovedBytes{ 0u };   ///< Bytes the last `compactPayload()` moved.
};

/// @brief The persistent GPU Scene: dynamically sized instance×section SoA buffers and global AoS GPU material table,
///        driven incrementally by `RenderScene::collectDirtyRanges` (ADR-0064, RND-702, RND-703).
/// @details
///   - **Dynamic capacity:** starts at `kInitialCapacity` (`4096`) draws and `kInitialMaterialCapacity` (`4096`)
///     materials, doubling automatically whenever `sync()` sees more draws or materials.
///   - **Grow by copy:** growing the instance buffers keeps the old ones as copy sources instead of re-uploading every
///     live slot: `SceneUpload` copies the first `getPendingGrowCopySlotCount()` slots of each old buffer into the new
///     one on the GPU, and only the slots that changed travel through the upload buffer.
///   - **Dirty-range sync:** on steady-state frames, `sync()` queries `RenderScene::collectDirtyRanges()` and packs
///     only changed instances in O(dirty) time. A full resync triggers automatically on first sync, capacity growth,
///     section-count layout changes, or when `GpuResourceManager::getMeshRevision()` advances (async mesh streaming).
///   - **Instances × sections:** every LOD-0 section of every instance is flattened into a GPU draw slot with its own
///     index range, `uv0ScaleBias`, and `materialIndex`, enabling a single compacted `drawIndirectCount` MDI per pass.
///   - **Instance payload:** optional per-draw blocks (`rendercore::InstancePayloadFlags`) live in one
///     `StructuredBuffer<float4>` sub-allocated at `float4` granularity by a `GpuTlsfAllocator`. Only a draw that moved
///     this frame holds a `HasPrevTransform` block (48 bytes), so static draws carry no previous transform at all. The
///     payload buffer grows by doubling and re-uploads every live slice at their new offsets.
/// @note Render thread only: `sync` runs at graph setup, `writeUploadRecords` and `writeMaterialTable` in
/// `SceneUpload`.
class GP_RENDERER_API GpuScene final
{
public:
    /// @brief Initial draw slot capacity of the GPU Scene buffers (auto-grows by doubling past this).
    static constexpr UInt32 kInitialCapacity = 4096u;

    /// @brief Initial entry capacity of the global GPU material table buffer (auto-grows by doubling past this).
    static constexpr UInt32 kInitialMaterialCapacity = 4096u;

    /// @brief Initial `float4` capacity of the instance payload buffer (64 KiB; auto-grows by doubling past this).
    static constexpr UInt32 kInitialPayloadCapacity = 4096u;

    /// @brief Largest `float4` capacity of the instance payload buffer (64 MiB): the sparse reservation and the
    ///        grow-by-copy ceiling.
    static constexpr UInt32 kMaxPayloadCapacity = 4u * 1024u * 1024u;

public:
    /// @brief Creates the GPU Scene and material table buffers at initial capacity. Idempotent.
    /// @return True when every buffer exists.
    [[nodiscard]] bool initialize() noexcept;

    /// @brief Releases the GPU buffers and forgets every draw and material (next `sync` uploads them again).
    void release() noexcept;

    /// @brief Returns true when every GPU buffer exists.
    /// @return True after a successful `initialize`.
    [[nodiscard]] bool isInitialized() const noexcept;

    /// @brief Returns true once after `initialize` or an instance-buffer capacity growth, then false.
    /// @details Fresh buffers are imported into RDG as `Discard` on their first frame; later frames from their rest
    ///          state.
    /// @return True when the instance buffers are freshly allocated.
    [[nodiscard]] bool consumeIsNew() noexcept;

    /// @brief Returns true once after `initialize` or a material-table capacity growth, then false.
    /// @return True when the material table buffer is freshly allocated.
    [[nodiscard]] bool consumeIsMaterialTableNew() noexcept;

    /// @brief Returns true once after `initialize` or a DAG instance buffer capacity growth, then false.
    /// @return True when the Cluster DAG instance buffer is freshly allocated.
    [[nodiscard]] bool consumeIsDagInstanceBufferNew() noexcept;

    /// @brief Returns how many leading draw slots the next frame copies from the pre-growth buffers.
    /// @details Non-zero after an instance-buffer growth until `completeGrowCopy()`: the old buffers' first slots hold
    ///          what the GPU already has, so a GPU copy replaces their upload.
    /// @return Slots to copy (`0`: no copy pending).
    [[nodiscard]] UInt32 getPendingGrowCopySlotCount() const noexcept;

    /// @brief Returns the pre-growth buffer the pending copy reads.
    /// @param[in] buffer Which buffer.
    /// @return The old buffer, or null when no growth is pending or in flight.
    [[nodiscard]] gp::rhi::resource::Buffer* getGrowCopySource(const GpuSceneBuffer buffer) const noexcept;

    /// @brief Marks the pending grow copy as executed; the next `sync()` frees its source buffers.
    /// @note Called by `SceneUpload` at execution, so a frame built but never executed keeps the copy for the next one.
    void completeGrowCopy() noexcept;

    /// @brief Synchronizes the GPU Scene from `scene` and `resources` using `RenderScene::collectDirtyRanges`.
    /// @details Auto-grows instance and material capacities as needed, expands every instance's LOD-0 sections into
    ///          dense GPU draw slots, and refreshes the GPU material table only when
    ///          `GpuResourceManager::getMaterialTableRevision()` changes.
    /// @param[in] scene Source render scene.
    /// @param[in] resources Meshes, materials, and bindless textures referenced by `scene`.
    /// @param[in] skinning This frame's posed skinned instances (`SkinningSceneExtension::update` already ran), kept
    ///            until the next sync: their draws read the skinned copy, cull with the skinned box, and carry the
    ///            `HasLocalBounds` / `HasSkinningOffset` payload blocks. Null: every instance draws its mesh streams.
    void sync(
        const RenderScene& scene,
        const GpuResourceManager& resources,
        const SkinningSceneExtension* const skinning = nullptr
    ) noexcept;

    /// @brief Selects per-instance cluster/meshlet LODs based on projected screen-space geometric error and marks only
    ///        changed draws dirty for incremental scatter upload.
    /// @param[in] scene Source render scene (must match last `sync`).
    /// @param[in] resources Meshes and materials referenced by `scene`.
    /// @param[in] cameraPosition World-space camera position `(x, y, z)`.
    /// @param[in] tanHalfFov Tangent of half the vertical field of view.
    /// @param[in] viewportHeight Render target height in pixels.
    /// @param[in] lodErrorThresholdPx Screen-space geometric error threshold in pixels (higher = coarser LODs).
    /// @param[in] enableLod When false, forces every instance back to LOD 0.
    /// @param[in] forcedLod When `>= 0`, forces every instance to `min(forcedLod, lodCount - 1)` regardless of
    /// distance.
    void updateLodSelection(
        const RenderScene& scene,
        const GpuResourceManager& resources,
        const Float32 cameraPosition[3],
        Float32 tanHalfFov,
        UInt32 viewportHeight,
        Float32 lodErrorThresholdPx,
        bool enableLod,
        Int32 forcedLod = -1
    ) noexcept;

    /// @brief Returns live per-LOD instance, meshlet, and triangle counts from the last `updateLodSelection`.
    /// @return Const reference to the latest LOD telemetry.
    [[nodiscard]] const GpuSceneLodStats& getLodStats() const noexcept
    {
        return m_lodStats;
    }

    /// @brief Returns the current GPU draw-slot capacity (`>= kInitialCapacity`).
    /// @return Allocated draw capacity.
    [[nodiscard]] UInt32 getCapacity() const noexcept;

    /// @brief Returns the current GPU material-table capacity (`>= kInitialMaterialCapacity`).
    /// @return Allocated material capacity.
    [[nodiscard]] UInt32 getMaterialCapacity() const noexcept;

    /// @brief Returns the total number of live GPU draw slots (sum of LOD-0 sections across all instances).
    /// @return Draw count after the last `sync`.
    [[nodiscard]] UInt32 getInstanceCount() const noexcept;

    /// @brief Returns the number of dirty draws the next `writeUploadRecords` writes.
    /// @return Dirty draw count.
    [[nodiscard]] UInt32 getDirtyCount() const noexcept;

    /// @brief Returns the `float4` count of the payload slices the next `writeUploadRecords` writes.
    /// @return Dirty payload size in `float4` elements.
    [[nodiscard]] UInt32 getDirtyPayloadSize() const noexcept;

    /// @brief Returns the current `float4` capacity of the instance payload buffer (`>= kInitialPayloadCapacity`).
    /// @details Sparse backing: `kMaxPayloadCapacity` from `initialize()` on (memory follows the used extent).
    ///          Grow-by-copy backing: doubles when the allocator is full; live slices keep their offsets.
    /// @return Allocated payload capacity.
    [[nodiscard]] UInt32 getPayloadCapacity() const noexcept;

    /// @brief Returns the payload sub-allocator (extent, fragmentation and live slice statistics).
    /// @return The allocator, or null before the first `sync()`.
    [[nodiscard]] const GpuTlsfAllocator* getPayloadAllocator() const noexcept
    {
        return m_payloadAllocator.get();
    }

    /// @brief Returns the persistent owner of the payload buffer (sparse or grow-by-copy backing, committed bytes).
    /// @return The reserved buffer owner.
    [[nodiscard]] const gp::rdg::RDGReservedBuffer& getPayloadStore() const noexcept
    {
        return m_payloadStore;
    }

    /// @brief Slides live payload slices left (budgeted defrag) and repoints their draws.
    /// @details Runs `GpuTlsfAllocator::compact()`, replays the moves on the CPU mirror, rewrites the moved draws'
    ///          payload headers and marks them for a header-only upload (their slices travel by GPU copy, not over the
    ///          bus). The GPU copy plan is kept for `getPayloadCopyPlan()` until the next call.
    /// @note Call after `sync()` and before `getDirtyCount()` / `writeUploadRecords()` of the same frame; the copy
    ///       pass must run before `SceneScatterUpload`.
    /// @param[in] maxBytesToMove Copy budget of this frame.
    /// @return Bytes moved.
    UInt32 compactPayload(UInt32 maxBytesToMove) noexcept;

    /// @brief Returns the payload memory telemetry (reserved vs. committed bytes, fragmentation, last defrag).
    /// @return Stats refreshed by `compactPayload()` and `registerPayloadBuffer()`; all zero before them.
    [[nodiscard]] const GpuScenePayloadStats& getPayloadStats() const noexcept
    {
        return m_payloadStats;
    }

    /// @brief Returns the GPU copy plan of the last `compactPayload()` (empty when nothing moved).
    /// @return The plan; valid until the next `compactPayload()`.
    [[nodiscard]] const GpuTlsfCopyPlan& getPayloadCopyPlan() const noexcept
    {
        return m_payloadCopyPlan;
    }

    /// @brief Imports the payload buffer into `builder`, committing (sparse) or growing (fallback) what this frame
    /// uses.
    /// @param[in,out] builder Graph of the current frame.
    /// @return The imported payload buffer, or an invalid handle before `initialize`.
    [[nodiscard]] gp::rdg::RDGBufferHandle registerPayloadBuffer(gp::rdg::RDGBuilder& builder) noexcept;

    /// @brief Returns the `float4` capacity of the payload upload buffer (`>=` every frame's dirty payload size).
    /// @return Upload capacity in `float4` elements.
    [[nodiscard]] UInt32 getPayloadUploadCapacity() const noexcept
    {
        return m_payloadUploadCapacity;
    }

    /// @brief Returns the `float4` count held by live payload slices (VRAM used by optional per-draw data).
    /// @return Allocated payload size in `float4` elements.
    [[nodiscard]] UInt32 getAllocatedPayloadSize() const noexcept;

    /// @brief Returns the GPU Scene frame counter: incremented by every `sync()`, starting at 1.
    /// @details Stored in `InstancePayloadHeader::lastUpdateFrame` when a draw's previous transform is written; the
    ///          readers compare it against this value to drop stale motion.
    /// @return Frame of the last `sync()` (0 before the first).
    [[nodiscard]] UInt32 getFrameIndex() const noexcept;

    /// @brief Returns a draw slot's previous-frame transform, resolved like the GPU's `loadInstancePrevTransform`.
    /// @param[in] index Draw slot index, below `getInstanceCount()`.
    /// @return The `HasPrevTransform` block written this frame, or `worldFromLocal` for a draw that did not move.
    [[nodiscard]] rendercore::PackedTransform3x4 getInstancePrevTransform(const UInt32 index) const noexcept;

    /// @brief Returns old and new world bounding spheres for draw slots whose transform, bounds, or flags changed in
    ///        the most recent `sync()` (used by VSM cache invalidation; unaffected by pure LOD switches).
    /// @return Contiguous view of dirty bounds records from the last `sync()`.
    [[nodiscard]] gp::ConstVectorView<GpuSceneDirtyBoundsRecord> getDirtyBoundsRecords() const noexcept;

    /// @brief Returns how many `RenderScene` instances were evaluated during the most recent `sync` call.
    /// @details Equals the sum of `RenderScene::collectDirtyRanges` lengths on steady-state frames.
    /// @return Evaluated instance count.
    [[nodiscard]] UInt32 getLastSyncEvaluatedCount() const noexcept;

    /// @brief Writes one record per dirty draw, in increasing slot order, and clears the dirty set.
    /// @details Every record's payload header passes `rendercore::applyUploadHeaderClamping` against the payload
    ///          capacity, and its slice is appended to `outPayload` at `payloadUploadOffset`.
    /// @param[out] outRecords Receives `getDirtyCount()` records.
    /// @param[out] outPayload Receives `getDirtyPayloadSize()` payload elements (may be null when that is 0).
    void writeUploadRecords(GpuSceneUploadRecord* outRecords, GpuSceneInstancePayloadElement* outPayload) noexcept;

    /// @brief Returns the CPU mirror of one GPU draw slot.
    /// @param[in] index Draw slot index, below `getInstanceCount()`.
    /// @return What the GPU holds (or will hold after the pending upload) for it.
    [[nodiscard]] const GpuSceneInstance& getInstance(const UInt32 index) const noexcept;

    /// @brief Returns true when at least one draw is live and every live draw carries cooked meshlet clusters.
    /// @return True when the entire scene can be rasterized through the cluster path without missing geometry.
    [[nodiscard]] bool hasAllMeshlets() const noexcept;

    /// @brief Returns true when at least one renderable instance exists and every renderable instance has a Cluster
    /// DAG.
    /// @return True when the entire scene can be traversed through `ClusterDagTraverse.hlsl`.
    [[nodiscard]] bool hasAllClusterDags() const noexcept;

    /// @brief Returns the number of DAG-capable instance records built during the last `sync`.
    /// @return Count of `ClusterDagInstanceRecord` entries.
    [[nodiscard]] UInt32 getDagInstanceCount() const noexcept;

    /// @brief Reports whether the Cluster DAG instance list changed since the last `writeDagInstances`.
    /// @return True when `SceneUpload` must upload `getDagInstanceCount()` entries to `getDagInstanceBuffer()`.
    [[nodiscard]] bool hasDirtyDagInstances() const noexcept;

    /// @brief Copies the packed `ClusterDagInstanceRecord` list into `outRecords` and clears the dirty flag.
    /// @param[out] outRecords Receives `getDagInstanceCount()` records.
    void writeDagInstances(rendercore::ClusterDagInstanceRecord* outRecords) noexcept;

    /// @brief Returns the CPU mirror of one Cluster DAG instance record.
    /// @param[in] index Record index, below `getDagInstanceCount()`.
    /// @return Packed `ClusterDagInstanceRecord`.
    [[nodiscard]] const rendercore::ClusterDagInstanceRecord& getDagInstance(const UInt32 index) const noexcept;

    /// @brief Returns the persistent GPU buffer storing `StructuredBuffer<ClusterDagInstanceRecord>`.
    /// @return The buffer, or null before `initialize`.
    [[nodiscard]] gp::rhi::resource::Buffer* getDagInstanceBuffer() const noexcept;

    /// @brief Returns the number of entries in the CPU mirror of the global GPU material table.
    /// @return Material slot count after the last `sync`.
    [[nodiscard]] UInt32 getMaterialCount() const noexcept;

    /// @brief Reports whether the GPU material table changed since the last `writeMaterialTable`.
    /// @return True when `SceneUpload` must upload `getMaterialCount()` entries to `getMaterialTableBuffer()`.
    [[nodiscard]] bool hasDirtyMaterials() const noexcept;

    /// @brief Copies the packed GPU material table into `outMaterials` and clears the dirty flag.
    /// @param[out] outMaterials Receives `getMaterialCount()` `GpuMaterial` entries.
    void writeMaterialTable(GpuMaterial* outMaterials) noexcept;

    /// @brief Returns the CPU mirror of one material table entry.
    /// @param[in] index Material index, below `getMaterialCount()`.
    /// @return Packed `GpuMaterial`.
    [[nodiscard]] const GpuMaterial& getMaterial(const UInt32 index) const noexcept;

    /// @brief Returns one GPU Scene instance buffer.
    /// @param[in] buffer Which buffer.
    /// @return The buffer, or null before `initialize`.
    [[nodiscard]] gp::rhi::resource::Buffer* getBuffer(const GpuSceneBuffer buffer) const noexcept;

    /// @brief Returns the upload buffer `SceneUpload` writes and `SceneScatterUpload` reads.
    /// @return The buffer, or null before `initialize`.
    [[nodiscard]] gp::rhi::resource::Buffer* getUploadBuffer() const noexcept;

    /// @brief Returns the instance payload buffer (`StructuredBuffer<float4>`, `getPayloadCapacity()` elements).
    /// @return The buffer, or null before `initialize`.
    [[nodiscard]] gp::rhi::resource::Buffer* getPayloadBuffer() const noexcept;

    /// @brief Returns the payload upload buffer `SceneUpload` writes and `SceneScatterUpload` reads.
    /// @return The buffer, or null before `initialize`.
    [[nodiscard]] gp::rhi::resource::Buffer* getPayloadUploadBuffer() const noexcept;

    /// @brief Returns the persistent GPU material table buffer (`StructuredBuffer<GpuMaterial>`).
    /// @return The buffer, or null before `initialize`.
    [[nodiscard]] gp::rhi::resource::Buffer* getMaterialTableBuffer() const noexcept;

    /// @brief Returns the persistent material parameter buffer (`ByteAddressBuffer gMaterialParameters`): the
    ///        parameter collection, then each compiled material's block (`GpuResourceManager::packMaterialParameters`).
    /// @return The buffer, or null before `initialize`.
    [[nodiscard]] gp::rhi::resource::Buffer* getMaterialParameterBuffer() const noexcept;

    /// @brief Returns the bytes `writeMaterialParameters` writes; uploaded together with the material table.
    /// @return Byte count (at least the parameter collection).
    [[nodiscard]] UInt32 getMaterialParameterByteCount() const noexcept;

    /// @brief Copies the packed material parameters into `outBytes`.
    /// @param[out] outBytes Receives `getMaterialParameterByteCount()` bytes.
    void writeMaterialParameters(void* const outBytes) const noexcept;

    /// @brief Returns true once after the material parameter buffer is (re)allocated, then false.
    /// @return True when the buffer has no valid contents yet.
    [[nodiscard]] bool consumeIsMaterialParameterBufferNew() noexcept;

    /// @brief Returns the debug name of one GPU Scene buffer.
    /// @param[in] buffer Which buffer.
    /// @return Static string.
    [[nodiscard]] static const char* getName(const GpuSceneBuffer buffer) noexcept;

    /// @brief Returns the element stride of one GPU Scene buffer.
    /// @param[in] buffer Which buffer.
    /// @return Stride in bytes.
    [[nodiscard]] static UInt32 getStride(const GpuSceneBuffer buffer) noexcept;

    /// @brief Returns the GPU draw slots of a `RenderScene` instance (one per mesh section), as of the last `sync()`.
    /// @details These slots are what `VisibleCluster::instanceIndex` stores, so a Visibility Buffer pixel belongs to
    ///          the instance when its cluster's slot falls in `[outFirstDraw, outFirstDraw + outDrawCount)`.
    /// @param[in] sceneInstanceIndex Dense `RenderScene` instance index (`RenderScene::findInstanceIndex()`).
    /// @param[out] outFirstDraw First draw slot.
    /// @param[out] outDrawCount Number of draw slots.
    /// @return False when the instance is not mirrored yet (e.g. added after the last `sync()`).
    [[nodiscard]] bool
        findDrawRange(const UInt32 sceneInstanceIndex, UInt32& outFirstDraw, UInt32& outDrawCount) const noexcept;

    /// @brief Packs a draw slot's instance data at LOD 0, whatever LOD the raster currently draws.
    /// @details Ray tracing builds its BLAS from LOD 0: a hit's primitive index only resolves against LOD 0 index
    ///          and vertex offsets, while `GpuSceneBuffer::InstanceData` follows the raster's LOD selection.
    /// @param[in] scene Scene holding the instance.
    /// @param[in] sceneInstanceIndex Dense `RenderScene` instance index.
    /// @param[in] localSectionIndex Section within LOD 0 (the draw slot is `findDrawRange()` first + this).
    /// @param[in] resources Resolves the instance's mesh and material table index.
    /// @param[out] outInstanceData Receives the LOD 0 instance data.
    void packLod0InstanceData(
        const RenderScene& scene,
        UInt32 sceneInstanceIndex,
        UInt32 localSectionIndex,
        const GpuResourceManager& resources,
        GpuSceneInstanceData& outInstanceData
    ) const noexcept;

    /// @brief Packs `GpuSceneInstanceData` for one section of `sceneInstanceIndex` at an explicit `lodIndex`.
    /// @details Used by `RayTracingSceneManager` to populate hit-instance index and vertex offsets for the mesh's
    ///          cooked ray-tracing fallback LOD (`MeshLayoutHeader::rtFallbackLodIndex`).
    /// @param[in] scene Scene holding the instance.
    /// @param[in] sceneInstanceIndex Dense `RenderScene` instance index.
    /// @param[in] localSectionIndex Section index within `lodIndex`.
    /// @param[in] lodIndex Target LOD index (clamped inside `packInstanceSection()`).
    /// @param[in] resources Resolves the instance's mesh and material table index.
    /// @param[out] outInstanceData Receives the LOD-specific instance data.
    void packLodInstanceData(
        const RenderScene& scene,
        UInt32 sceneInstanceIndex,
        UInt32 localSectionIndex,
        UInt32 lodIndex,
        const GpuResourceManager& resources,
        GpuSceneInstanceData& outInstanceData
    ) const noexcept;

private:
    /// @brief Contiguous range of GPU draw slots owned by one `RenderScene` instance.
    struct InstanceDrawRange
    {
        UInt32 firstDraw{ 0u };
        UInt32 sectionCount{ 0u };
    };

    /// @brief Payload allocation of one draw slot.
    struct PayloadSlot
    {
        GpuTlsfHandle handle{ kInvalidGpuTlsfHandle };   ///< Range in `m_payloadAllocator` (invalid: no slice).
        UInt32 size{ 0u };                               ///< `float4` count of the slice (0: no slice).
    };

    /// @brief Allocates (or reallocates) the 3 instance SoA buffers and upload buffer for `capacity` draws.
    /// @details On reallocation, the replaced buffers become the grow copy sources for the live slots (unless a copy
    ///          from older buffers is still pending: those keep the only GPU copy of the data).
    /// @param[in] capacity Target draw capacity.
    /// @return True if all instance buffers were created.
    [[nodiscard]] bool allocateInstanceBuffers(const UInt32 capacity) noexcept;

    /// @brief Allocates (or reallocates) the global GPU material table buffer for `capacity` entries.
    /// @param[in] capacity Target material capacity.
    /// @return True if the material table buffer was created.
    [[nodiscard]] bool allocateMaterialTableBuffer(const UInt32 capacity) noexcept;

    /// @brief Allocates (or reallocates) the material parameter buffer for `byteCapacity` bytes.
    /// @param[in] byteCapacity Target size in bytes.
    /// @return True if the buffer was created.
    [[nodiscard]] bool allocateMaterialParameterBuffer(const UInt32 byteCapacity) noexcept;

    /// @brief Allocates (or reallocates) the Cluster DAG instance record buffer for `capacity` entries.
    /// @param[in] capacity Target DAG instance capacity.
    /// @return True if the DAG instance buffer was created.
    [[nodiscard]] bool allocateDagInstanceBuffer(const UInt32 capacity) noexcept;

    /// @brief Creates the payload buffer owner (sparse when supported, which lifts the capacity to the maximum) and the
    ///        payload upload buffer.
    /// @return True if both buffers were created.
    [[nodiscard]] bool allocatePayloadBuffers() noexcept;

    /// @brief Recomputes `m_payloadStats` from the allocator and the store.
    /// @param[in] movedBytes Bytes the last `compactPayload()` moved.
    void refreshPayloadStats(UInt32 movedBytes) noexcept;

    /// @brief Grows the payload upload buffer (doubling) until it holds `requiredSize` `float4`s.
    /// @param[in] requiredSize Dirty payload size the next upload may carry.
    /// @return False when the larger upload buffer could not be created.
    [[nodiscard]] bool ensurePayloadUploadCapacity(const UInt32 requiredSize) noexcept;

    /// @brief Allocates `size` payload `float4`s, doubling the payload capacity when the allocator is full.
    /// @param[in] size Slice size in `float4` elements (> 0).
    /// @return The allocation, invalid if the payload buffer could not grow.
    [[nodiscard]] GpuTlsfHandle allocatePayload(const UInt32 size) noexcept;

    /// @brief Raises the payload capacity to `newCapacity` (capped at `kMaxPayloadCapacity`); offsets do not change.
    /// @details The GPU buffer follows at the next `registerPayloadBuffer()` (grow by copy, or nothing when sparse).
    /// @param[in] newCapacity New `float4` capacity.
    /// @return False when the capacity is already at its maximum.
    [[nodiscard]] bool growPayload(const UInt32 newCapacity) noexcept;

    /// @brief Resizes the per-slot payload table, freeing the slices of removed slots.
    /// @param[in] drawCount New draw slot count.
    void resizePayloadSlots(const UInt32 drawCount) noexcept;

    /// @brief Gives `drawSlot` the payload slice its new state needs and fills `inOutPacked`'s payload header.
    /// @param[in] drawSlot Draw slot being packed.
    /// @param[in] prevWorldFromLocal Last frame's transform of the draw's instance.
    /// @param[in] skinned Posed skinned copy of the draw's instance, or null for a rigid one.
    /// @param[in,out] inOutPacked Freshly packed draw; receives its payload header.
    /// @return True when the slice content changed (the draw must be uploaded even if the record is unchanged).
    [[nodiscard]] bool assignPayload(
        const UInt32 drawSlot,
        const rendercore::PackedTransform3x4& prevWorldFromLocal,
        const SkinnedInstance* const skinned,
        GpuSceneInstance& inOutPacked
    ) noexcept;

    /// @brief Returns the posed skinned copy of an instance from the last sync's skinning.
    /// @param[in] sceneInstanceIndex Dense `RenderScene` instance index.
    /// @return The copy, or null.
    [[nodiscard]] const SkinnedInstance* findSkinnedInstance(const UInt32 sceneInstanceIndex) const noexcept;

    /// @brief Recounts the dirty draws and the `float4` size of their payload slices.
    void recountDirty() noexcept;

    /// @brief Ensures `m_capacity >= requiredDraws`, doubling and reallocating GPU buffers if initialized.
    /// @param[in] requiredDraws Minimum draw capacity required.
    /// @return True if capacity grew (live draws reach the new buffers through the grow copy).
    [[nodiscard]] bool ensureInstanceCapacity(const UInt32 requiredDraws) noexcept;

    /// @brief Ensures `m_materialCapacity >= requiredMaterials`, doubling and reallocating GPU buffer if initialized.
    /// @param[in] requiredMaterials Minimum material capacity required.
    void ensureMaterialCapacity(const UInt32 requiredMaterials) noexcept;

    /// @brief Ensures `m_dagInstanceCapacity >= requiredInstances`, doubling and reallocating GPU buffer if
    /// initialized.
    /// @param[in] requiredInstances Minimum DAG instance capacity required.
    void ensureDagInstanceCapacity(const UInt32 requiredInstances) noexcept;

    /// @brief Rebuilds `m_dagInstances` for all DAG-capable instances and flags `m_hasDirtyDagInstances` on change.
    /// @param[in] scene Source render scene.
    /// @param[in] resources Resource manager resolving meshes.
    void rebuildDagInstances(const RenderScene& scene, const GpuResourceManager& resources) noexcept;

    UInt32 m_capacity{ kInitialCapacity };
    UInt32 m_materialCapacity{ kInitialMaterialCapacity };
    UInt32 m_dagInstanceCapacity{ kInitialCapacity };
    gp::Vector<GpuSceneInstance> m_instances{};
    gp::Vector<InstanceDrawRange> m_instanceDrawRanges{};
    gp::Vector<UInt32> m_activeLods{};
    gp::Vector<rendercore::ClusterDagInstanceRecord> m_dagInstances{};
    gp::Vector<rendercore::ClusterDagInstanceRecord> m_dagInstancesScratch{};
    GpuSceneLodStats m_lodStats{};
    gp::Vector<RenderSceneRange> m_dirtyRangesScratch{};
    gp::Vector<GpuSceneDirtyBoundsRecord> m_dirtyBoundsRecords{};
    gp::BitArray<> m_dirtyInstances{};
    UInt32 m_dirtyCount{ 0u };
    UInt32 m_dirtyPayloadSize{ 0u };
    UInt32 m_frameIndex{ 0u };

    UInt32 m_payloadCapacity{ kInitialPayloadCapacity };
    UInt32 m_allocatedPayloadSize{ 0u };
    UInt32 m_payloadUploadCapacity{ kInitialPayloadCapacity };
    gp::UniquePtr<GpuTlsfAllocator> m_payloadAllocator{};     ///< Byte ranges, 16-byte (`float4`) granularity.
    gp::Vector<PayloadSlot> m_payloadSlots{};
    gp::Vector<GpuSceneInstancePayloadElement> m_payload{};   ///< CPU mirror of the payload buffer.
    gp::rdg::RDGReservedBuffer m_payloadStore{};              ///< Payload buffer (sparse or grow-by-copy).
    gp::rhi::resource::BufferRef m_payloadUploadBuffer{};
    gp::BitArray<> m_headerOnlyInstances{};     ///< Dirty draws whose slice moved by GPU copy: upload the header only.
    gp::Vector<GpuTlsfMove> m_payloadMoves{};   ///< Scratch of `compactPayload()`.
    UInt32 m_payloadExtentBeforeCompaction{ 0u };   ///< Bytes the frame's copy sources span (kept committed once).
    GpuTlsfCopyPlan m_payloadCopyPlan{};            ///< GPU copies of the last `compactPayload()`.
    GpuScenePayloadStats m_payloadStats{};          ///< Snapshot returned by `getPayloadStats()`.
    UInt32 m_lastSyncEvaluatedCount{ 0u };
    const RenderScene* m_lastSyncedScene{ nullptr };
    const SkinningSceneExtension* m_skinning{ nullptr };   ///< Skinning of the last `sync` (see its `skinning`).
    UInt64 m_lastMeshRevision{ 0u };
    UInt32 m_lastRenderInstanceCount{ 0u };
    bool m_hasMultiSection{ false };
    bool m_allRenderableHaveDag{ false };

    gp::Vector<GpuMaterial> m_materials{};
    UInt64 m_materialTableRevision{ 0u };
    bool m_hasDirtyMaterials{ false };
    bool m_hasDirtyDagInstances{ false };
    bool m_isNew{ false };
    bool m_isMaterialTableNew{ false };
    bool m_isMaterialParameterBufferNew{ false };
    gp::Vector<UInt32> m_materialParameterWords{};
    UInt32 m_materialParameterCapacity{ 64u * 1024u };   //<! Bytes; doubles on demand.
    gp::rhi::resource::BufferRef m_materialParameterBuffer{};
    bool m_isDagInstanceBufferNew{ false };
    gp::rhi::resource::BufferRef m_buffers[static_cast<UInt32>(GpuSceneBuffer::Count)]{};
    gp::rhi::resource::BufferRef m_uploadBuffer{};
    gp::rhi::resource::BufferRef m_growCopySources[static_cast<UInt32>(GpuSceneBuffer::Count)]{};
    UInt32 m_growCopySlotCount{ 0u };
    gp::rhi::resource::BufferRef m_materialTableBuffer{};
    gp::rhi::resource::BufferRef m_dagInstanceBuffer{};
};

}   // namespace gp::renderer
