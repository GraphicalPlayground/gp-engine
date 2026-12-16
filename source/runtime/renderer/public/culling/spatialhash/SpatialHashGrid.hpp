// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"      // IWYU pragma: keep
#include "containers/maps/CompactMap.hpp"
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "culling/spatialhash/SpatialHashTypes.hpp"
#include "memory/allocators/OffsetAllocator.hpp"
#include "memory/pointers/UniquePtr.hpp"
#include "Renderer.hpp"

namespace gp::renderer
{

/// @brief GPU-ready packed arrays exported from `SpatialHashGrid::buildGpuSnapshot()`.
struct SpatialHashGpuSnapshot
{
public:
    gp::Vector<rendercore::SpatialHashCellBlockGpu> blocks{};
    gp::Vector<rendercore::SpatialHashCellHeaderGpu> cellHeaders{};
    gp::Vector<rendercore::SpatialHashItemChunkGpu> itemChunks{};
    gp::Vector<UInt32> instanceIds{};
    gp::Vector<UInt32> unhashedInstances{};
};

/// @brief Result of a single-volume or multi-view batched spatial-hash query.
struct SpatialHashQueryResult
{
public:
    gp::Vector<UInt32> survivingInstanceIds{};   ///< Draw slots from intersecting cells plus unhashed instances.
    UInt32 blocksTested{ 0u };                   ///< Total active blocks evaluated.
    UInt32 blocksCulled{ 0u };                   ///< Active blocks rejected by loose block AABB test.
    UInt32 coarseSubBlocksSkipped{ 0u };         ///< Empty 2x2x2 sub-blocks skipped via `coarseCellMask`.
    UInt32 chunksEmitted{ 0u };                  ///< Item chunks whose instances were collected.
};

/// @brief Hierarchical loose spatial-hash grid for O(1) incremental scene culling at 1M+ instance scale.
/// @details
///   - **Hierarchy:** Power-of-two cell levels `[minLevel, maxLevel]`, where each instance of bounding sphere radius
///     `r` is placed at `level = clamp(calcLevelFromRadius(r), minLevel, maxLevel)`. Because `cellSize >= 2 * r`,
///     padding every cell and block AABB by `+-0.5 * cellSize` guarantees zero false negatives on boundary-straddling
///     objects while inserting each instance into exactly one cell.
///   - **Blocks & Coarse Masks:** `8^3 = 512` cells form one block (`CellBlockDimLog2 = 3`), keyed in a dense
///     `gp::CompactMap<SpatialHashBlockLoc, UInt32, SpatialHashBlockLocHash>`. Cells inside a block are indexed in
///     3D Morton order (`gp::math::morton3D(lx, ly, lz)` in `[0, 511]`). Shifting the Morton code right by 3 maps
///     each `2^3` sub-block directly to one bit of the 64-bit `4^3` `coarseCellMask`.
///   - **Chunk Spans:** Static and dynamic instances occupy separate 64-instance chunk spans managed by
///     `gp::memory::OffsetAllocator` so moving dynamic objects never fragment static spans.
///   - **Unhashed Fallback:** Huge instances (`level > maxLevel`) or non-cullable instances (`radius <= 0` or
///     non-finite) live in an explicit unhashed list so giant meshes never blow up block footprints.
/// @note Render thread only. Not thread-safe.
class GP_RENDERER_API SpatialHashGrid final
{
public:
    static constexpr UInt32 kCellBlockDimLog2 = rendercore::kSpatialHashCellBlockDimLog2;
    static constexpr UInt32 kCellBlockDim = rendercore::kSpatialHashCellBlockDim;
    static constexpr UInt32 kCellsPerBlock = rendercore::kSpatialHashCellsPerBlock;
    static constexpr UInt32 kCoarseMaskDimLog2 = rendercore::kSpatialHashCoarseMaskDimLog2;
    static constexpr UInt32 kCoarseMaskCount = 64u;
    static constexpr UInt32 kMaxInstancesPerChunk = rendercore::kSpatialHashMaxInstancesPerChunk;
    static constexpr UInt32 kInvalidIndex = rendercore::kSpatialHashInvalidOffset;

public:
    /// @brief Constructs an empty hierarchical spatial-hash grid with the given level bounds and span capacities.
    /// @param[in] desc Level range and initial static/dynamic chunk-span capacities.
    explicit SpatialHashGrid(const SpatialHashGridDesc& desc = {}) noexcept;

