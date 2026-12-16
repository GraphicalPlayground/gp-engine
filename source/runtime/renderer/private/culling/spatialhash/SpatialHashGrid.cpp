// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "culling/spatialhash/SpatialHashGrid.hpp"
#include "maths/base/Arithmetic.hpp"
#include "maths/base/Bitwise.hpp"
#include "memory/Memory.hpp"
#include <cmath>

namespace gp::renderer
{

namespace
{

constexpr Int32 kMinSupportedLevel = -16;
constexpr Int32 kMaxSupportedLevel = 30;

/// @brief Computes `floor(value)` as `Int64` safely for negative and positive world coordinates.
[[nodiscard]] Int64 floorToInt64(const Float64 value) noexcept
{
    return static_cast<Int64>(std::floor(value));
}

/// @brief Computes the block coordinate `floor(cellCoord / 8)` for signed 64-bit cell coordinates.
[[nodiscard]] Int64 cellToBlockCoord(const Int64 cellCoord) noexcept
{
    return cellCoord >> static_cast<Int64>(SpatialHashGrid::kCellBlockDimLog2);
}

/// @brief Computes the block-local coordinate in `[0, 7]` for a signed 64-bit cell coordinate.
[[nodiscard]] UInt32 cellToLocalCoord(const Int64 cellCoord) noexcept
{
    return static_cast<UInt32>(cellCoord & static_cast<Int64>(SpatialHashGrid::kCellBlockDim - 1u));
}

/// @brief Computes the loose AABB of a single `2x2x2` coarse sub-block inside `blockLoc`.
/// @details Because `coarseBit = localMorton >> 3`, decoding `coarseBit` gives `(cx, cy, cz)` in `[0, 3]^3`, which
///          covers local cells `[2*c, 2*c + 1]` padded by `+-0.5 * cellSize`.
[[nodiscard]] math::Aabb calcCoarseSubBlockBounds(const SpatialHashBlockLoc& blockLoc, const UInt32 coarseBit) noexcept
{
    UInt32 cx = 0u;
    UInt32 cy = 0u;
    UInt32 cz = 0u;
    gp::math::decodeMorton3D(coarseBit, cx, cy, cz);

    const Float64 cellSize = SpatialHashGrid::getCellSize(blockLoc.level);
    const Float64 subBlockSize = cellSize * 2.0;
    const Float64 halfCell = cellSize * 0.5;
    const Int64 baseCellX = (static_cast<Int64>(blockLoc.x) << 3) + static_cast<Int64>(cx << 1u);
    const Int64 baseCellY = (static_cast<Int64>(blockLoc.y) << 3) + static_cast<Int64>(cy << 1u);
    const Int64 baseCellZ = (static_cast<Int64>(blockLoc.z) << 3) + static_cast<Int64>(cz << 1u);

    const Float64 minX = static_cast<Float64>(baseCellX) * cellSize - halfCell;
    const Float64 minY = static_cast<Float64>(baseCellY) * cellSize - halfCell;
    const Float64 minZ = static_cast<Float64>(baseCellZ) * cellSize - halfCell;
    return math::Aabb{
        math::Vector3F{                           static_cast<Float32>(minX),static_cast<Float32>(minY),static_cast<Float32>(minZ)                            },
        math::Vector3F{ static_cast<Float32>(minX + subBlockSize + cellSize),
                       static_cast<Float32>(minY + subBlockSize + cellSize),
                       static_cast<Float32>(minZ + subBlockSize + cellSize) }
    };
}

}   // namespace

SpatialHashGrid::SpatialHashGrid(const SpatialHashGridDesc& desc) noexcept
{
    const Float32 safeMin = (desc.minCellSize > 0.0f) ? desc.minCellSize : 1.0f;
    const Float32 safeMax = gp::math::max(desc.maxCellSize, safeMin);
    m_minLevel = calcLevelFromRadius(safeMin * 0.5f);
    m_maxLevel = gp::math::max(calcLevelFromRadius(safeMax * 0.5f), m_minLevel);

    const UInt32 staticCap = gp::math::max(desc.initialStaticCapacity, kMaxInstancesPerChunk * 16u);
    const UInt32 dynamicCap = gp::math::max(desc.initialDynamicCapacity, kMaxInstancesPerChunk * 8u);
    initSpanPool(m_staticPool, staticCap);
    initSpanPool(m_dynamicPool, dynamicCap);
    m_instanceRecords.reserve(static_cast<USize>(staticCap) + dynamicCap);
}

void SpatialHashGrid::clear() noexcept
{
    m_blockMap.clear();
    m_blocks.clear();
    m_freeBlockSlots.clear();
    m_cells.clear();
    m_freeCellSlots.clear();
    m_chunks.clear();
    m_freeChunkSlots.clear();
    if (m_staticPool.allocator)
    {
        m_staticPool.allocator->reset();
    }
    m_staticPool.activeChunkCount = 0u;
    if (m_dynamicPool.allocator)
    {
        m_dynamicPool.allocator->reset();
    }
    m_dynamicPool.activeChunkCount = 0u;
    m_unhashedInstances.clear();
    m_instanceRecords.clear();
    m_activeCellCount = 0u;
    m_hashedInstanceCount = 0u;
    m_isDirty = true;
}

Float64 SpatialHashGrid::getCellSize(const Int32 level) noexcept
{
    return std::ldexp(1.0, level);
}

Int32 SpatialHashGrid::calcLevelFromRadius(const Float32 radius) noexcept
{
    if (!std::isfinite(radius) || radius <= 0.0f)
    {
        return kMinSupportedLevel;
    }
    const Float64 diameter = static_cast<Float64>(radius) * 2.0;
    Int32 exponent = 0;
    const Float64 mantissa = std::frexp(diameter, &exponent);
    // `diameter = mantissa * 2^exponent` with `mantissa in [0.5, 1.0)`.
    // Exact power of two has `mantissa == 0.5`, so `2^(exponent - 1) == diameter`.
    const Int32 level = (mantissa == 0.5) ? (exponent - 1) : exponent;
    return gp::math::clamp(level, kMinSupportedLevel, kMaxSupportedLevel);
}

math::Aabb SpatialHashGrid::calcCellBounds(const SpatialHashCellLoc& cellLoc) noexcept
{
    const Float64 cellSize = getCellSize(cellLoc.level);
    const Float64 halfCell = cellSize * 0.5;
    const Float64 originX = static_cast<Float64>(cellLoc.x) * cellSize;
    const Float64 originY = static_cast<Float64>(cellLoc.y) * cellSize;
    const Float64 originZ = static_cast<Float64>(cellLoc.z) * cellSize;
    return math::Aabb{
        math::Vector3F{            static_cast<Float32>(originX - halfCell),
                       static_cast<Float32>(originY - halfCell),
                       static_cast<Float32>(originZ - halfCell)           },
        math::Vector3F{ static_cast<Float32>(originX + cellSize + halfCell),
                       static_cast<Float32>(originY + cellSize + halfCell),
                       static_cast<Float32>(originZ + cellSize + halfCell) }
    };
}

math::Aabb SpatialHashGrid::calcBlockBounds(const SpatialHashBlockLoc& blockLoc) noexcept
{
    const Float64 cellSize = getCellSize(blockLoc.level);
    const Float64 blockSize = cellSize * static_cast<Float64>(kCellBlockDim);
    const Float64 halfCell = cellSize * 0.5;
    const Float64 originX = static_cast<Float64>(blockLoc.x) * blockSize;
    const Float64 originY = static_cast<Float64>(blockLoc.y) * blockSize;
    const Float64 originZ = static_cast<Float64>(blockLoc.z) * blockSize;
    return math::Aabb{
        math::Vector3F{             static_cast<Float32>(originX - halfCell),
                       static_cast<Float32>(originY - halfCell),
                       static_cast<Float32>(originZ - halfCell)            },
        math::Vector3F{ static_cast<Float32>(originX + blockSize + halfCell),
                       static_cast<Float32>(originY + blockSize + halfCell),
                       static_cast<Float32>(originZ + blockSize + halfCell) }
    };
}

UInt32 SpatialHashGrid::calcLocalCellMorton(const UInt32 localX, const UInt32 localY, const UInt32 localZ) noexcept
{
    return gp::math::morton3D(localX & 7u, localY & 7u, localZ & 7u);
}

UInt64 SpatialHashGrid::calcCoarseCellMask(const UInt32 localX, const UInt32 localY, const UInt32 localZ) noexcept
{
    const UInt32 morton = calcLocalCellMorton(localX, localY, localZ);
    const UInt32 coarseBit = morton >> 3u;
    return 1ull << coarseBit;
}

SpatialHashFootprint SpatialHashGrid::calcLevelAndFootprint(const math::Aabb& bounds) const noexcept
{
    const math::Vector3F extent = bounds.getExtent();
    const Float32 radius = std::sqrt(extent.x * extent.x + extent.y * extent.y + extent.z * extent.z);
    const Int32 level = gp::math::max(m_minLevel, calcLevelFromRadius(radius));
    const Float64 invCellSize = 1.0 / getCellSize(level);

    SpatialHashFootprint fp{};
    fp.level = level;
    fp.minX = floorToInt64(static_cast<Float64>(bounds.min.x) * invCellSize);
    fp.minY = floorToInt64(static_cast<Float64>(bounds.min.y) * invCellSize);
    fp.minZ = floorToInt64(static_cast<Float64>(bounds.min.z) * invCellSize);
    fp.maxX = floorToInt64(static_cast<Float64>(bounds.max.x) * invCellSize);
    fp.maxY = floorToInt64(static_cast<Float64>(bounds.max.y) * invCellSize);
    fp.maxZ = floorToInt64(static_cast<Float64>(bounds.max.z) * invCellSize);
    return fp;
}

SpatialHashFootprint SpatialHashGrid::calcCellBlockFootprint(const SpatialHashFootprint& cellFootprint) noexcept
{
    SpatialHashFootprint blockFp{};
    blockFp.level = cellFootprint.level;
    blockFp.minX = cellToBlockCoord(cellFootprint.minX);
    blockFp.minY = cellToBlockCoord(cellFootprint.minY);
    blockFp.minZ = cellToBlockCoord(cellFootprint.minZ);
    blockFp.maxX = cellToBlockCoord(cellFootprint.maxX);
    blockFp.maxY = cellToBlockCoord(cellFootprint.maxY);
    blockFp.maxZ = cellToBlockCoord(cellFootprint.maxZ);
    return blockFp;
}

void SpatialHashGrid::upsertInstance(
    const UInt32 drawSlot, const math::Vector3F& center, const Float32 radius, const SpatialHashChunkKind kind
) noexcept
{
    ensureInstanceRecordCapacity(drawSlot);

    const bool isFiniteCenter = std::isfinite(center.x) && std::isfinite(center.y) && std::isfinite(center.z);
    const bool isCullableSphere = isFiniteCenter && std::isfinite(radius) && radius > 0.0f;
    const Int32 rawLevel = isCullableSphere ? calcLevelFromRadius(radius) : (m_maxLevel + 1);
    const bool shouldBeUnhashed = !isCullableSphere || (rawLevel > m_maxLevel);

    if (shouldBeUnhashed)
    {
        const InstanceRecord& existing = m_instanceRecords[drawSlot];
        if (existing.isTracked && existing.isUnhashed)
        {
            return;
        }
        if (existing.isTracked)
        {
            removeInstance(drawSlot);
        }
        insertUnhashed(drawSlot, kind);
        m_isDirty = true;
        return;
    }

    const Int32 level = gp::math::max(m_minLevel, rawLevel);
    const Float64 invCellSize = 1.0 / getCellSize(level);
    const Int64 cellX = floorToInt64(static_cast<Float64>(center.x) * invCellSize);
    const Int64 cellY = floorToInt64(static_cast<Float64>(center.y) * invCellSize);
    const Int64 cellZ = floorToInt64(static_cast<Float64>(center.z) * invCellSize);

    const Int64 bx64 = cellToBlockCoord(cellX);
    const Int64 by64 = cellToBlockCoord(cellY);
    const Int64 bz64 = cellToBlockCoord(cellZ);
    constexpr Int64 kMaxBlockCoord = static_cast<Int64>(gp::NumericLimits<Int32>::max() - 1);
    constexpr Int64 kMinBlockCoord = static_cast<Int64>(gp::NumericLimits<Int32>::min() + 1);
    if (bx64 < kMinBlockCoord || bx64 > kMaxBlockCoord || by64 < kMinBlockCoord || by64 > kMaxBlockCoord ||
        bz64 < kMinBlockCoord || bz64 > kMaxBlockCoord)
    {
        const InstanceRecord& existing = m_instanceRecords[drawSlot];
        if (existing.isTracked && !existing.isUnhashed)
        {
            removeInstance(drawSlot);
        }
        if (!m_instanceRecords[drawSlot].isTracked)
        {
            insertUnhashed(drawSlot, kind);
            m_isDirty = true;
        }
        return;
    }

    const SpatialHashBlockLoc blockLoc{
        static_cast<Int32>(bx64), static_cast<Int32>(by64), static_cast<Int32>(bz64), level
    };
    const UInt32 localMorton =
        calcLocalCellMorton(cellToLocalCoord(cellX), cellToLocalCoord(cellY), cellToLocalCoord(cellZ));

    const InstanceRecord& existing = m_instanceRecords[drawSlot];
    if (existing.isTracked && !existing.isUnhashed && existing.kind == kind)
    {
        const CellRecord& oldCell = m_cells[existing.cellIndex];
        const BlockRecord& oldBlock = m_blocks[oldCell.blockSlot];
        if (oldBlock.loc == blockLoc && oldCell.localMorton == static_cast<UInt16>(localMorton))
        {
            return;
        }
    }

    if (existing.isTracked)
    {
        removeInstance(drawSlot);
    }

    const UInt32 blockSlot = findOrCreateBlock(blockLoc);
    const UInt32 cellIndex = findOrCreateCell(blockSlot, localMorton);
    CellRecord& cell = m_cells[cellIndex];
    gp::Vector<UInt32>& chunkList = (kind == SpatialHashChunkKind::Dynamic) ? cell.dynamicChunks : cell.staticChunks;

    UInt32 targetChunkIdx = kInvalidIndex;
    if (!chunkList.isEmpty())
    {
        const UInt32 lastChunkIdx = chunkList[chunkList.size() - 1u];
        if (m_chunks[lastChunkIdx].instanceCount < kMaxInstancesPerChunk)
        {
            targetChunkIdx = lastChunkIdx;
        }
    }

    if (targetChunkIdx == kInvalidIndex)
    {
        const memory::OffsetAllocation span = allocateChunkSpan(kind);
        if (!span.isValid())
        {
            insertUnhashed(drawSlot, kind);
            m_isDirty = true;
            return;
        }

        if (!m_freeChunkSlots.isEmpty())
        {
            targetChunkIdx = m_freeChunkSlots[m_freeChunkSlots.size() - 1u];
            m_freeChunkSlots.popBack();
        }
        else
        {
            targetChunkIdx = static_cast<UInt32>(m_chunks.size());
            m_chunks.pushBack(ChunkRecord{});
        }

        ChunkRecord& newChunk = m_chunks[targetChunkIdx];
        newChunk.span = span;
        newChunk.instanceCount = 0u;
        newChunk.cellIndex = cellIndex;
        newChunk.kind = kind;
        newChunk.isActive = true;

        chunkList.pushBack(targetChunkIdx);
        ++m_blocks[blockSlot].totalChunkCount;
        ++getSpanPool(kind).activeChunkCount;
    }

    ChunkRecord& chunk = m_chunks[targetChunkIdx];
    ChunkSpanPool& pool = getSpanPool(kind);
    const UInt32 slotInChunk = chunk.instanceCount;
    pool.instanceIds[chunk.span.offset + slotInChunk] = drawSlot;
    ++chunk.instanceCount;

    InstanceRecord& rec = m_instanceRecords[drawSlot];
    rec.cellIndex = cellIndex;
    rec.chunkIndex = targetChunkIdx;
    rec.unhashedIndex = kInvalidIndex;
    rec.slotInChunk = static_cast<UInt16>(slotInChunk);
    rec.kind = kind;
    rec.isTracked = true;
    rec.isUnhashed = false;

    ++m_hashedInstanceCount;
    m_isDirty = true;
}

void SpatialHashGrid::removeInstance(const UInt32 drawSlot) noexcept
{
    if (drawSlot >= static_cast<UInt32>(m_instanceRecords.size()))
    {
        return;
    }
    InstanceRecord& rec = m_instanceRecords[drawSlot];
    if (!rec.isTracked)
    {
        return;
    }
    if (rec.isUnhashed)
    {
        removeUnhashed(drawSlot);
        m_isDirty = true;
        return;
    }

    const UInt32 cellIndex = rec.cellIndex;
    const UInt32 chunkIndex = rec.chunkIndex;
    const UInt32 slotInChunk = static_cast<UInt32>(rec.slotInChunk);
    const SpatialHashChunkKind kind = rec.kind;

    ChunkRecord& chunk = m_chunks[chunkIndex];
    ChunkSpanPool& pool = getSpanPool(kind);
    const UInt32 lastSlot = chunk.instanceCount - 1u;
    if (slotInChunk != lastSlot)
    {
        const UInt32 movedDrawSlot = pool.instanceIds[chunk.span.offset + lastSlot];
        pool.instanceIds[chunk.span.offset + slotInChunk] = movedDrawSlot;
        m_instanceRecords[movedDrawSlot].slotInChunk = static_cast<UInt16>(slotInChunk);
    }
    --chunk.instanceCount;

    rec = InstanceRecord{};
    --m_hashedInstanceCount;

    if (chunk.instanceCount == 0u)
    {
        pool.allocator->free(chunk.span);
        --pool.activeChunkCount;
        chunk.isActive = false;
        chunk.span = memory::OffsetAllocation{};
        m_freeChunkSlots.pushBack(chunkIndex);

        CellRecord& cell = m_cells[cellIndex];
        gp::Vector<UInt32>& chunkList =
            (kind == SpatialHashChunkKind::Dynamic) ? cell.dynamicChunks : cell.staticChunks;
        for (USize i = 0u; i < chunkList.size(); ++i)
        {
            if (chunkList[i] == chunkIndex)
            {
                chunkList[i] = chunkList[chunkList.size() - 1u];
                chunkList.popBack();
                break;
            }
        }
        --m_blocks[cell.blockSlot].totalChunkCount;
        releaseCellIfEmpty(cellIndex);
    }

    m_isDirty = true;
}

void SpatialHashGrid::testVolume(
    const SpatialHashCullingVolume& volume, SpatialHashQueryResult& outResult
) const noexcept
{
    outResult.survivingInstanceIds.clear();
    outResult.blocksTested = 0u;
    outResult.blocksCulled = 0u;
    outResult.coarseSubBlocksSkipped = 0u;
    outResult.chunksEmitted = 0u;

    for (auto it = m_blockMap.begin(); it != m_blockMap.end(); ++it)
    {
        const UInt32 blockSlot = it->second;
        const BlockRecord& block = m_blocks[blockSlot];
        if (!block.isActive || block.coarseCellMask == 0ull)
        {
            continue;
        }
        ++outResult.blocksTested;
        const math::Aabb blockBounds = calcBlockBounds(block.loc);
        if (!volume.intersectsBox(blockBounds))
        {
            ++outResult.blocksCulled;
            continue;
        }

        const UInt32 emptyCoarseCount =
            kCoarseMaskCount - static_cast<UInt32>(gp::math::countBits(block.coarseCellMask));
        outResult.coarseSubBlocksSkipped += emptyCoarseCount;

        UInt64 mask = block.coarseCellMask;
        UInt32 coarseBit = 0u;
        while (gp::math::tryGetAndClearNextBit(mask, coarseBit))
        {
            const math::Aabb subBounds = calcCoarseSubBlockBounds(block.loc, coarseBit);
            if (!volume.intersectsBox(subBounds))
            {
                ++outResult.coarseSubBlocksSkipped;
                continue;
            }
            const UInt32 firstMorton = coarseBit << 3u;
            for (UInt32 localOffset = 0u; localOffset < 8u; ++localOffset)
            {
                const UInt32 cellIndex = block.cellIndices[firstMorton + localOffset];
                if (cellIndex == kInvalidIndex)
                {
                    continue;
                }
                const CellRecord& cell = m_cells[cellIndex];
                appendCellInstances(cell, outResult.survivingInstanceIds, outResult.chunksEmitted);
            }
        }
    }

    for (const UInt32 drawSlot: m_unhashedInstances)
    {
        outResult.survivingInstanceIds.pushBack(drawSlot);
    }
}

void SpatialHashGrid::testSphere(const math::Sphere& sphere, SpatialHashQueryResult& outResult) const noexcept
{
    const SpatialHashCullingVolume vol = SpatialHashCullingVolume::fromSphere(sphere.center, sphere.radius);
    testVolume(vol, outResult);
}

bool SpatialHashGrid::hasAnyIntersection(
    const SpatialHashCullingVolume& volume, const bool includeUnhashed
) const noexcept
{
    if (includeUnhashed && !m_unhashedInstances.isEmpty())
    {
        return true;
    }

    for (auto it = m_blockMap.begin(); it != m_blockMap.end(); ++it)
    {
        const BlockRecord& block = m_blocks[it->second];
        if (!block.isActive || block.coarseCellMask == 0ull)
        {
            continue;
        }
        if (!volume.intersectsBox(calcBlockBounds(block.loc)))
        {
            continue;
        }
        UInt64 mask = block.coarseCellMask;
        UInt32 coarseBit = 0u;
        while (gp::math::tryGetAndClearNextBit(mask, coarseBit))
        {
            if (volume.intersectsBox(calcCoarseSubBlockBounds(block.loc, coarseBit)))
            {
                return true;
            }
        }
    }
    return false;
}

void SpatialHashGrid::testVolumesBatched(
    const gp::ConstVectorView<SpatialHashCullingVolume> volumes, gp::Vector<SpatialHashQueryResult>& outPerVolumeResults
) const noexcept
{
    outPerVolumeResults.clear();
    outPerVolumeResults.resize(volumes.size());
    if (volumes.isEmpty())
    {
        return;
    }

    // Group volume indices by `viewGroupId` so each view group walks the block list once.
    gp::CompactMap<UInt32, gp::Vector<UInt32>> groups{};
    for (UInt32 i = 0u; i < static_cast<UInt32>(volumes.size()); ++i)
    {
        gp::Vector<UInt32>& groupList = groups[volumes[i].viewGroupId];
        groupList.pushBack(i);
    }

    gp::Vector<UInt32> matchingVolumes{};
    for (auto groupIt = groups.begin(); groupIt != groups.end(); ++groupIt)
    {
        const gp::Vector<UInt32>& groupVolumeIndices = groupIt->second;
        for (auto blockIt = m_blockMap.begin(); blockIt != m_blockMap.end(); ++blockIt)
        {
            const BlockRecord& block = m_blocks[blockIt->second];
            if (!block.isActive || block.coarseCellMask == 0ull)
            {
                continue;
            }

            const math::Aabb blockBounds = calcBlockBounds(block.loc);
            matchingVolumes.clear();
            for (const UInt32 volIdx: groupVolumeIndices)
            {
                ++outPerVolumeResults[volIdx].blocksTested;
                if (volumes[volIdx].intersectsBox(blockBounds))
                {
                    matchingVolumes.pushBack(volIdx);
                }
                else
                {
                    ++outPerVolumeResults[volIdx].blocksCulled;
                }
            }
            if (matchingVolumes.isEmpty())
            {
                continue;
            }

            const UInt32 emptyCoarseCount =
                kCoarseMaskCount - static_cast<UInt32>(gp::math::countBits(block.coarseCellMask));
            for (const UInt32 volIdx: matchingVolumes)
            {
                outPerVolumeResults[volIdx].coarseSubBlocksSkipped += emptyCoarseCount;
            }

            UInt64 mask = block.coarseCellMask;
            UInt32 coarseBit = 0u;
            while (gp::math::tryGetAndClearNextBit(mask, coarseBit))
            {
                const math::Aabb subBounds = calcCoarseSubBlockBounds(block.loc, coarseBit);
                const UInt32 firstMorton = coarseBit << 3u;
                for (const UInt32 volIdx: matchingVolumes)
                {
                    if (!volumes[volIdx].intersectsBox(subBounds))
                    {
                        ++outPerVolumeResults[volIdx].coarseSubBlocksSkipped;
                        continue;
                    }
                    SpatialHashQueryResult& res = outPerVolumeResults[volIdx];
                    for (UInt32 localOffset = 0u; localOffset < 8u; ++localOffset)
                    {
                        const UInt32 cellIndex = block.cellIndices[firstMorton + localOffset];
                        if (cellIndex == kInvalidIndex)
                        {
                            continue;
                        }
                        appendCellInstances(m_cells[cellIndex], res.survivingInstanceIds, res.chunksEmitted);
                    }
                }
            }
        }

        for (const UInt32 volIdx: groupVolumeIndices)
        {
            SpatialHashQueryResult& res = outPerVolumeResults[volIdx];
            for (const UInt32 drawSlot: m_unhashedInstances)
            {
                res.survivingInstanceIds.pushBack(drawSlot);
            }
        }
    }
}

void SpatialHashGrid::buildGpuSnapshot(SpatialHashGpuSnapshot& outSnapshot) const noexcept
{
    outSnapshot.blocks.clear();
    outSnapshot.cellHeaders.clear();
    outSnapshot.itemChunks.clear();
    outSnapshot.instanceIds.clear();
    outSnapshot.unhashedInstances.clear();

    const UInt32 activeBlockCount = static_cast<UInt32>(m_blockMap.size());
    outSnapshot.blocks.reserve(activeBlockCount);
    outSnapshot.cellHeaders.resize(static_cast<USize>(activeBlockCount) * kCellsPerBlock);
    outSnapshot.itemChunks.reserve(m_staticPool.activeChunkCount + m_dynamicPool.activeChunkCount);
    outSnapshot.instanceIds.reserve(m_hashedInstanceCount);

    UInt32 gpuBlockIdx = 0u;
    for (auto it = m_blockMap.begin(); it != m_blockMap.end(); ++it)
    {
        const BlockRecord& block = m_blocks[it->second];
        if (!block.isActive || block.coarseCellMask == 0ull)
        {
            continue;
        }

        const UInt32 firstCellOffset = gpuBlockIdx * kCellsPerBlock;
        rendercore::SpatialHashCellBlockGpu gpuBlock{};
        gpuBlock.blockCoord[0] = block.loc.x;
        gpuBlock.blockCoord[1] = block.loc.y;
        gpuBlock.blockCoord[2] = block.loc.z;
        gpuBlock.level = block.loc.level;
        gpuBlock.coarseCellMaskLow = static_cast<UInt32>(block.coarseCellMask & 0xFFFFFFFFull);
        gpuBlock.coarseCellMaskHigh = static_cast<UInt32>(block.coarseCellMask >> 32u);
        gpuBlock.firstCellOffset = firstCellOffset;
        gpuBlock.chunkCount = block.totalChunkCount;
        outSnapshot.blocks.pushBack(gpuBlock);

        UInt64 mask = block.coarseCellMask;
        UInt32 coarseBit = 0u;
        while (gp::math::tryGetAndClearNextBit(mask, coarseBit))
        {
            const UInt32 firstMorton = coarseBit << 3u;
            for (UInt32 localOffset = 0u; localOffset < 8u; ++localOffset)
            {
                const UInt32 localMorton = firstMorton + localOffset;
                const UInt32 cellIndex = block.cellIndices[localMorton];
                if (cellIndex == kInvalidIndex)
                {
                    continue;
                }
                const CellRecord& cell = m_cells[cellIndex];
                const UInt32 globalCellHeaderIdx = firstCellOffset + localMorton;
                rendercore::SpatialHashCellHeaderGpu& header = outSnapshot.cellHeaders[globalCellHeaderIdx];
                header.firstChunkIndex = static_cast<UInt32>(outSnapshot.itemChunks.size());
                header.staticChunkCount = static_cast<UInt32>(cell.staticChunks.size());
                header.dynamicChunkCount = static_cast<UInt32>(cell.dynamicChunks.size());

                UInt32 cellItemTotal = 0u;
                const auto emitChunkList = [this, &outSnapshot, globalCellHeaderIdx, &cellItemTotal](
                                               const gp::Vector<UInt32>& chunkIndices, const SpatialHashChunkKind kind
                                           ) -> void
                {
                    const ChunkSpanPool& pool = getSpanPool(kind);
                    const UInt32 flags =
                        (kind == SpatialHashChunkKind::Dynamic) ? rendercore::kSpatialHashChunkFlagDynamic : 0u;
                    for (const UInt32 chunkIdx: chunkIndices)
                    {
                        const ChunkRecord& chunk = m_chunks[chunkIdx];
                        if (!chunk.isActive || chunk.instanceCount == 0u)
                        {
                            continue;
                        }
                        rendercore::SpatialHashItemChunkGpu gpuChunk{};
                        gpuChunk.instanceOffset = static_cast<UInt32>(outSnapshot.instanceIds.size());
                        gpuChunk.instanceCount = chunk.instanceCount;
                        gpuChunk.cellIndex = globalCellHeaderIdx;
                        gpuChunk.flags = flags;
                        outSnapshot.itemChunks.pushBack(gpuChunk);

                        const UInt32 base = chunk.span.offset;
                        for (UInt32 i = 0u; i < chunk.instanceCount; ++i)
                        {
                            outSnapshot.instanceIds.pushBack(pool.instanceIds[base + i]);
                        }
                        cellItemTotal += chunk.instanceCount;
                    }
                };

                emitChunkList(cell.staticChunks, SpatialHashChunkKind::Static);
                emitChunkList(cell.dynamicChunks, SpatialHashChunkKind::Dynamic);
                header.totalItemCount = cellItemTotal;
            }
        }
        ++gpuBlockIdx;
    }

    outSnapshot.cellHeaders.resize(static_cast<USize>(gpuBlockIdx) * kCellsPerBlock);
    outSnapshot.unhashedInstances.reserve(m_unhashedInstances.size());
    for (const UInt32 drawSlot: m_unhashedInstances)
    {
        outSnapshot.unhashedInstances.pushBack(drawSlot);
    }
}

bool SpatialHashGrid::isDirty() const noexcept
{
    return m_isDirty;
}

void SpatialHashGrid::clearDirty() noexcept
{
    m_isDirty = false;
}

Int32 SpatialHashGrid::getMinLevel() const noexcept
{
    return m_minLevel;
}

Int32 SpatialHashGrid::getMaxLevel() const noexcept
{
    return m_maxLevel;
}

SpatialHashStats SpatialHashGrid::getStats() const noexcept
{
    SpatialHashStats stats{};
    stats.hashedInstances = m_hashedInstanceCount;
    stats.unhashedInstances = static_cast<UInt32>(m_unhashedInstances.size());
    stats.totalInstances = stats.hashedInstances + stats.unhashedInstances;
    stats.activeBlockCount = static_cast<UInt32>(m_blockMap.size());
    stats.activeCellCount = m_activeCellCount;
    stats.staticChunkCount = m_staticPool.activeChunkCount;
    stats.dynamicChunkCount = m_dynamicPool.activeChunkCount;
    return stats;
}

void SpatialHashGrid::initSpanPool(ChunkSpanPool& pool, const UInt32 capacity) noexcept
{
    const UInt32 alignedCap = gp::math::divideAndRoundUp(capacity, kMaxInstancesPerChunk) * kMaxInstancesPerChunk;
    const UInt32 maxNodes = gp::math::max((alignedCap / kMaxInstancesPerChunk) * 2u, 256u);
    pool.allocator = gp::makeUnique<memory::OffsetAllocator>(alignedCap, maxNodes);
    pool.instanceIds.resize(alignedCap, 0u);
    pool.capacity = alignedCap;
    pool.activeChunkCount = 0u;
}

memory::OffsetAllocation SpatialHashGrid::allocateChunkSpan(const SpatialHashChunkKind kind) noexcept
{
    ChunkSpanPool& pool = getSpanPool(kind);
    memory::OffsetAllocation alloc = pool.allocator->allocate(kMaxInstancesPerChunk);
    if (!alloc.isValid())
    {
        growSpanPool(kind);
        alloc = pool.allocator->allocate(kMaxInstancesPerChunk);
    }
    return alloc;
}

void SpatialHashGrid::growSpanPool(const SpatialHashChunkKind kind) noexcept
{
    ChunkSpanPool& pool = getSpanPool(kind);
    const UInt32 newCapacity = gp::math::max(pool.capacity * 2u, kMaxInstancesPerChunk * 64u);
    const UInt32 maxNodes = gp::math::max((newCapacity / kMaxInstancesPerChunk) * 2u, 512u);

    gp::UniquePtr<memory::OffsetAllocator> newAllocator =
        gp::makeUnique<memory::OffsetAllocator>(newCapacity, maxNodes);
    gp::Vector<UInt32> newIds{};
    newIds.resize(newCapacity, 0u);

    for (ChunkRecord& chunk: m_chunks)
    {
        if (!chunk.isActive || chunk.kind != kind)
        {
            continue;
        }
        const memory::OffsetAllocation newSpan = newAllocator->allocate(kMaxInstancesPerChunk);
        if (chunk.instanceCount > 0u)
        {
            gp::memory::copyMemory(
                newIds.data() + newSpan.offset,
                pool.instanceIds.data() + chunk.span.offset,
                static_cast<USize>(chunk.instanceCount) * sizeof(UInt32)
            );
        }
        chunk.span = newSpan;
    }

    pool.allocator = std::move(newAllocator);
    pool.instanceIds = std::move(newIds);
    pool.capacity = newCapacity;
}

SpatialHashGrid::ChunkSpanPool& SpatialHashGrid::getSpanPool(const SpatialHashChunkKind kind) noexcept
{
    return (kind == SpatialHashChunkKind::Dynamic) ? m_dynamicPool : m_staticPool;
}

const SpatialHashGrid::ChunkSpanPool& SpatialHashGrid::getSpanPool(const SpatialHashChunkKind kind) const noexcept
{
    return (kind == SpatialHashChunkKind::Dynamic) ? m_dynamicPool : m_staticPool;
}

UInt32 SpatialHashGrid::findOrCreateBlock(const SpatialHashBlockLoc& blockLoc) noexcept
{
    auto it = m_blockMap.find(blockLoc);
    if (it != m_blockMap.end())
    {
        return it->second;
    }

    UInt32 blockSlot = kInvalidIndex;
    if (!m_freeBlockSlots.isEmpty())
    {
        blockSlot = m_freeBlockSlots[m_freeBlockSlots.size() - 1u];
        m_freeBlockSlots.popBack();
    }
    else
    {
        blockSlot = static_cast<UInt32>(m_blocks.size());
        m_blocks.pushBack(BlockRecord{});
    }

    BlockRecord& block = m_blocks[blockSlot];
    block.loc = blockLoc;
    block.coarseCellMask = 0ull;
    gp::memory::setMemory(block.coarseSubBlockCounts, 0, sizeof(block.coarseSubBlockCounts));
    for (UInt32 i = 0u; i < kCellsPerBlock; ++i)
    {
        block.cellIndices[i] = kInvalidIndex;
    }
    block.activeCellCount = 0u;
    block.totalChunkCount = 0u;
    block.isActive = true;

    m_blockMap.insert(blockLoc, blockSlot);
    return blockSlot;
}

UInt32 SpatialHashGrid::findOrCreateCell(const UInt32 blockSlot, const UInt32 localMorton) noexcept
{
    BlockRecord& block = m_blocks[blockSlot];
    if (block.cellIndices[localMorton] != kInvalidIndex)
    {
        return block.cellIndices[localMorton];
    }

    UInt32 cellIndex = kInvalidIndex;
    if (!m_freeCellSlots.isEmpty())
    {
        cellIndex = m_freeCellSlots[m_freeCellSlots.size() - 1u];
        m_freeCellSlots.popBack();
    }
    else
    {
        cellIndex = static_cast<UInt32>(m_cells.size());
        m_cells.pushBack(CellRecord{});
    }

    CellRecord& cell = m_cells[cellIndex];
    cell.blockSlot = blockSlot;
    cell.localMorton = static_cast<UInt16>(localMorton);
    cell.isActive = true;
    cell.staticChunks.clear();
    cell.dynamicChunks.clear();

    block.cellIndices[localMorton] = cellIndex;
    ++block.activeCellCount;
    const UInt32 coarseBit = localMorton >> 3u;
    ++block.coarseSubBlockCounts[coarseBit];
    block.coarseCellMask |= (1ull << coarseBit);
    ++m_activeCellCount;
    return cellIndex;
}

void SpatialHashGrid::releaseCellIfEmpty(const UInt32 cellIndex) noexcept
{
    CellRecord& cell = m_cells[cellIndex];
    if (!cell.isActive || !cell.staticChunks.isEmpty() || !cell.dynamicChunks.isEmpty())
    {
        return;
    }

    const UInt32 blockSlot = cell.blockSlot;
    const UInt32 localMorton = static_cast<UInt32>(cell.localMorton);
    BlockRecord& block = m_blocks[blockSlot];
    block.cellIndices[localMorton] = kInvalidIndex;
    --block.activeCellCount;

    const UInt32 coarseBit = localMorton >> 3u;
    if (block.coarseSubBlockCounts[coarseBit] > 0u)
    {
        --block.coarseSubBlockCounts[coarseBit];
        if (block.coarseSubBlockCounts[coarseBit] == 0u)
        {
            block.coarseCellMask &= ~(1ull << coarseBit);
        }
    }

    cell.isActive = false;
    cell.blockSlot = kInvalidIndex;
    m_freeCellSlots.pushBack(cellIndex);
    --m_activeCellCount;

    if (block.activeCellCount == 0u)
    {
        m_blockMap.erase(block.loc);
        block.isActive = false;
        block.coarseCellMask = 0ull;
        m_freeBlockSlots.pushBack(blockSlot);
    }
}

void SpatialHashGrid::insertUnhashed(const UInt32 drawSlot, const SpatialHashChunkKind kind) noexcept
{
    const UInt32 unhashedIndex = static_cast<UInt32>(m_unhashedInstances.size());
    m_unhashedInstances.pushBack(drawSlot);

    InstanceRecord& rec = m_instanceRecords[drawSlot];
    rec.cellIndex = kInvalidIndex;
    rec.chunkIndex = kInvalidIndex;
    rec.unhashedIndex = unhashedIndex;
    rec.slotInChunk = 0u;
    rec.kind = kind;
    rec.isTracked = true;
    rec.isUnhashed = true;
}

void SpatialHashGrid::removeUnhashed(const UInt32 drawSlot) noexcept
{
    InstanceRecord& rec = m_instanceRecords[drawSlot];
    const UInt32 idx = rec.unhashedIndex;
    const UInt32 lastIdx = static_cast<UInt32>(m_unhashedInstances.size()) - 1u;
    if (idx != lastIdx)
    {
        const UInt32 movedDrawSlot = m_unhashedInstances[lastIdx];
        m_unhashedInstances[idx] = movedDrawSlot;
        m_instanceRecords[movedDrawSlot].unhashedIndex = idx;
    }
    m_unhashedInstances.popBack();
    rec = InstanceRecord{};
}

void SpatialHashGrid::appendCellInstances(
    const CellRecord& cell, gp::Vector<UInt32>& outIds, UInt32& outChunksEmitted
) const noexcept
{
    for (const UInt32 chunkIdx: cell.staticChunks)
    {
        const ChunkRecord& chunk = m_chunks[chunkIdx];
        const UInt32 base = chunk.span.offset;
        for (UInt32 i = 0u; i < chunk.instanceCount; ++i)
        {
            outIds.pushBack(m_staticPool.instanceIds[base + i]);
        }
        ++outChunksEmitted;
    }
    for (const UInt32 chunkIdx: cell.dynamicChunks)
    {
        const ChunkRecord& chunk = m_chunks[chunkIdx];
        const UInt32 base = chunk.span.offset;
        for (UInt32 i = 0u; i < chunk.instanceCount; ++i)
        {
            outIds.pushBack(m_dynamicPool.instanceIds[base + i]);
        }
        ++outChunksEmitted;
    }
}

void SpatialHashGrid::ensureInstanceRecordCapacity(const UInt32 drawSlot) noexcept
{
    const USize required = static_cast<USize>(drawSlot) + 1u;
    if (required > m_instanceRecords.size())
    {
        if (required > m_instanceRecords.capacity())
        {
            const USize grown = gp::math::max(m_instanceRecords.capacity() * 2u, required);
            m_instanceRecords.reserve(grown);
        }
        m_instanceRecords.resize(required);
    }
}

}   // namespace gp::renderer
