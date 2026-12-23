// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "core/ResourceForward.hpp"          // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "geometry/MeshLayout.hpp"
#include "memory/allocators/OffsetAllocator.hpp"
#include "memory/pointers/RefCountedPtr.hpp"   // IWYU pragma: keep
#include "memory/pointers/UniquePtr.hpp"
#include "Renderer.hpp"
#include "resources/Buffer.hpp"   // `BufferRef` needs the complete type.

namespace gp::renderer
{

/// @brief One buffer of the `GeometryPool`: one per vertex stream kind, per index format, and per meshlet array.
enum class GeometryArena : UInt8
{
    Position = 0,              //<! `VertexPosition` (byte address).
    TangentFrame = 1,          //<! `VertexTangentFrame` (byte address).
    UV0 = 2,                   //<! `VertexUV` (byte address).
    UV1 = 3,                   //<! `VertexUV` (byte address).
    Color = 4,                 //<! `VertexColor` (byte address).
    Skin = 5,                  //<! `VertexSkin` (byte address).
    Index16 = 6,               //<! `UInt16` indices.
    Index32 = 7,               //<! `UInt32` indices.
    Meshlet = 8,               //<! `Meshlet` (structured).
    MeshletBounds = 9,         //<! `MeshletBounds` (structured), sub-allocated together with `Meshlet`.
    MeshletVertex = 10,        //<! `UInt32` meshlet vertex remap (byte address).
    MeshletTriangle = 11,      //<! `UInt8` local triangles (byte address), allocated in 4-byte units.
    ClusterNode = 12,          //<! `ClusterHierarchyNode` BVH nodes (structured, 32 bytes).
    ClusterGroup = 13,         //<! `ClusterGroup` sibling LOD groups (structured, 48 bytes).
    ClusterSourceGroup = 14,   //<! `UInt32` child group index per cluster (structured), shares `Meshlet` allocator.
    ClusterPageFixup =
        15,      //<! `ClusterPageFixupEntry` per cluster (structured, 16 bytes), shares `Meshlet` allocator.
    Count = 16   //<! Number of arenas.
};

/// @brief Number of `GeometryArena` values.
inline constexpr UInt32 kGeometryArenaCount = static_cast<UInt32>(GeometryArena::Count);

/// @brief Number of core geometry/meshlet arenas exposed in `GeometryPoolAddresses` (matches `GeometryPoolBda` in
///        `VisBufferResolve.hlsli`, 96 bytes).
inline constexpr UInt32 kGeometryPoolBdaArenaCount = static_cast<UInt32>(GeometryArena::MeshletTriangle) + 1u;

/// @brief 64-bit GPU Buffer Device Addresses (BDA) for the core `GeometryPool` arenas (`0` when unallocated or
///        unsupported).
struct GeometryPoolAddresses
{
    UInt64 arenas[kGeometryPoolBdaArenaCount]{};
};

/// @brief Capacities of a `GeometryPool`, in elements of each arena. A capacity of 0 creates no buffer, so a mesh
///        needing that arena fails to allocate.
struct GeometryPoolDesc
{
    /// @brief Elements per arena, indexed by `GeometryArena`. `MeshletBounds`, `ClusterSourceGroup`, and
    ///        `ClusterPageFixup` are ignored: all follow `Meshlet`.
    /// @details `MeshletTriangle` counts 4-byte units (`kMeshletTriangleAlignment`). Sized for about twice
    ///          the NewSponza scene with curtains and ivy, which needs 12.8M vertices, 23M `Index16`, 38M `Index32`,
    ///          610K meshlets (discrete + DAG), ~36M meshlet vertices, ~128 MiB meshlet triangles, and 135K DAG groups.
    ///          Skinned instances also take `2 * vertexCount` positions and `vertexCount` tangent frames each
    ///          (`SkinningSceneExtension`), and ray tracing cuts take `Index32` ranges (`ClusterRayTracing`).
    /// @note A capacity is only address space on devices with reserved buffers: memory follows the meshes.
    ///       shortcut: other devices back all ~1.9 GiB at creation; grow the arenas by copy when one must be supported.
    UInt32 capacities[kGeometryArenaCount]{ 1u << 25u, 1u << 25u, 1u << 25u, 1u << 25u, 1u << 21u, 1u << 21u,
                                            1u << 25u, 1u << 26u, 1u << 21u, 0u,        1u << 26u, 1u << 26u,
                                            1u << 18u, 1u << 19u, 0u,        0u };

