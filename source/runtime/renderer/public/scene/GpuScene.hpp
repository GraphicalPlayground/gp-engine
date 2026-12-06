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

namespace gp::renderer
{

class GpuResourceManager;
class RenderScene;

/// @brief Draw range, material table index, and vertex streams of one instance (`SceneInstanceData` in
///        `GpuScene.hlsli`, 48 bytes).
/// @details Indices are mesh-local, so the draw's base vertex is 0 and the vertex stages add the per-stream offsets
///          themselves: each `GeometryPool` stream has its own allocator, so a mesh's streams start at different
///          elements (`rendercore::MeshStreamTable::vertexOffsets`).
/// @note shortcut: the instance carries its index range and stream offsets directly; it becomes a mesh index + section
///       walk once the GPU mesh table lands (`RND-703`).
struct GpuSceneInstanceData
{
    UInt32 indexCount{ 0u };      //<! Indices drawn (0: nothing to draw).
    UInt32 firstIndex{ 0u };      //<! First index in the pool's `Index32` buffer.
    UInt32 flags{ 0u };           //<! `RenderInstanceFlags` bits.
    UInt32 materialIndex{ 0u };   //<! Zero-based index into the global `GpuMaterial` table.
    UInt32 vertexOffsets[4]{};    //<! First element in `Position`, `TangentFrame`, `UV0`; w unused.
    Float32 uv0ScaleBias[4]{ 1.0f, 1.0f, 0.0f, 0.0f };   //<! `UV0` decode: scale U, scale V, bias U, bias V.
};

/// @brief One instance across every GPU Scene buffer: the CPU mirror entry and the body of an upload record.
struct GpuSceneInstance
{
    Float32 bounds[4]{};                                   //<! World bounding sphere: xyz center, w radius.
    rendercore::PackedTransform3x4 worldFromLocal{};       //<! This frame's transform.
    rendercore::PackedTransform3x4 prevWorldFromLocal{};   //<! Last frame's transform (velocity).
    GpuSceneInstanceData instanceData{};                   //<! Draw range, material index, and stream offsets.
};

/// @brief One dirty instance in the upload buffer, scattered to its slot by `SceneScatterUpload.hlsl` (176 bytes).
struct GpuSceneUploadRecord
{
    UInt32 instanceIndex{ 0u };    //<! Destination slot in every GPU Scene buffer.
    UInt32 reserved[3]{};          //<! Keeps `instance` 16-byte aligned for the structured buffer.
    GpuSceneInstance instance{};   //<! Data to write.
};

static_assert(sizeof(GpuSceneInstanceData) == 48u, "Must match SceneInstanceData in GpuScene.hlsli.");
static_assert(sizeof(GpuSceneUploadRecord) == 176u, "Must match SceneUploadRecord in SceneScatterUpload.hlsl.");

/// @brief GPU Scene buffers, one per instance attribute (SoA): each pass binds only what it reads.
enum class GpuSceneBuffer : UInt32
{
    Bounds = 0,               //<! `float4` spheres, read by `InstanceCull`.
    WorldFromLocal = 1,       //<! `PackedTransform3x4`, read by every scene vertex stage.
    PrevWorldFromLocal = 2,   //<! `PackedTransform3x4`, read by `Velocity`.
    InstanceData = 3,         //<! `GpuSceneInstanceData`, read by `InstanceCull` and every scene vertex stage.
    Count = 4
};

/// @brief The persistent GPU Scene: instance SoA buffers and global AoS GPU material table that live across frames,
///        updated incrementally when instances, materials, or bindless texture residencies change (ADR-0064, RND-702).
/// @details `sync` packs every `RenderScene` instance (resolving its mesh and material table index through
///          `GpuResourceManager`), compares it with a CPU mirror of what the GPU holds, and marks the differences
///          dirty. When `GpuResourceManager::getMaterialTableRevision()` advances (material created/updated/released or
///          a streamed texture became resident), `sync` refreshes the CPU mirror of the global `GpuMaterial` table.
///          The `SceneUpload` copy pass writes dirty `GpuSceneUploadRecord`s and, when dirty, the `GpuMaterial` table;
///          `SceneScatterUpload` scatters dirty instance records into the persistent SoA buffers.
/// @note shortcut: `sync` packs every instance each frame to find the changes (a CPU diff, the upload stays
///       incremental): the renderer only gets a `const RenderScene`, and a handle's mesh or material can change
///       behind it. Drive it from `RenderScene::collectDirtyRanges` in `RND-703`.
///       Render thread only: `sync` runs at graph setup, `writeUploadRecords` and `writeMaterialTable` in
///       `SceneUpload`.
class GP_RENDERER_API GpuScene final
{
public:
    /// @brief Most instances the buffers hold; draws past it are not rendered.
    /// @note shortcut: fixed capacity, grow the buffers on demand in `RND-703`.
    static constexpr UInt32 kCapacity = 4096u;

