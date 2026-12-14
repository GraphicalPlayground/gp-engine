// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "maths/base/Arithmetic.hpp"
#include "memory/Memory.hpp"
#include <cmath>
#include <type_traits>

namespace gp::rendercore
{

/// @brief Edge resolution in voxels of one sparse mesh SDF brick (`8 x 8 x 8 = 512` voxels).
inline constexpr UInt32 kMeshSdfBrickDim = 8u;

/// @brief Total voxels stored in one dense narrow-band SDF brick (`8^3 = 512`).
inline constexpr UInt32 kMeshSdfBrickVoxelCount = kMeshSdfBrickDim * kMeshSdfBrickDim * kMeshSdfBrickDim;

/// @brief Maximum number of mip levels in one cooked per-mesh SDF (`mip 0` finest down to `1x1x1` brick).
inline constexpr UInt32 kMeshSdfMaxMipCount = 4u;

/// @brief Current wire version of `ChunkType::DistanceField`.
inline constexpr UInt32 kMeshSdfFormatVersion = 1u;

/// @brief Indirection sentinel indicating a brick lies entirely outside the narrow band (`+narrowBandHalfWidth`).
inline constexpr UInt32 kMeshSdfInvalidBrick = 0xFFFFFFFFu;

/// @brief Indirection sentinel indicating a brick lies entirely inside the solid interior (`-narrowBandHalfWidth`).
inline constexpr UInt32 kMeshSdfSolidInsideBrick = 0xFFFFFFFEu;

/// @brief Per-mip descriptor inside a cooked `ChunkType::DistanceField` chunk (32 bytes).
struct MeshSdfMipHeader
{
    /// @brief Number of `8^3` bricks along `(x, y, z)` at this mip (`voxelDim = brickCount * 8`).
    UInt32 brickCount[3]{};

    /// @brief Starting index (in `UInt32` elements) into the chunk's indirection table.
    UInt32 firstIndirectionOffset{ 0u };

    /// @brief Starting brick index in the chunk's dense narrow-band brick payload.
    UInt32 firstBrickIndex{ 0u };

    /// @brief Number of dense narrow-band bricks stored for this mip.
    UInt32 residentBrickCount{ 0u };

    /// @brief Local-space voxel edge length at this mip.
    Float32 voxelSize{ 0.0f };

    /// @brief Explicit padding to 32 bytes; always `0`.
    UInt32 reserved{ 0u };

    /// @brief Returns the total number of indirection cells (`brickCount.x * brickCount.y * brickCount.z`).
    /// @return Cell count in 64-bit arithmetic.
    [[nodiscard]] constexpr UInt64 getIndirectionCellCount() const noexcept
    {
        return static_cast<UInt64>(brickCount[0]) * static_cast<UInt64>(brickCount[1]) *
               static_cast<UInt64>(brickCount[2]);
    }
};

static_assert(sizeof(MeshSdfMipHeader) == 32u, "MeshSdfMipHeader must be 32 bytes.");
static_assert(std::is_trivially_copyable_v<MeshSdfMipHeader>, "MeshSdfMipHeader is serialized raw.");

/// @brief Root header of a cooked `ChunkType::DistanceField` chunk (64 bytes, one cache line).
/// @details Chunk byte layout:
///          1. `MeshSdfHeader` (64 bytes)
///          2. `MeshSdfMipHeader[mipCount]` (`32 * mipCount` bytes)
///          3. `UInt32 indirection[totalIndirectionCount]` (`4 * totalIndirectionCount` bytes)
///          4. `UInt8 bricks[totalBrickCount * kMeshSdfBrickVoxelCount]` (`512 * totalBrickCount` bytes)
struct MeshSdfHeader
{
    /// @brief Padded local-space minimum corner of the SDF volume.
    Float32 localBoundsMin[3]{};

    /// @brief Half-width `W` of the quantized narrow band `[-W, +W]` in local mesh units.
    Float32 narrowBandHalfWidth{ 0.0f };

    /// @brief Padded local-space maximum corner of the SDF volume.
    Float32 localBoundsMax[3]{};

    /// @brief Number of mip levels (`[1, kMeshSdfMaxMipCount]`).
    UInt32 mipCount{ 0u };

    /// @brief Total `UInt32` entries across all mips' indirection tables.
    UInt32 totalIndirectionCount{ 0u };

    /// @brief Total dense narrow-band `8^3` bricks stored across all mips.
    UInt32 totalBrickCount{ 0u };

    /// @brief Bit 0 (`1u`): mesh has open / two-sided geometry.
    UInt32 flags{ 0u };

    /// @brief Format version (`kMeshSdfFormatVersion`).
    UInt32 version{ kMeshSdfFormatVersion };