    SpatialHashGrid(const SpatialHashGrid&) = delete;
    SpatialHashGrid& operator=(const SpatialHashGrid&) = delete;
    SpatialHashGrid(SpatialHashGrid&&) = delete;
    SpatialHashGrid& operator=(SpatialHashGrid&&) = delete;

    /// @brief Clears all blocks, cells, chunks, and tracked instances while keeping allocated memory.
    void clear() noexcept;

    /// @brief Returns the cell edge length `2^level` for a given signed level.
    /// @param[in] level Signed power-of-two level.
    /// @return Cell edge length in world units.
    [[nodiscard]] static Float64 getCellSize(const Int32 level) noexcept;

    /// @brief Computes the smallest power-of-two level whose cell edge length is `>= 2 * radius`.
    /// @param[in] radius World-space bounding sphere radius.
    /// @return Signed level `L` satisfying `2^L >= 2 * radius` (clamped to `[-16, 30]`).
    [[nodiscard]] static Int32 calcLevelFromRadius(const Float32 radius) noexcept;

    /// @brief Computes the loose cell AABB (`[origin - 0.5 * cellSize, origin + 1.5 * cellSize]`).
    /// @param[in] cellLoc Cell coordinate and level.
    /// @return Loose world-space AABB enclosing every object inserted into `cellLoc`.
    [[nodiscard]] static math::Aabb calcCellBounds(const SpatialHashCellLoc& cellLoc) noexcept;

    /// @brief Computes the loose block AABB padded by `+-0.5 * cellSize` (not half a block size).
    /// @param[in] blockLoc Block coordinate and cell level.
    /// @return Loose world-space AABB enclosing every object in `blockLoc`.
    [[nodiscard]] static math::Aabb calcBlockBounds(const SpatialHashBlockLoc& blockLoc) noexcept;

    /// @brief Computes the 9-bit Morton cell index (`[0, 511]`) from block-local coordinates `(lx, ly, lz)` in `[0,
    /// 7]`.
    /// @param[in] localX Local X coordinate in `[0, 7]`.
    /// @param[in] localY Local Y coordinate in `[0, 7]`.
    /// @param[in] localZ Local Z coordinate in `[0, 7]`.
    /// @return 3D Morton code in `[0, 511]`.
    [[nodiscard]] static UInt32
        calcLocalCellMorton(const UInt32 localX, const UInt32 localY, const UInt32 localZ) noexcept;

    /// @brief Computes the 64-bit single-bit coarse occupancy mask for a block-local cell `(lx, ly, lz)`.
    /// @param[in] localX Local X coordinate in `[0, 7]`.
    /// @param[in] localY Local Y coordinate in `[0, 7]`.
    /// @param[in] localZ Local Z coordinate in `[0, 7]`.
    /// @return 64-bit mask with bit `morton3D(lx, ly, lz) >> 3` set.
    [[nodiscard]] static UInt64
        calcCoarseCellMask(const UInt32 localX, const UInt32 localY, const UInt32 localZ) noexcept;

    /// @brief Computes the cell level and inclusive cell footprint covering a world-space AABB.
    /// @param[in] bounds World-space axis-aligned bounding box.
    /// @return Cell footprint at `max(minLevel, calcLevelFromRadius(radius))`.
    [[nodiscard]] SpatialHashFootprint calcLevelAndFootprint(const math::Aabb& bounds) const noexcept;

    /// @brief Converts a cell footprint into its covering `8^3` block footprint.
    /// @param[in] cellFootprint Inclusive cell footprint.
    /// @return Inclusive block footprint at the same cell level.
    [[nodiscard]] static SpatialHashFootprint
        calcCellBlockFootprint(const SpatialHashFootprint& cellFootprint) noexcept;

    /// @brief Inserts or updates an instance draw slot using its world bounding sphere `(center, radius)`.
    /// @details If `drawSlot` is already tracked and stays in the same cell and static/dynamic class, this is a no-op.
    ///          If it moves to a different cell, it is removed from the old cell in O(1) and inserted into the new one.
    /// @param[in] drawSlot GPU Scene draw slot index.
    /// @param[in] center World-space sphere center.
    /// @param[in] radius World-space sphere radius (`<= 0` or huge routes to the unhashed fallback list).
    /// @param[in] kind `Static` or `Dynamic` chunk span classification.
    void upsertInstance(
        const UInt32 drawSlot, const math::Vector3F& center, const Float32 radius, const SpatialHashChunkKind kind
    ) noexcept;