    /// @brief Most materials the global GPU material table buffer holds.
    static constexpr UInt32 kMaxMaterials = 4096u;

public:
    /// @brief Creates the GPU Scene and material table buffers (empty scene). Idempotent.
    /// @return True when every buffer exists.
    [[nodiscard]] bool initialize() noexcept;

    /// @brief Releases the GPU buffers and forgets every instance and material (next `sync` uploads them again).
    void release() noexcept;

    /// @brief Returns true when every GPU buffer exists.
    /// @return True after a successful `initialize`.
    [[nodiscard]] bool isInitialized() const noexcept;

    /// @brief Returns true once after `initialize` creates the buffers, then false.
    /// @details The first frame imports fresh buffers as `Discard` (no defined state yet); later frames from the state
    ///          they rest in.
    /// @return True when this is the buffers' first import.
    [[nodiscard]] bool consumeIsNew() noexcept;

    /// @brief Mirrors a scene and its material table: dense instance `i` becomes draw `i`, changed instances turn
    /// dirty.
    /// @details Each instance draws section 0 of its mesh's LOD 0 and references its material by `materialIndex` in the
    ///          global GPU material table. Dirty instances and dirty material table snapshots stay dirty until
    ///          `writeUploadRecords` / `writeMaterialTable` consume them, so a frame built but never executed loses no
    ///          update.
    /// @note shortcut: one draw per instance (section 0, LOD 0), and meshes with 16-bit indices draw nothing (the
    ///       passes bind the `Index32` pool only); both go away with per-section draws in `RND-703`.
    /// @param[in] scene Instances; entries past `kCapacity` are ignored.
    /// @param[in] resources Meshes, materials, and bindless textures the instances reference.
    void sync(const RenderScene& scene, const GpuResourceManager& resources) noexcept;

    /// @brief Returns the number of instances.
    /// @return Instance count after the last `sync`.
    [[nodiscard]] UInt32 getInstanceCount() const noexcept;

    /// @brief Returns the number of instances the next `writeUploadRecords` writes.
    /// @return Dirty instance count.
    [[nodiscard]] UInt32 getDirtyCount() const noexcept;

    /// @brief Writes one record per dirty instance, in increasing slot order, and clears the dirty set.
    /// @param[out] outRecords Receives `getDirtyCount()` records.
    void writeUploadRecords(GpuSceneUploadRecord* outRecords) noexcept;

    /// @brief Returns the CPU mirror of an instance.
    /// @param[in] index Instance index, below `getInstanceCount()`.
    /// @return What the GPU holds (or will hold after the pending upload) for it.
    [[nodiscard]] const GpuSceneInstance& getInstance(const UInt32 index) const noexcept;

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
    gp::Vector<GpuSceneInstance> m_instances{};
    gp::BitArray<> m_dirtyInstances{};
    UInt32 m_dirtyCount{ 0u };
    gp::Vector<GpuMaterial> m_materials{};
    UInt64 m_materialTableRevision{ 0u };
    bool m_hasDirtyMaterials{ false };
    bool m_isNew{ false };
    gp::rhi::resource::BufferRef m_buffers[static_cast<UInt32>(GpuSceneBuffer::Count)]{};
    gp::rhi::resource::BufferRef m_uploadBuffer{};
    gp::rhi::resource::BufferRef m_materialTableBuffer{};
};

}   // namespace gp::renderer