    /// @brief Explicit padding to 64 bytes; always `0`.
    UInt32 reserved[4]{};
};

static_assert(sizeof(MeshSdfHeader) == 64u, "MeshSdfHeader must be 64 bytes.");
static_assert(std::is_trivially_copyable_v<MeshSdfHeader>, "MeshSdfHeader is serialized raw.");

/// @brief Quantizes a local-space signed distance in `[-narrowBandHalfWidth, +narrowBandHalfWidth]` to `UInt8`.
/// @param[in] signedDistance Signed distance in local mesh units.
/// @param[in] narrowBandHalfWidth Positive narrow-band half-width `W`.
/// @return Quantized `UInt8` in `[0, 255]` (`0` = `-W`, `255` = `+W`).
[[nodiscard]] inline UInt8
    encodeMeshSdfDistance(const Float32 signedDistance, const Float32 narrowBandHalfWidth) noexcept
{
    if (narrowBandHalfWidth <= 1e-6f)
    {
        return (signedDistance >= 0.0f) ? 255u : 0u;
    }
    const Float32 normalized = gp::math::clamp(signedDistance / narrowBandHalfWidth, -1.0f, 1.0f);
    const Float32 unorm = normalized * 0.5f + 0.5f;
    return static_cast<UInt8>(gp::math::clamp(static_cast<Int32>(std::lround(unorm * 255.0f)), 0, 255));
}

/// @brief Decodes a quantized `UInt8` SDF voxel back to a local-space signed distance in `[-W, +W]`.
/// @param[in] quantized Quantized voxel value in `[0, 255]`.
/// @param[in] narrowBandHalfWidth Positive narrow-band half-width `W`.
/// @return Signed distance in local mesh units.
[[nodiscard]] constexpr Float32 decodeMeshSdfDistance(const UInt8 quantized, const Float32 narrowBandHalfWidth) noexcept
{
    const Float32 unorm = static_cast<Float32>(quantized) / 255.0f;
    return (unorm * 2.0f - 1.0f) * narrowBandHalfWidth;
}

/// @brief Validates a raw `ChunkType::DistanceField` byte buffer (trust boundary).
/// @details Checks header version, mip count, positive bounds and narrow band, 64-bit byte-size equality, and
///          per-mip indirection/brick bounds so untrusted cooked assets cannot overflow GPU upload buffers.
/// @param[in] bytes Raw chunk bytes.
/// @return True when the chunk is structurally valid; false otherwise.
[[nodiscard]] inline bool isValidMeshSdfChunk(const gp::ConstVectorView<UInt8> bytes) noexcept
{
    if (bytes.size() < sizeof(MeshSdfHeader))
    {
        return false;
    }

    MeshSdfHeader header{};
    gp::memory::copyMemory(&header, bytes.data(), sizeof(MeshSdfHeader));

    if (header.version != kMeshSdfFormatVersion || header.mipCount == 0u || header.mipCount > kMeshSdfMaxMipCount ||
        header.narrowBandHalfWidth <= 0.0f)
    {
        return false;
    }
    for (UInt32 axis = 0u; axis < 3u; ++axis)
    {
        if (header.localBoundsMax[axis] <= header.localBoundsMin[axis])
        {
            return false;
        }
    }

    const UInt64 mipTableBytes = static_cast<UInt64>(header.mipCount) * sizeof(MeshSdfMipHeader);
    const UInt64 indirectionBytes = static_cast<UInt64>(header.totalIndirectionCount) * sizeof(UInt32);
    const UInt64 brickBytes = static_cast<UInt64>(header.totalBrickCount) * kMeshSdfBrickVoxelCount;
    const UInt64 expectedSize = sizeof(MeshSdfHeader) + mipTableBytes + indirectionBytes + brickBytes;
    if (static_cast<UInt64>(bytes.size()) != expectedSize)
    {
        return false;
    }

    const UInt8* const mipPtr = bytes.data() + sizeof(MeshSdfHeader);
    const UInt8* const indirectionPtr = mipPtr + mipTableBytes;

    for (UInt32 m = 0u; m < header.mipCount; ++m)
    {
        MeshSdfMipHeader mip{};
        gp::memory::copyMemory(
            &mip, mipPtr + static_cast<USize>(m) * sizeof(MeshSdfMipHeader), sizeof(MeshSdfMipHeader)
        );
        if (mip.brickCount[0] == 0u || mip.brickCount[1] == 0u || mip.brickCount[2] == 0u || mip.voxelSize <= 0.0f)
        {
            return false;
        }
        const UInt64 cells = mip.getIndirectionCellCount();
        if (static_cast<UInt64>(mip.firstIndirectionOffset) + cells > header.totalIndirectionCount)
        {
            return false;
        }
        if (static_cast<UInt64>(mip.firstBrickIndex) + mip.residentBrickCount > header.totalBrickCount)
        {
            return false;
        }

        for (UInt64 c = 0ULL; c < cells; ++c)
        {
            UInt32 brickIdx = 0u;
            gp::memory::copyMemory(
                &brickIdx,
                indirectionPtr + (static_cast<UInt64>(mip.firstIndirectionOffset) + c) * sizeof(UInt32),
                sizeof(UInt32)
            );
            if (brickIdx != kMeshSdfInvalidBrick && brickIdx != kMeshSdfSolidInsideBrick &&
                brickIdx >= header.totalBrickCount)
            {
                return false;
            }
        }
    }

    return true;
}

}   // namespace gp::rendercore
