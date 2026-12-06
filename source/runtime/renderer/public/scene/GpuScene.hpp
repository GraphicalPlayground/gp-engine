// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/BitArray.hpp"
#include "containers/arrays/Vector.hpp"        // IWYU pragma: keep
#include "containers/views/VectorView.hpp"     // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "memory/pointers/RefCountedPtr.hpp"   // IWYU pragma: keep
#include "Renderer.hpp"
#include "resources/Buffer.hpp"                // IWYU pragma: keep
#include "resources/MaterialDesc.hpp"
#include "scene/PackedTransform.hpp"
#include "scene/RenderSceneTypes.hpp"

namespace gp::renderer
{

class GpuResourceManager;
class RenderScene;

/// @brief Draw range, material table index, vertex streams, and meshlet range of one GPU draw (`SceneInstanceData` in
///        `GpuScene.hlsli`, 64 bytes).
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
};

/// @brief One GPU draw entry across every GPU Scene buffer: the CPU mirror entry and the body of an upload record.
struct GpuSceneInstance
{
    Float32 bounds[4]{};                                   //<! World bounding sphere: xyz center, w radius.
    rendercore::PackedTransform3x4 worldFromLocal{};       //<! This frame's transform.
    rendercore::PackedTransform3x4 prevWorldFromLocal{};   //<! Last frame's transform (velocity).
    GpuSceneInstanceData instanceData{};                   //<! Draw range, material index, and stream offsets.
};

/// @brief One dirty draw in the upload buffer, scattered to its slot by `SceneScatterUpload.hlsl` (192 bytes).
struct GpuSceneUploadRecord
{
    UInt32 instanceIndex{ 0u };    //<! Destination slot in every GPU Scene buffer.
    UInt32 reserved[3]{};          //<! Keeps `instance` 16-byte aligned for the structured buffer.
    GpuSceneInstance instance{};   //<! Data to write.
};

static_assert(sizeof(GpuSceneInstanceData) == 64u, "Must match SceneInstanceData in GpuScene.hlsli.");
static_assert(sizeof(GpuSceneUploadRecord) == 192u, "Must match SceneUploadRecord in SceneScatterUpload.hlsl.");

/// @brief GPU Scene buffers, one per draw attribute (SoA): each pass binds only what it reads.
enum class GpuSceneBuffer : UInt32
{
    Bounds = 0,               //<! `float4` spheres, read by `InstanceCull`.
    WorldFromLocal = 1,       //<! `PackedTransform3x4`, read by every scene vertex stage.
    PrevWorldFromLocal = 2,   //<! `PackedTransform3x4`, read by `Velocity`.
    InstanceData = 3,         //<! `GpuSceneInstanceData`, read by `InstanceCull` and every scene vertex stage.
    Count = 4
};

/// @brief The persistent GPU Scene: dynamically sized instance×section SoA buffers and global AoS GPU material table,
///        driven incrementally by `RenderScene::collectDirtyRanges` (ADR-0064, RND-702, RND-703).
/// @details
///   - **Dynamic capacity:** starts at `kInitialCapacity` (`4096`) draws and `kInitialMaterialCapacity` (`4096`)
///     materials, doubling automatically whenever `sync()` sees more draws or materials. Growing reallocates the
///     backing GPU buffers and marks all live entries dirty so the new buffers are populated on the same frame.
///   - **Dirty-range sync:** on steady-state frames, `sync()` queries `RenderScene::collectDirtyRanges()` and packs
///     only changed instances in O(dirty) time. A full resync triggers automatically on first sync, capacity growth,
///     section-count layout changes, or when `GpuResourceManager::getMeshRevision()` advances (async mesh streaming).
///   - **Instances × sections:** every LOD-0 section of every instance is flattened into a GPU draw slot with its own
///     index range, `uv0ScaleBias`, and `materialIndex`, enabling a single compacted `drawIndirectCount` MDI per pass.
/// @note Render thread only: `sync` runs at graph setup, `writeUploadRecords` and `writeMaterialTable` in
/// `SceneUpload`.
class GP_RENDERER_API GpuScene final
{
public:
    /// @brief Initial draw slot capacity of the GPU Scene buffers (auto-grows by doubling past this).
    static constexpr UInt32 kInitialCapacity = 4096u;

    /// @brief Initial entry capacity of the global GPU material table buffer (auto-grows by doubling past this).
    static constexpr UInt32 kInitialMaterialCapacity = 4096u;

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

    /// @brief Synchronizes the GPU Scene from `scene` and `resources` using `RenderScene::collectDirtyRanges`.
    /// @details Auto-grows instance and material capacities as needed, expands every instance's LOD-0 sections into
    ///          dense GPU draw slots, and refreshes the GPU material table only when
    ///          `GpuResourceManager::getMaterialTableRevision()` changes.
    /// @param[in] scene Source render scene.
    /// @param[in] resources Meshes, materials, and bindless textures referenced by `scene`.
    void sync(const RenderScene& scene, const GpuResourceManager& resources) noexcept;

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