    /// @brief Removes a tracked instance draw slot from its cell or the unhashed list in O(1).
    /// @param[in] drawSlot GPU Scene draw slot index.
    void removeInstance(const UInt32 drawSlot) noexcept;

    /// @brief Queries all surviving instance draw slots intersecting a single convex/sphere culling volume.
    /// @param[in] volume Culling volume to test.
    /// @param[out] outResult Receives surviving instance IDs and traversal telemetry.
    void testVolume(const SpatialHashCullingVolume& volume, SpatialHashQueryResult& outResult) const noexcept;

    /// @brief Queries all surviving instance draw slots intersecting a world-space sphere.
    /// @param[in] sphere World-space bounding sphere.
    /// @param[out] outResult Receives surviving instance IDs and traversal telemetry.
    void testSphere(const math::Sphere& sphere, SpatialHashQueryResult& outResult) const noexcept;

    /// @brief Tests whether at least one occupied spatial-hash block or unhashed instance intersects `volume`.
    /// @details Fast early-out predicate used by VSM per-page rasterization to skip completely empty shadow pages.
    /// @param[in] volume Culling volume for a single VSM page or view.
    /// @param[in] includeUnhashed When true, returns true immediately if any unhashed instance exists.
    /// @return True if any block (or unhashed instance when `includeUnhashed`) intersects `volume`.
    [[nodiscard]] bool
        hasAnyIntersection(const SpatialHashCullingVolume& volume, const bool includeUnhashed = true) const noexcept;

    /// @brief Multi-view batched query grouping volumes by `ViewGroupId` so each view group walks the block list once.
    /// @param[in] volumes Contiguous list of culling volumes (possibly spanning multiple `ViewGroupId`s).
    /// @param[out] outPerVolumeResults Receives one `SpatialHashQueryResult` per entry in `volumes`.
    void testVolumesBatched(
        const gp::ConstVectorView<SpatialHashCullingVolume> volumes,
        gp::Vector<SpatialHashQueryResult>& outPerVolumeResults
    ) const noexcept;

    /// @brief Packs the current grid state into GPU-uploadable structured buffer arrays.
    /// @param[out] outSnapshot Receives packed blocks, cell headers, item chunks, instance IDs, and unhashed IDs.
    void buildGpuSnapshot(SpatialHashGpuSnapshot& outSnapshot) const noexcept;

    /// @brief Returns true if the grid was modified since the last `clearDirty()`.
    /// @return True when GPU buffers need re-upload.
    [[nodiscard]] bool isDirty() const noexcept;

    /// @brief Clears the dirty flag after uploading a GPU snapshot.
    void clearDirty() noexcept;

    /// @brief Returns the minimum cell level (`2^minLevel >= desc.minCellSize`).
    /// @return Signed minimum cell level.
    [[nodiscard]] Int32 getMinLevel() const noexcept;

    /// @brief Returns the maximum cell level (`2^maxLevel >= desc.maxCellSize`).
    /// @return Signed maximum cell level.
    [[nodiscard]] Int32 getMaxLevel() const noexcept;

    /// @brief Returns current grid structure statistics.
    /// @return `SpatialHashStats` populated with counts from the grid.
    [[nodiscard]] SpatialHashStats getStats() const noexcept;

private:
    /// @brief One 64-instance span inside either the static or dynamic `OffsetAllocator` pool.
    struct ChunkRecord
    {
        memory::OffsetAllocation span{};
        UInt32 instanceCount{ 0u };
        UInt32 cellIndex{ kInvalidIndex };
        SpatialHashChunkKind kind{ SpatialHashChunkKind::Static };
        bool isActive{ false };
    };

    /// @brief One non-empty cell owning separate static and dynamic chunk index lists.
    struct CellRecord
    {
        UInt32 blockSlot{ kInvalidIndex };
        UInt16 localMorton{ 0u };
        bool isActive{ false };
        gp::Vector<UInt32> staticChunks{};
        gp::Vector<UInt32> dynamicChunks{};
    };

    /// @brief One occupied `8^3` block storing its 64-bit coarse mask and per-cell pool indices.
    struct BlockRecord
    {
        SpatialHashBlockLoc loc{};
        UInt64 coarseCellMask{ 0ull };
        UInt16 coarseSubBlockCounts[kCoarseMaskCount]{};
        UInt32 cellIndices[kCellsPerBlock]{};
        UInt32 activeCellCount{ 0u };
        UInt32 totalChunkCount{ 0u };
        bool isActive{ false };
    };

