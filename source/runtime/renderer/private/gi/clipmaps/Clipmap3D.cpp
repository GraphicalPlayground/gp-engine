// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "gi/clipmaps/Clipmap3D.hpp"
#include "maths/base/Arithmetic.hpp"
#include <cmath>

namespace gp::renderer
{

namespace
{

/// @brief Computes the non-negative Euclidean modulo `value mod modulus` in `[0, modulus)`.
/// @param[in] value Signed 64-bit integer dividend.
/// @param[in] modulus Positive divisor (`> 0`).
/// @return Remainder in `[0, modulus)`.
[[nodiscard]] constexpr Int32 euclideanMod(const Int64 value, const UInt32 modulus) noexcept
{
    const Int64 m = static_cast<Int64>(modulus);
    Int64 r = value % m;
    if (r < 0)
    {
        r += m;
    }
    return static_cast<Int32>(r);
}

/// @brief Computes the fractional part `x - floor(x)` in `[0, 1)`.
/// @param[in] value Input floating-point value.
/// @return Fractional part in `[0, 1)`.
[[nodiscard]] Float32 fracFloat(const Float32 value) noexcept
{
    const Float32 floored = std::floor(value);
    Float32 result = value - floored;
    if (result >= 1.0f)
    {
        result = 0.0f;
    }
    else if (result < 0.0f)
    {
        result = 0.0f;
    }
    return result;
}

/// @brief Populates world-space bounds on `slab` from its logical `[minVoxel, maxVoxel)` range.
/// @param[in] originWorld World-space minimum corner of the level.
/// @param[in] voxelSize World-space voxel edge length.
/// @param[in,out] slab Slab whose `minVoxel` and `maxVoxel` are already populated.
void populateSlabWorldBounds(const Float32 originWorld[3], const Float32 voxelSize, Clipmap3DUpdateSlab& slab) noexcept
{
    for (UInt32 axis = 0u; axis < 3u; ++axis)
    {
        slab.worldMin[axis] = originWorld[axis] + static_cast<Float32>(slab.minVoxel[axis]) * voxelSize;
        slab.worldMax[axis] = originWorld[axis] + static_cast<Float32>(slab.maxVoxel[axis]) * voxelSize;
    }
}

/// @brief Computes a full-volume update slab covering `[0, resolution)^3`.
/// @param[in] resolution Voxels per axis.
/// @param[in] originWorld World-space minimum corner of the level.
/// @param[in] voxelSize World-space voxel edge length.
/// @param[out] outSlab Populated full-volume slab.
void makeFullUpdateSlab(
    const UInt32 resolution, const Float32 originWorld[3], const Float32 voxelSize, Clipmap3DUpdateSlab& outSlab
) noexcept
{
    outSlab = Clipmap3DUpdateSlab{};
    outSlab.minVoxel[0] = 0u;
    outSlab.minVoxel[1] = 0u;
    outSlab.minVoxel[2] = 0u;
    outSlab.maxVoxel[0] = resolution;
    outSlab.maxVoxel[1] = resolution;
    outSlab.maxVoxel[2] = resolution;
    outSlab.isFullUpdate = true;
    populateSlabWorldBounds(originWorld, voxelSize, outSlab);
}

}   // namespace

Clipmap3D::Clipmap3D(const Clipmap3DDesc& desc) noexcept
{
    initializeFromDesc(desc);
}

void Clipmap3D::configure(const Clipmap3DDesc& desc) noexcept
{
    initializeFromDesc(desc);
}

void Clipmap3D::reset() noexcept
{
    for (UInt32 i = 0u; i < kClipmap3DMaxLevels; ++i)
    {
        m_levels[i].originVoxel[0] = 0;
        m_levels[i].originVoxel[1] = 0;
        m_levels[i].originVoxel[2] = 0;
        m_levels[i].isInitialized = false;
        m_gpuData[i] = Clipmap3DLevelGpuData{};
        m_updates[i] = Clipmap3DLevelUpdate{};
        m_updates[i].levelIndex = i;
    }

    const UInt64 voxelsPerLevel = static_cast<UInt64>(m_desc.resolution) * static_cast<UInt64>(m_desc.resolution) *
                                  static_cast<UInt64>(m_desc.resolution);
    m_stats = Clipmap3DStats{};
    m_stats.levelCount = m_desc.levelCount;
    m_stats.totalVoxelsAcrossLevels = voxelsPerLevel * static_cast<UInt64>(m_desc.levelCount);
}

void Clipmap3D::update(const math::Vector3F& focusPosition) noexcept
{
    const UInt64 voxelsPerLevel = static_cast<UInt64>(m_desc.resolution) * static_cast<UInt64>(m_desc.resolution) *
                                  static_cast<UInt64>(m_desc.resolution);

    m_stats = Clipmap3DStats{};
    m_stats.levelCount = m_desc.levelCount;
    m_stats.totalVoxelsAcrossLevels = voxelsPerLevel * static_cast<UInt64>(m_desc.levelCount);

    for (UInt32 level = 0u; level < m_desc.levelCount; ++level)
    {
        updateLevel(level, focusPosition);

        const Clipmap3DLevelUpdate& levelUpdate = m_updates[level];
        if (levelUpdate.isFullUpdate)
        {
            ++m_stats.fullUpdateLevelCount;
        }
        else if (levelUpdate.slabCount > 0u)
        {
            ++m_stats.partialUpdateLevelCount;
        }
        else
        {
            ++m_stats.stationaryLevelCount;
        }
        m_stats.totalSlabsThisFrame += levelUpdate.slabCount;
        m_stats.updatedVoxelsThisFrame += levelUpdate.updatedVoxelCount;
    }
}

const Clipmap3DDesc& Clipmap3D::getDesc() const noexcept
{
    return m_desc;
}

UInt32 Clipmap3D::getLevelCount() const noexcept
{
    return m_desc.levelCount;
}

bool Clipmap3D::isInitialized() const noexcept
{
    return (m_desc.levelCount > 0u) && m_levels[0].isInitialized;
}

const Clipmap3DLevelUpdate& Clipmap3D::getLevelUpdate(const UInt32 level) const noexcept
{
    const UInt32 clamped = (level < m_desc.levelCount) ? level : 0u;
    return m_updates[clamped];
}

const Clipmap3DLevelGpuData& Clipmap3D::getLevelGpuData(const UInt32 level) const noexcept
{
    const UInt32 clamped = (level < m_desc.levelCount) ? level : 0u;
    return m_gpuData[clamped];
}

gp::ConstVectorView<Clipmap3DLevelGpuData> Clipmap3D::getAllLevelGpuData() const noexcept
{
    return gp::ConstVectorView<Clipmap3DLevelGpuData>(m_gpuData, m_desc.levelCount);
}

const Clipmap3DStats& Clipmap3D::getStats() const noexcept
{
    return m_stats;
}

bool Clipmap3D::logicalToPhysical(
    const UInt32 level, const UInt32 lx, const UInt32 ly, const UInt32 lz, UInt32 outPhysical[3]
) const noexcept
{
    if (level >= m_desc.levelCount || !m_levels[level].isInitialized || lx >= m_desc.resolution ||
        ly >= m_desc.resolution || lz >= m_desc.resolution)
    {
        return false;
    }

    const Clipmap3DLevelGpuData& gpu = m_gpuData[level];
    const UInt32 res = m_desc.resolution;
    outPhysical[0] = (static_cast<UInt32>(gpu.toroidalOrigin[0]) + lx) % res;
    outPhysical[1] = (static_cast<UInt32>(gpu.toroidalOrigin[1]) + ly) % res;
    outPhysical[2] = (static_cast<UInt32>(gpu.toroidalOrigin[2]) + lz) % res;
    return true;
}

bool Clipmap3D::worldToLogicalVoxel(
    const UInt32 level, const math::Vector3F& worldPos, UInt32 outLogical[3]
) const noexcept
{
    if (level >= m_desc.levelCount || !m_levels[level].isInitialized)
    {
        return false;
    }

    const Clipmap3DLevelGpuData& gpu = m_gpuData[level];
    const Float32 halfExtent = gpu.centerAndHalfExtent[3];
    const Float32 invVoxelSize = gpu.voxelSizeAndInvExtent[1];
    const Float32 coords[3] = { worldPos.x, worldPos.y, worldPos.z };

    for (UInt32 axis = 0u; axis < 3u; ++axis)
    {
        const Float32 originWorld = gpu.centerAndHalfExtent[axis] - halfExtent;
        const Int32 voxel = static_cast<Int32>(std::floor((coords[axis] - originWorld) * invVoxelSize));
        if (voxel < 0 || voxel >= static_cast<Int32>(m_desc.resolution))
        {
            return false;
        }
        outLogical[axis] = static_cast<UInt32>(voxel);
    }
    return true;
}

bool Clipmap3D::worldToToroidalUvw(const UInt32 level, const math::Vector3F& worldPos, Float32 outUvw[3]) const noexcept
{
    if (level >= m_desc.levelCount || !m_levels[level].isInitialized)
    {
        return false;
    }

    const Clipmap3DLevelGpuData& gpu = m_gpuData[level];
    const Float32 invSize = gpu.voxelSizeAndInvExtent[2];
    const Float32 coords[3] = { worldPos.x, worldPos.y, worldPos.z };
    for (UInt32 axis = 0u; axis < 3u; ++axis)
    {
        outUvw[axis] = fracFloat(coords[axis] * invSize + gpu.worldToUvAdd[axis]);
    }
    return true;
}

UInt32 Clipmap3D::selectLevel(const math::Vector3F& worldPos, const Float32 marginVoxels) const noexcept
{
    const Float32 safeMargin = (marginVoxels > 0.0f) ? marginVoxels : 0.0f;
    for (UInt32 level = 0u; level < m_desc.levelCount; ++level)
    {
        if (!m_levels[level].isInitialized)
        {
            continue;
        }
        const Clipmap3DLevelGpuData& gpu = m_gpuData[level];
        const Float32 maxOffset = gpu.centerAndHalfExtent[3] - safeMargin * gpu.voxelSizeAndInvExtent[0];
        if (maxOffset <= 0.0f)
        {
            continue;
        }
        const Float32 dx = gp::math::abs(worldPos.x - gpu.centerAndHalfExtent[0]);
        const Float32 dy = gp::math::abs(worldPos.y - gpu.centerAndHalfExtent[1]);
        const Float32 dz = gp::math::abs(worldPos.z - gpu.centerAndHalfExtent[2]);
        if (dx <= maxOffset && dy <= maxOffset && dz <= maxOffset)
        {
            return level;
        }
    }
    return kClipmap3DInvalidLevel;
}

void Clipmap3D::initializeFromDesc(const Clipmap3DDesc& desc) noexcept
{
    m_desc.resolution = (desc.resolution >= 2u) ? desc.resolution : 2u;
    m_desc.snapGranularity = gp::math::clamp(desc.snapGranularity, 1u, m_desc.resolution);
    m_desc.levelCount = gp::math::clamp(desc.levelCount, 1u, kClipmap3DMaxLevels);
    m_desc.level0HalfExtent = (desc.level0HalfExtent > 1e-3f) ? desc.level0HalfExtent : 16.0f;
    m_desc.extentScale = (desc.extentScale >= 1.25f) ? desc.extentScale : 2.0f;

    Float32 extent = m_desc.level0HalfExtent;
    for (UInt32 level = 0u; level < kClipmap3DMaxLevels; ++level)
    {
        m_levels[level].halfExtent = extent;
        m_levels[level].voxelSize = (2.0f * extent) / static_cast<Float32>(m_desc.resolution);
        extent *= m_desc.extentScale;
    }

    reset();
}

void Clipmap3D::updateLevel(const UInt32 level, const math::Vector3F& focusPosition) noexcept
{
    LevelState& state = m_levels[level];
    Clipmap3DLevelGpuData& gpu = m_gpuData[level];
    Clipmap3DLevelUpdate& outUpdate = m_updates[level];

    const UInt32 res = m_desc.resolution;
    const UInt64 totalVoxels = static_cast<UInt64>(res) * static_cast<UInt64>(res) * static_cast<UInt64>(res);
    const Float32 voxelSize = state.voxelSize;
    const Float32 halfExtent = state.halfExtent;
    const Float32 fullSize = 2.0f * halfExtent;
    const Float32 snapWorld = voxelSize * static_cast<Float32>(m_desc.snapGranularity);
    const Int64 halfResVoxels = static_cast<Int64>(res / 2u);

    const Float32 focusCoords[3] = { focusPosition.x, focusPosition.y, focusPosition.z };
    Int64 newOriginVoxel[3]{};
    Float32 snappedCenter[3]{};
    Float32 originWorld[3]{};

    for (UInt32 axis = 0u; axis < 3u; ++axis)
    {
        const Int64 snappedQuantum = static_cast<Int64>(std::llround(focusCoords[axis] / snapWorld));
        const Int64 snappedCenterVoxel = snappedQuantum * static_cast<Int64>(m_desc.snapGranularity);
        newOriginVoxel[axis] = snappedCenterVoxel - halfResVoxels;
        originWorld[axis] = static_cast<Float32>(newOriginVoxel[axis]) * voxelSize;
        snappedCenter[axis] = originWorld[axis] + halfExtent;
    }

    outUpdate = Clipmap3DLevelUpdate{};
    outUpdate.levelIndex = level;
    outUpdate.totalVoxelCount = totalVoxels;

    bool requiresFullUpdate = !state.isInitialized;
    Int64 delta[3]{};
    if (state.isInitialized)
    {
        for (UInt32 axis = 0u; axis < 3u; ++axis)
        {
            delta[axis] = newOriginVoxel[axis] - state.originVoxel[axis];
            outUpdate.scrollDeltaVoxels[axis] = delta[axis];
            const Int64 absDelta = (delta[axis] >= 0) ? delta[axis] : -delta[axis];
            if (absDelta >= static_cast<Int64>(res))
            {
                requiresFullUpdate = true;
            }
        }
    }

    if (requiresFullUpdate)
    {
        outUpdate.isFullUpdate = true;
        outUpdate.slabCount = 1u;
        makeFullUpdateSlab(res, originWorld, voxelSize, outUpdate.slabs[0]);
        outUpdate.updatedVoxelCount = totalVoxels;
    }
    else
    {
        // Partition `[0, res)^3 \ OldBox` into at most 3 strictly disjoint slabs (X, trimmed Y, trimmed Z).
        UInt32 remMinX = 0u;
        UInt32 remMaxX = res;
        UInt32 remMinY = 0u;
        UInt32 remMaxY = res;

        if (delta[0] != 0)
        {
            Clipmap3DUpdateSlab& slab = outUpdate.slabs[outUpdate.slabCount++];
            slab = Clipmap3DUpdateSlab{};
            if (delta[0] > 0)
            {
                const UInt32 shift = static_cast<UInt32>(delta[0]);
                slab.minVoxel[0] = res - shift;
                slab.maxVoxel[0] = res;
                remMinX = 0u;
                remMaxX = res - shift;
            }
            else
            {
                const UInt32 shift = static_cast<UInt32>(-delta[0]);
                slab.minVoxel[0] = 0u;
                slab.maxVoxel[0] = shift;
                remMinX = shift;
                remMaxX = res;
            }
            slab.minVoxel[1] = 0u;
            slab.maxVoxel[1] = res;
            slab.minVoxel[2] = 0u;
            slab.maxVoxel[2] = res;
            populateSlabWorldBounds(originWorld, voxelSize, slab);
            outUpdate.updatedVoxelCount += slab.getVoxelCount();
        }

        if (delta[1] != 0 && remMaxX > remMinX)
        {
            Clipmap3DUpdateSlab& slab = outUpdate.slabs[outUpdate.slabCount++];
            slab = Clipmap3DUpdateSlab{};
            slab.minVoxel[0] = remMinX;
            slab.maxVoxel[0] = remMaxX;
            if (delta[1] > 0)
            {
                const UInt32 shift = static_cast<UInt32>(delta[1]);
                slab.minVoxel[1] = res - shift;
                slab.maxVoxel[1] = res;
                remMinY = 0u;
                remMaxY = res - shift;
            }
            else
            {
                const UInt32 shift = static_cast<UInt32>(-delta[1]);
                slab.minVoxel[1] = 0u;
                slab.maxVoxel[1] = shift;
                remMinY = shift;
                remMaxY = res;
            }
            slab.minVoxel[2] = 0u;
            slab.maxVoxel[2] = res;
            populateSlabWorldBounds(originWorld, voxelSize, slab);
            outUpdate.updatedVoxelCount += slab.getVoxelCount();
        }

        if (delta[2] != 0 && remMaxX > remMinX && remMaxY > remMinY)
        {
            Clipmap3DUpdateSlab& slab = outUpdate.slabs[outUpdate.slabCount++];
            slab = Clipmap3DUpdateSlab{};
            slab.minVoxel[0] = remMinX;
            slab.maxVoxel[0] = remMaxX;
            slab.minVoxel[1] = remMinY;
            slab.maxVoxel[1] = remMaxY;
            if (delta[2] > 0)
            {
                const UInt32 shift = static_cast<UInt32>(delta[2]);
                slab.minVoxel[2] = res - shift;
                slab.maxVoxel[2] = res;
            }
            else
            {
                const UInt32 shift = static_cast<UInt32>(-delta[2]);
                slab.minVoxel[2] = 0u;
                slab.maxVoxel[2] = shift;
            }
            populateSlabWorldBounds(originWorld, voxelSize, slab);
            outUpdate.updatedVoxelCount += slab.getVoxelCount();
        }
    }

    state.originVoxel[0] = newOriginVoxel[0];
    state.originVoxel[1] = newOriginVoxel[1];
    state.originVoxel[2] = newOriginVoxel[2];
    state.isInitialized = true;

    const Float32 invFullSize = 1.0f / fullSize;
    gpu.centerAndHalfExtent[0] = snappedCenter[0];
    gpu.centerAndHalfExtent[1] = snappedCenter[1];
    gpu.centerAndHalfExtent[2] = snappedCenter[2];
    gpu.centerAndHalfExtent[3] = halfExtent;

    gpu.voxelSizeAndInvExtent[0] = voxelSize;
    gpu.voxelSizeAndInvExtent[1] = 1.0f / voxelSize;
    gpu.voxelSizeAndInvExtent[2] = invFullSize;
    gpu.voxelSizeAndInvExtent[3] = static_cast<Float32>(res);

    gpu.toroidalOrigin[3] = static_cast<Int32>(res);
    gpu.worldToUvAdd[3] = 0.0f;

    for (UInt32 axis = 0u; axis < 3u; ++axis)
    {
        const Int32 wrappedOrigin = euclideanMod(newOriginVoxel[axis], res);
        gpu.toroidalOrigin[axis] = wrappedOrigin;
        // At logical voxel center `originWorld + (lx + 0.5) * voxelSize`,
        // `worldPos * invFullSize + worldToUvAdd = (wrappedOrigin + lx + 0.5) / res`.
        gpu.worldToUvAdd[axis] = (static_cast<Float32>(wrappedOrigin) * voxelSize - originWorld[axis]) * invFullSize;
    }
}

}   // namespace gp::renderer