    /// @brief Most live meshes per arena (`OffsetAllocator` node budget).
    UInt32 maxAllocations{ 1u << 15u };
};

/// @brief Optional Cluster DAG element counts allocated alongside a mesh's discrete streams in `GeometryPool`.
struct ClusterDagAllocationDesc
{
public:
    UInt32 nodeCount{ 0u };                  ///< Number of `ClusterHierarchyNode` entries.
    UInt32 groupCount{ 0u };                 ///< Number of `ClusterGroup` entries.
    UInt32 clusterCount{ 0u };               ///< Number of DAG `Meshlet` entries (appended after discrete meshlets).
    UInt32 clusterVertexCount{ 0u };         ///< Number of `UInt32` DAG cluster vertex remap entries.
    UInt32 clusterTriangleByteCount{ 0u };   ///< Number of DAG cluster triangle bytes (rounded up to 4-byte units).
};

/// @brief The ranges one mesh holds in a `GeometryPool`, as returned by `GeometryPool::allocate`.
struct GeometryAllocation
{
    /// @brief Element offsets of the mesh, the table shaders read to pull its vertices.
    rendercore::MeshStreamTable streamTable{};

    /// @brief Allocator records per arena (invalid where the mesh has nothing); pass them back to `free`.
    memory::OffsetAllocation ranges[kGeometryArenaCount]{};

    /// @brief Returns true if this holds live ranges.
    /// @return True after a successful `allocate` and before `free`.
    [[nodiscard]] bool isValid() const noexcept
    {
        return ranges[static_cast<UInt32>(GeometryArena::Position)].isValid();
    }
};

/// @brief Unified geometry storage (ADR-0066 D9): one large GPU buffer per stream kind, shared by every mesh and
///        sub-allocated with one `OffsetAllocator` per buffer.
/// @details Meshes do not own buffers: a mesh is a `MeshStreamTable` of element offsets into these buffers. So every
///          geometry pass binds the same handful of buffers once and can draw any set of meshes in one multi-draw
///          indirect, and a vertex shader pulls `position[table.vertexOffsets[Position] + vertexId]`. Allocating and
///          freeing are O(1) and touch no GPU memory; filling the ranges is the uploader's job.
/// @note Not thread-safe: owned and driven by the render thread.
class GP_RENDERER_API GeometryPool final
{
public:
    /// @brief Creates the buffer and allocator of every arena with a non-zero capacity.
    /// @note Needs an initialized RHI; buffers are created through the immediate command list.
    /// @param[in] desc Capacities.
    explicit GeometryPool(const GeometryPoolDesc& desc = {}) noexcept;

    /// @brief Releases the buffers (the RHI defers their destruction until the GPU is done with them).
    ~GeometryPool() noexcept;

    /// @brief Copying and moving are disabled: allocations belong to exactly one pool.
    GeometryPool(const GeometryPool&) = delete;
    GeometryPool& operator=(const GeometryPool&) = delete;
    GeometryPool(GeometryPool&&) = delete;
    GeometryPool& operator=(GeometryPool&&) = delete;

    /// @brief Reserves ranges for every stream, index, meshlet, and optional Cluster DAG array of a mesh.
    /// @details All or nothing: if any arena is full (or not pooled), the ranges already taken are given back.
    ///          Absent streams and empty meshlet/DAG arrays get `kInvalidStreamOffset`.
    /// @param[in] layout Counts, index format and stream mask of the mesh.
    /// @param[out] outAllocation Receives the ranges; invalid on failure.
    /// @param[in] dagDesc Optional Cluster DAG element counts to co-allocate with the mesh.
    /// @return True on success.
    [[nodiscard]] bool allocate(
        const rendercore::MeshLayoutHeader& layout,
        GeometryAllocation& outAllocation,
        const ClusterDagAllocationDesc* const dagDesc = nullptr
    ) noexcept;

    /// @brief Gives a mesh's ranges back and invalidates `allocation`. No effect on an invalid allocation.
    /// @note The caller defers this until no frame in flight still reads the mesh.
    /// @param[in,out] allocation Ranges returned by `allocate`.
    void free(GeometryAllocation& allocation) noexcept;