    /// @brief O(1) back-pointer per `drawSlot` enabling instant incremental move and removal.
    struct InstanceRecord
    {
        UInt32 cellIndex{ kInvalidIndex };
        UInt32 chunkIndex{ kInvalidIndex };
        UInt32 unhashedIndex{ kInvalidIndex };
        UInt16 slotInChunk{ 0u };
        SpatialHashChunkKind kind{ SpatialHashChunkKind::Static };
        bool isTracked{ false };
        bool isUnhashed{ false };
    };

    /// @brief Separate span pool (static or dynamic) backed by `OffsetAllocator`.
    struct ChunkSpanPool
    {
        gp::UniquePtr<memory::OffsetAllocator> allocator{};
        gp::Vector<UInt32> instanceIds{};
        UInt32 capacity{ 0u };
        UInt32 activeChunkCount{ 0u };
    };

private:
    /// @brief Initializes a `ChunkSpanPool` with `capacity` slots.
    static void initSpanPool(ChunkSpanPool& pool, const UInt32 capacity) noexcept;

    /// @brief Allocates a 64-instance span from `pool`, doubling and compacting if full.
    [[nodiscard]] memory::OffsetAllocation allocateChunkSpan(const SpatialHashChunkKind kind) noexcept;

    /// @brief Doubles `pool` capacity and re-allocates all live chunks of `kind` into the new allocator.
    void growSpanPool(const SpatialHashChunkKind kind) noexcept;

    /// @brief Returns the `ChunkSpanPool` matching `kind`.
    [[nodiscard]] ChunkSpanPool& getSpanPool(const SpatialHashChunkKind kind) noexcept;

    /// @brief Const overload returning the `ChunkSpanPool` matching `kind`.
    [[nodiscard]] const ChunkSpanPool& getSpanPool(const SpatialHashChunkKind kind) const noexcept;

    /// @brief Finds or allocates a `BlockRecord` for `blockLoc` and returns its slot index.
    [[nodiscard]] UInt32 findOrCreateBlock(const SpatialHashBlockLoc& blockLoc) noexcept;

    /// @brief Finds or allocates a `CellRecord` inside `blockSlot` at `localMorton`.
    [[nodiscard]] UInt32 findOrCreateCell(const UInt32 blockSlot, const UInt32 localMorton) noexcept;

    /// @brief Releases `cellIndex` when both its static and dynamic chunk lists are empty, and prunes empty blocks.
    void releaseCellIfEmpty(const UInt32 cellIndex) noexcept;

    /// @brief Appends `drawSlot` into the unhashed fallback list.
    void insertUnhashed(const UInt32 drawSlot, const SpatialHashChunkKind kind) noexcept;

    /// @brief Removes `drawSlot` from the unhashed fallback list via O(1) swap-remove.
    void removeUnhashed(const UInt32 drawSlot) noexcept;

    /// @brief Emits all instance IDs stored in `cell` into `outIds` and increments `outChunksEmitted`.
    void appendCellInstances(
        const CellRecord& cell, gp::Vector<UInt32>& outIds, UInt32& outChunksEmitted
    ) const noexcept;

    /// @brief Ensures `m_instanceRecords` can index `drawSlot`.
    void ensureInstanceRecordCapacity(const UInt32 drawSlot) noexcept;

private:
    Int32 m_minLevel{ 2 };
    Int32 m_maxLevel{ 12 };
    gp::CompactMap<SpatialHashBlockLoc, UInt32, SpatialHashBlockLocHash> m_blockMap{};
    gp::Vector<BlockRecord> m_blocks{};
    gp::Vector<UInt32> m_freeBlockSlots{};
    gp::Vector<CellRecord> m_cells{};
    gp::Vector<UInt32> m_freeCellSlots{};
    gp::Vector<ChunkRecord> m_chunks{};
    gp::Vector<UInt32> m_freeChunkSlots{};
    ChunkSpanPool m_staticPool{};
    ChunkSpanPool m_dynamicPool{};
    gp::Vector<UInt32> m_unhashedInstances{};
    gp::Vector<InstanceRecord> m_instanceRecords{};
    UInt32 m_activeCellCount{ 0u };
    UInt32 m_hashedInstanceCount{ 0u };
    bool m_isDirty{ true };
};

}   // namespace gp::renderer