    /// @brief Returns how many `RenderScene` instances were evaluated during the most recent `sync` call.
    /// @details Equals the sum of `RenderScene::collectDirtyRanges` lengths on steady-state frames.
    /// @return Evaluated instance count.
    [[nodiscard]] UInt32 getLastSyncEvaluatedCount() const noexcept;

    /// @brief Writes one record per dirty draw, in increasing slot order, and clears the dirty set.
    /// @param[out] outRecords Receives `getDirtyCount()` records.
    void writeUploadRecords(GpuSceneUploadRecord* outRecords) noexcept;

    /// @brief Returns the CPU mirror of one GPU draw slot.
    /// @param[in] index Draw slot index, below `getInstanceCount()`.
    /// @return What the GPU holds (or will hold after the pending upload) for it.
    [[nodiscard]] const GpuSceneInstance& getInstance(const UInt32 index) const noexcept;

    /// @brief Returns true when at least one draw is live and every live draw carries cooked meshlet clusters.
    /// @return True when the entire scene can be rasterized through the cluster path without missing geometry.
    [[nodiscard]] bool hasAllMeshlets() const noexcept;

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

    /// @brief Returns the persistent GPU material table buffer (`StructuredBuffer<GpuMaterial>`).
    /// @return The buffer, or null before `initialize`.
    [[nodiscard]] gp::rhi::resource::Buffer* getMaterialTableBuffer() const noexcept;

    /// @brief Returns the debug name of one GPU Scene buffer.
    /// @param[in] buffer Which buffer.
    /// @return Static string.
    [[nodiscard]] static const char* getName(const GpuSceneBuffer buffer) noexcept;

    /// @brief Returns the element stride of one GPU Scene buffer.
    /// @param[in] buffer Which buffer.
    /// @return Stride in bytes.
    [[nodiscard]] static UInt32 getStride(const GpuSceneBuffer buffer) noexcept;

private:
    /// @brief Contiguous range of GPU draw slots owned by one `RenderScene` instance.
    struct InstanceDrawRange
    {
        UInt32 firstDraw{ 0u };
        UInt32 sectionCount{ 0u };
    };

    /// @brief Allocates (or reallocates) the 4 instance SoA buffers and upload buffer for `capacity` draws.
    /// @param[in] capacity Target draw capacity.
    /// @return True if all instance buffers were created.
    [[nodiscard]] bool allocateInstanceBuffers(const UInt32 capacity) noexcept;

    /// @brief Allocates (or reallocates) the global GPU material table buffer for `capacity` entries.
    /// @param[in] capacity Target material capacity.
    /// @return True if the material table buffer was created.
    [[nodiscard]] bool allocateMaterialTableBuffer(const UInt32 capacity) noexcept;

    /// @brief Ensures `m_capacity >= requiredDraws`, doubling and reallocating GPU buffers if initialized.
    /// @param[in] requiredDraws Minimum draw capacity required.
    /// @return True if capacity grew (caller must mark all live draws dirty).
    [[nodiscard]] bool ensureInstanceCapacity(const UInt32 requiredDraws) noexcept;

    /// @brief Ensures `m_materialCapacity >= requiredMaterials`, doubling and reallocating GPU buffer if initialized.
    /// @param[in] requiredMaterials Minimum material capacity required.
    void ensureMaterialCapacity(const UInt32 requiredMaterials) noexcept;

    UInt32 m_capacity{ kInitialCapacity };
    UInt32 m_materialCapacity{ kInitialMaterialCapacity };
    gp::Vector<GpuSceneInstance> m_instances{};
    gp::Vector<InstanceDrawRange> m_instanceDrawRanges{};
    gp::Vector<RenderSceneRange> m_dirtyRangesScratch{};
    gp::BitArray<> m_dirtyInstances{};
    UInt32 m_dirtyCount{ 0u };
    UInt32 m_lastSyncEvaluatedCount{ 0u };
    const RenderScene* m_lastSyncedScene{ nullptr };
    UInt64 m_lastMeshRevision{ 0u };
    UInt32 m_lastRenderInstanceCount{ 0u };
    bool m_hasMultiSection{ false };

    gp::Vector<GpuMaterial> m_materials{};
    UInt64 m_materialTableRevision{ 0u };
    bool m_hasDirtyMaterials{ false };
    bool m_isNew{ false };
    bool m_isMaterialTableNew{ false };
    gp::rhi::resource::BufferRef m_buffers[static_cast<UInt32>(GpuSceneBuffer::Count)]{};
    gp::rhi::resource::BufferRef m_uploadBuffer{};
    gp::rhi::resource::BufferRef m_materialTableBuffer{};
};

}   // namespace gp::renderer