    /// @brief Reserves a range in one arena that belongs to no mesh, and backs it with memory when the arena is
    ///        reserved.
    /// @details Used for GPU-written data that lives next to the meshes, such as the ray tracing cut indices
    ///          `ClusterRayTracing` streams into `Index32`, so shaders keep reading one buffer.
    /// @param[in] arena Arena that owns an allocator (`MeshletBounds` and the other followers of `Meshlet` have none).
    /// @param[in] count Elements to reserve; must be greater than zero.
    /// @return The range, or an invalid allocation when the arena is full or not pooled.
    [[nodiscard]] memory::OffsetAllocation allocateRange(const GeometryArena arena, const UInt32 count) noexcept;

    /// @brief Gives back a range from `allocateRange` and invalidates it. No effect on an invalid range.
    /// @note The caller defers this until no frame in flight still reads the range.
    /// @param[in] arena Arena the range came from.
    /// @param[in,out] range Range returned by `allocateRange`.
    void freeRange(const GeometryArena arena, memory::OffsetAllocation& range) noexcept;

    /// @brief Copies bytes into an arena starting at an element, through the immediate command list.
    /// @details The RHI stages the copy (device-local buffers are never mapped directly), so this is safe while
    ///          earlier frames still read other ranges of the same buffer.
    /// @param[in] arena Target arena.
    /// @param[in] elementOffset First element, in the arena's units (`GeometryAllocation::ranges[arena].offset`).
    /// @param[in] bytes Data; must fit in the arena from `elementOffset`.
    /// @return True if the bytes were written (an empty `bytes` writes nothing and succeeds).
    [[nodiscard]] bool
        write(const GeometryArena arena, const UInt32 elementOffset, const gp::ConstVectorView<UInt8> bytes) noexcept;

    /// @brief Returns the buffer of an arena.
    /// @param[in] arena Arena to query.
    /// @return The buffer, or null when the arena has a capacity of 0.
    [[nodiscard]] rhi::resource::Buffer* getBuffer(const GeometryArena arena) const noexcept;

    /// @brief Returns the 64-bit GPU Buffer Device Address (BDA) of `arena`'s buffer.
    /// @param[in] arena Arena to query.
    /// @return Non-zero device address when allocated on a BDA-capable backend, or `0` otherwise.
    [[nodiscard]] UInt64 getBufferDeviceAddress(const GeometryArena arena) const noexcept;

    /// @brief Returns the 64-bit GPU Buffer Device Addresses of every arena in `GeometryArena` order.
    /// @return Table of BDA pointers (`0` for unallocated arenas or non-BDA backends).
    [[nodiscard]] GeometryPoolAddresses getBufferDeviceAddresses() const noexcept;

    /// @brief Returns the element byte stride of `arena`.
    /// @param[in] arena Arena to query.
    /// @return Element stride in bytes, or `0` if out of range.
    [[nodiscard]] static UInt32 getArenaStride(const GeometryArena arena) noexcept;

    /// @brief Returns the free space of an arena, in its elements.
    /// @param[in] arena Arena to query (`MeshletBounds` reports `Meshlet`).
    /// @return Free space report; all zero for an arena that is not pooled.
    [[nodiscard]] memory::OffsetAllocatorStorageReport getStorageReport(const GeometryArena arena) const noexcept;

    /// @brief Returns the bytes of `arena`'s buffer backed by memory.
    /// @details Reserved (sparse) arenas commit pages up to their allocation high-water mark in `allocate`; ordinary
    ///          arenas are fully backed at creation.
    /// @param[in] arena Arena to query.
    /// @return Committed bytes, or `0` for an arena that is not pooled.
    [[nodiscard]] UInt64 getCommittedBytes(const GeometryArena arena) const noexcept;

private:
    /// @brief Buffer and range allocator of one arena.
    struct Arena
    {
        rhi::resource::BufferRef buffer{};
        gp::UniquePtr<memory::OffsetAllocator> allocator{};
        UInt64 committedBytes{ 0u };   ///< Backed bytes: the whole buffer, or the sparse high-water mark.
    };

    /// @brief Returns the allocator owning `arena`'s ranges (`Meshlet` for `MeshletBounds`), or null if not pooled.
    [[nodiscard]] memory::OffsetAllocator* getAllocator(const GeometryArena arena) const noexcept;

    /// @brief Commits `arena`'s reserved buffer up to `endElement` (no effect on an ordinary buffer).
    /// @param[in] arena Arena index.
    /// @param[in] endElement One past the last element that must be backed, in `arena`'s elements.
    void commitArena(const UInt32 arena, const UInt32 endElement) noexcept;

    Arena m_arenas[kGeometryArenaCount]{};
};

}   // namespace gp::renderer
