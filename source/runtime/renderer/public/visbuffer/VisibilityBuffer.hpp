// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "maths/base/Arithmetic.hpp"
#include "RHIPixelFormat.hpp"
#include "virtualgeometry/ClusterCulling.hpp"
#include <cmath>   // IWYU pragma: keep
#include <type_traits>

namespace gp::renderer
{

/// @brief Compute workgroup size (threads along X) used by `MicropolyRaster.hlsl:mainCS` (1 workgroup per SW cluster).
inline constexpr UInt32 kSwRasterGroupSize = 128u;

/// @brief Uniform buffer payload matching `$Globals` of `MicropolyRaster.hlsl:mainCS` (80 bytes).
struct SwRasterParams
{
public:
    Float32 viewProj[16]{};     ///< Current view-projection matrix (Reverse-Z).
    UInt32 rasterParams[4]{};   ///< `x`: width, `y`: height, `z`: cullBackfaces (0/1), `w`: unused.
};

static_assert(sizeof(SwRasterParams) == 80u, "SwRasterParams must match MicropolyRaster.hlsl $Globals (80 bytes).");
static_assert(std::is_trivially_copyable_v<SwRasterParams>);

/// @brief Pixel format of the hardware-rasterized Visibility Buffer (`R32_UInt` paired with Reverse-Z `D32_Float`).
/// @details Uses 32 bits per pixel (half the bandwidth of `R64_UInt`) for hardware rasterization while reserving
///          `R64_UInt` (`(asuint(depth) << 32) | visId`) for lock-free 64-bit `InterlockedMax` software rasterization.
inline constexpr gp::rhi::PixelFormat kVisBufferFormat = gp::rhi::PixelFormat::R32_UInt;

/// @brief Sentinel Visibility Buffer value written on clear for empty / sky pixels.
inline constexpr UInt32 kVisBufferEmptyId = 0u;

/// @brief Number of low bits storing the cluster-local triangle index (`[0, 127]`, covering `kMaxMeshletTriangles`).
inline constexpr UInt32 kVisBufferTriangleIdBits = 7u;

/// @brief Bitmask extracting the cluster-local triangle index from a packed Visibility Buffer ID.
inline constexpr UInt32 kVisBufferTriangleIdMask = (1u << kVisBufferTriangleIdBits) - 1u;

/// @brief Maximum representable cluster-local triangle index (`127`, exceeding `kMaxMeshletTriangles = 124`).
inline constexpr UInt32 kVisBufferMaxTriangleId = kVisBufferTriangleIdMask;

/// @brief Number of high bits storing `visibleClusterSlot + 1` (`0` reserved for `kVisBufferEmptyId`).
inline constexpr UInt32 kVisBufferClusterSlotBits = 32u - kVisBufferTriangleIdBits;

/// @brief Maximum representable zero-based index into `gVisibleClusters` (`(1 << 25) - 2 = 33,554,430`).
inline constexpr UInt32 kVisBufferMaxClusterSlot = (1u << kVisBufferClusterSlotBits) - 2u;

/// @brief Unpacked geometric identity resolved from a Visibility Buffer pixel and `gVisibleClusters`.
/// @details Recovers the full 32-bit `(instanceId, clusterId, triangleId)` tuple without bit-budget pressure on
///          instance or meshlet counts.
struct VisBufferHit
{
    UInt32 instanceId{ 0u };           ///< GPU Scene draw slot (`gWorldFromLocal[instanceId]`).
    UInt32 clusterId{ 0u };            ///< Global `Meshlet` index inside `GeometryPool`.
    UInt32 triangleId{ 0u };           ///< Cluster-local triangle index (`[0, triangleCount)`).
    UInt32 materialIndex{ 0u };        ///< Resolved global `GpuMaterial` table index.
    UInt32 visibleClusterSlot{ 0u };   ///< Compacted index inside `gVisibleClusters`.
    bool isValid{ false };             ///< True when the pixel hit geometry and resolved within bounds.
};

/// @brief Packs a compacted visible-cluster slot and cluster-local triangle ID into a 32-bit Visibility Buffer ID.
/// @details Stores `(visibleClusterSlot + 1)` in bits `[7..31]` and `triangleId` in bits `[0..6]`, guaranteeing every
///          valid hit is strictly non-zero so `0u` remains an unambiguous sky/empty sentinel.
/// @param[in] visibleClusterSlot Zero-based index into `gVisibleClusters` (`<= kVisBufferMaxClusterSlot`).
/// @param[in] triangleId Cluster-local triangle index (`<= kVisBufferMaxTriangleId`).
/// @return Packed non-zero Visibility Buffer ID, or `kVisBufferEmptyId` (`0u`) if either input exceeds its bit budget.
[[nodiscard]] constexpr UInt32 packVisBufferId(const UInt32 visibleClusterSlot, const UInt32 triangleId) noexcept
{
    if (visibleClusterSlot > kVisBufferMaxClusterSlot || triangleId > kVisBufferMaxTriangleId)
    {
        return kVisBufferEmptyId;
    }
    return ((visibleClusterSlot + 1u) << kVisBufferTriangleIdBits) | (triangleId & kVisBufferTriangleIdMask);
}

/// @brief Returns true when `visId` encodes a valid geometry hit rather than the empty/sky sentinel.
/// @param[in] visId Packed 32-bit Visibility Buffer ID.
/// @return True if `visId != kVisBufferEmptyId`.
[[nodiscard]] constexpr bool isVisBufferValid(const UInt32 visId) noexcept
{
    return (visId >> kVisBufferTriangleIdBits) != 0u;
}

/// @brief Extracts the zero-based `gVisibleClusters` slot from a valid packed Visibility Buffer ID.
/// @note Caller must ensure `isVisBufferValid(visId)` is true before calling.
/// @param[in] visId Valid packed 32-bit Visibility Buffer ID.
/// @return Zero-based index into `gVisibleClusters`.
[[nodiscard]] constexpr UInt32 unpackVisBufferClusterSlot(const UInt32 visId) noexcept
{
    return (visId >> kVisBufferTriangleIdBits) - 1u;
}

/// @brief Extracts the cluster-local triangle index from a valid packed Visibility Buffer ID.
/// @param[in] visId Valid packed 32-bit Visibility Buffer ID.
/// @return Cluster-local triangle index in `[0, kVisBufferMaxTriangleId]`.
[[nodiscard]] constexpr UInt32 unpackVisBufferTriangleId(const UInt32 visId) noexcept
{
    return visId & kVisBufferTriangleIdMask;
}

/// @brief Packs Reverse-Z IEEE-754 depth bits and a 32-bit Visibility Buffer ID into a 64-bit atomic word.
/// @details Matches the compute software rasterizer's lock-free `InterlockedMax` ordering (`depth` in high 32 bits).
/// @param[in] depthBits Bit-cast `UInt32` representation of a non-negative Reverse-Z depth in `[0.0, 1.0]`.
/// @param[in] visId Packed 32-bit Visibility Buffer ID.
/// @return Packed 64-bit `(depthBits, visId)` word.
[[nodiscard]] constexpr UInt64 packVisBuffer64(const UInt32 depthBits, const UInt32 visId) noexcept
{
    return (static_cast<UInt64>(depthBits) << 32u) | static_cast<UInt64>(visId);
}

/// @brief Extracts the 32-bit Reverse-Z depth bits from a packed 64-bit Visibility Buffer word.
/// @param[in] packed64 Packed 64-bit `(depthBits, visId)` word.
/// @return Bit-cast `UInt32` depth value.
[[nodiscard]] constexpr UInt32 unpackVisBuffer64DepthBits(const UInt64 packed64) noexcept
{
    return static_cast<UInt32>(packed64 >> 32u);
}

/// @brief Extracts the 32-bit Visibility Buffer ID from a packed 64-bit Visibility Buffer word.
/// @param[in] packed64 Packed 64-bit `(depthBits, visId)` word.
/// @return Packed 32-bit Visibility Buffer ID.
[[nodiscard]] constexpr UInt32 unpackVisBuffer64Id(const UInt64 packed64) noexcept
{
    return static_cast<UInt32>(packed64 & 0xFFFFFFFFull);
}

/// @brief Resolves a packed 32-bit Visibility Buffer ID against the compacted `VisibleCluster` table.
/// @param[in] visId Packed 32-bit Visibility Buffer ID read from the Visibility Buffer texture.
/// @param[in] visibleClusters Compacted `VisibleCluster` records produced by `ClusterCull`.
/// @return Resolved `VisBufferHit` with `isValid == true` on success, or default-invalid on sky / out-of-bounds slot.
[[nodiscard]] constexpr VisBufferHit
    resolveVisBufferHit(const UInt32 visId, const ConstVectorView<rendercore::VisibleCluster> visibleClusters) noexcept
{
    if (!isVisBufferValid(visId))
    {
        return VisBufferHit{};
    }
    const UInt32 slot = unpackVisBufferClusterSlot(visId);
    if (slot >= static_cast<UInt32>(visibleClusters.size()))
    {
        return VisBufferHit{};
    }
    const rendercore::VisibleCluster& cluster = visibleClusters[slot];
    VisBufferHit hit{};
    hit.instanceId = cluster.instanceIndex;
    hit.clusterId = cluster.meshletIndex;
    hit.triangleId = unpackVisBufferTriangleId(visId);
    hit.materialIndex = cluster.materialIndex;
    hit.visibleClusterSlot = slot;
    hit.isValid = true;
    return hit;
}

/// @brief Perspective-correct barycentrics and exact analytic screen-space derivatives (`ddx`/`ddy`).
/// @details CPU mirror of `VisBufferBarycentrics` in `source/shaders/private/visbuffer/VisBufferResolve.hlsli`.
struct VisBufferBarycentrics
{
    Float32 lambda[3]{ 0.0f, 0.0f, 0.0f };   ///< Perspective-correct weights `(w0, w1, w2)`.
    Float32 ddx[3]{ 0.0f, 0.0f, 0.0f };      ///< Analytic partial derivative `d(lambda) / d(pixelX)`.
    Float32 ddy[3]{ 0.0f, 0.0f, 0.0f };      ///< Analytic partial derivative `d(lambda) / d(pixelY)` (top-down Y).
    Float32 depth{ 0.0f };                   ///< Interpolated Reverse-Z NDC depth.
};

/// @brief Computes perspective-correct barycentrics and exact analytic screen-space derivatives (`ddx` / `ddy`)
///        matching `computeVisBufferBarycentrics` in `VisBufferResolve.hlsli`.
/// @param[in] clip0 Clip-space vertex 0 (`xyzw`).
/// @param[in] clip1 Clip-space vertex 1 (`xyzw`).
/// @param[in] clip2 Clip-space vertex 2 (`xyzw`).
/// @param[in] pixelNdcX Sample NDC X coordinate in `[-1, +1]`.
/// @param[in] pixelNdcY Sample NDC Y coordinate in `[-1, +1]` (`+1` top, `-1` bottom).
/// @param[in] invViewportWidth `1.0f / viewportWidth`.
/// @param[in] invViewportHeight `1.0f / viewportHeight`.
/// @return Perspective-correct barycentrics and analytic screen-space derivatives.
[[nodiscard]] inline VisBufferBarycentrics computeVisBufferBarycentrics(
    const Float32 (&clip0)[4],
    const Float32 (&clip1)[4],
    const Float32 (&clip2)[4],
    const Float32 pixelNdcX,
    const Float32 pixelNdcY,
    const Float32 invViewportWidth,
    const Float32 invViewportHeight
) noexcept
{
    const Float32 invW[3] = {
        (gp::math::abs(clip0[3]) > 1e-7f) ? (1.0f / clip0[3]) : 0.0f,
        (gp::math::abs(clip1[3]) > 1e-7f) ? (1.0f / clip1[3]) : 0.0f,
        (gp::math::abs(clip2[3]) > 1e-7f) ? (1.0f / clip2[3]) : 0.0f,
    };

    const Float32 ndc0[2] = { clip0[0] * invW[0], clip0[1] * invW[0] };
    const Float32 ndc1[2] = { clip1[0] * invW[1], clip1[1] * invW[1] };
    const Float32 ndc2[2] = { clip2[0] * invW[2], clip2[1] * invW[2] };

    const Float32 e10[2] = { ndc1[0] - ndc0[0], ndc1[1] - ndc0[1] };
    const Float32 e20[2] = { ndc2[0] - ndc0[0], ndc2[1] - ndc0[1] };
    const Float32 det = e10[0] * e20[1] - e10[1] * e20[0];

    VisBufferBarycentrics result{};
    if (gp::math::abs(det) < 1e-12f)
    {
        result.lambda[0] = 1.0f / 3.0f;
        result.lambda[1] = 1.0f / 3.0f;
        result.lambda[2] = 1.0f / 3.0f;
        result.depth = (clip0[2] * invW[0] + clip1[2] * invW[1] + clip2[2] * invW[2]) / 3.0f;
        return result;
    }

    const Float32 invDet = 1.0f / det;
    const Float32 d0[2] = { pixelNdcX - ndc0[0], pixelNdcY - ndc0[1] };

    const Float32 s1 = (d0[0] * e20[1] - d0[1] * e20[0]) * invDet;
    const Float32 s2 = (e10[0] * d0[1] - e10[1] * d0[0]) * invDet;
    const Float32 s0 = 1.0f - s1 - s2;
    const Float32 s[3] = { s0, s1, s2 };

    const Float32 dsDdx[3] = {
        (ndc1[1] - ndc2[1]) * invDet * (2.0f * invViewportWidth),
        e20[1] * invDet * (2.0f * invViewportWidth),
        -e10[1] * invDet * (2.0f * invViewportWidth),
    };
    const Float32 dsDdy[3] = {
        (ndc2[0] - ndc1[0]) * invDet * (-2.0f * invViewportHeight),
        -e20[0] * invDet * (-2.0f * invViewportHeight),
        e10[0] * invDet * (-2.0f * invViewportHeight),
    };

    const Float32 denom = s[0] * invW[0] + s[1] * invW[1] + s[2] * invW[2];
    const Float32 invDenom = (gp::math::abs(denom) > 1e-12f) ? (1.0f / denom) : 0.0f;
    const Float32 dDenomDdx = dsDdx[0] * invW[0] + dsDdx[1] * invW[1] + dsDdx[2] * invW[2];
    const Float32 dDenomDdy = dsDdy[0] * invW[0] + dsDdy[1] * invW[1] + dsDdy[2] * invW[2];

    for (UInt32 i = 0u; i < 3u; ++i)
    {
        result.lambda[i] = (s[i] * invW[i]) * invDenom;
        result.ddx[i] = (dsDdx[i] * invW[i] - result.lambda[i] * dDenomDdx) * invDenom;
        result.ddy[i] = (dsDdy[i] * invW[i] - result.lambda[i] * dDenomDdy) * invDenom;
    }
    result.depth = s[0] * (clip0[2] * invW[0]) + s[1] * (clip1[2] * invW[1]) + s[2] * (clip2[2] * invW[2]);
    return result;
}

/// @brief Screen tile edge (in pixels) used by `VisBufferTileClassify.hlsl` and `VisBufferShade.hlsl`.
inline constexpr UInt32 kVisShadeTileSize = 8u;

/// @brief Material shading model bins classified per `8x8` screen tile for coherent indirect compute dispatch.
enum class VisShadingModel : UInt32
{
    Sky = 0u,           ///< Empty/sky pixels (`!isVisBufferValid(visId)`).
    StandardPbr = 1u,   ///< Standard metallic-roughness PBR (no emissive / transmission / clearcoat lobes).
    EmissivePbr = 2u,   ///< Metallic-roughness PBR with HDR emissive radiance (`HasEmissive`).
    ExtendedPbr = 3u,   ///< Multi-closure tier: transmission or any layered BSDF closure
                        ///< (`kGpuMaterialLayeredClosureFlags`: clear coat, sheen, anisotropy, thin film, ...).
    Count = 4u
};

/// @brief Total number of Visibility Buffer shading model bins.
inline constexpr UInt32 kVisShadingModelCount = static_cast<UInt32>(VisShadingModel::Count);

/// @brief Number of `UInt32` entries in `VisTileIndirectArgs` (`kVisShadingModelCount` triples of `{ groupCountX, 1, 1
/// }`).
inline constexpr UInt32 kVisTileIndirectArgsUintCount = kVisShadingModelCount * 3u;

/// @brief Packs an `8x8` screen tile coordinate `(tileX, tileY)` into a 32-bit worklist entry.
/// @param[in] tileX Tile X coordinate (`< 65536`).
/// @param[in] tileY Tile Y coordinate (`< 65536`).
/// @return Packed tile coordinate `(tileY << 16) | (tileX & 0xFFFF)`.
[[nodiscard]] constexpr UInt32 packVisTileCoord(const UInt32 tileX, const UInt32 tileY) noexcept
{
    return (tileY << 16u) | (tileX & 0xFFFFu);
}

/// @brief Unpacks tile X coordinate from a packed Visibility Buffer worklist entry.
/// @param[in] packedTile Packed tile coordinate.
/// @return Tile X coordinate.
[[nodiscard]] constexpr UInt32 unpackVisTileX(const UInt32 packedTile) noexcept
{
    return packedTile & 0xFFFFu;
}

/// @brief Unpacks tile Y coordinate from a packed Visibility Buffer worklist entry.
/// @param[in] packedTile Packed tile coordinate.
/// @return Tile Y coordinate.
[[nodiscard]] constexpr UInt32 unpackVisTileY(const UInt32 packedTile) noexcept
{
    return packedTile >> 16u;
}

/// @brief Classifies a `GpuMaterialFlags` bitmask into its `VisShadingModel` bin.
/// @param[in] materialFlags Raw `GpuMaterial::textures2AndFlags[1]` bitmask.
/// @return Assigned shading model bin (`StandardPbr`, `EmissivePbr`, or `ExtendedPbr`).
[[nodiscard]] constexpr VisShadingModel classifyVisMaterialModel(const UInt32 materialFlags) noexcept
{
    constexpr UInt32 kHasEmissive = 1u << 2u;
    constexpr UInt32 kHasTransmission = 1u << 3u;
    // Mirrors `kGpuMaterialLayeredClosureFlags` (`resources/MaterialDesc.hpp`): clear coat .. subsurface.
    constexpr UInt32 kLayeredClosures = 0x3F0u;
    if ((materialFlags & (kHasTransmission | kLayeredClosures)) != 0u)
    {
        return VisShadingModel::ExtendedPbr;
    }
    if ((materialFlags & kHasEmissive) != 0u)
    {
        return VisShadingModel::EmissivePbr;
    }
    return VisShadingModel::StandardPbr;
}

/// @brief Thread-group edge (in pixels) of `VisBufferDepthExport.hlsl:mainCS` (P3.8).
inline constexpr UInt32 kVisBufferDepthExportTileSize = 8u;

/// @brief `$Globals` uniform block for `VisBufferDepthExport.hlsl:mainCS` (16 B).
struct VisBufferDepthExportParams
{
    UInt32 params[4]{};   ///< `x`: width, `y`: height, `z`: unused, `w`: unused.
};

static_assert(sizeof(VisBufferDepthExportParams) == 16u);
static_assert(std::is_trivially_copyable_v<VisBufferDepthExportParams>);

static_assert(std::is_trivially_copyable_v<VisBufferBarycentrics>);
static_assert(unpackVisTileX(packVisTileCoord(123u, 456u)) == 123u);
static_assert(unpackVisTileY(packVisTileCoord(123u, 456u)) == 456u);
static_assert(classifyVisMaterialModel(0u) == VisShadingModel::StandardPbr);
static_assert(classifyVisMaterialModel(1u << 2u) == VisShadingModel::EmissivePbr);
static_assert(classifyVisMaterialModel(1u << 3u) == VisShadingModel::ExtendedPbr);
static_assert(classifyVisMaterialModel(1u << 4u) == VisShadingModel::ExtendedPbr);

static_assert(std::is_trivially_copyable_v<VisBufferHit>);
static_assert(!isVisBufferValid(kVisBufferEmptyId));
static_assert(packVisBufferId(0u, 0u) != kVisBufferEmptyId);
static_assert(unpackVisBufferClusterSlot(packVisBufferId(0u, 0u)) == 0u);
static_assert(unpackVisBufferTriangleId(packVisBufferId(0u, 0u)) == 0u);
static_assert(
    unpackVisBufferClusterSlot(packVisBufferId(kVisBufferMaxClusterSlot, kVisBufferMaxTriangleId)) ==
    kVisBufferMaxClusterSlot
);
static_assert(
    unpackVisBufferTriangleId(packVisBufferId(kVisBufferMaxClusterSlot, kVisBufferMaxTriangleId)) ==
    kVisBufferMaxTriangleId
);
static_assert(packVisBufferId(kVisBufferMaxClusterSlot + 1u, 0u) == kVisBufferEmptyId);
static_assert(packVisBufferId(0u, kVisBufferMaxTriangleId + 1u) == kVisBufferEmptyId);
static_assert(unpackVisBuffer64DepthBits(packVisBuffer64(0x3F800000u, packVisBufferId(42u, 17u))) == 0x3F800000u);
static_assert(
    unpackVisBuffer64Id(packVisBuffer64(0x3F800000u, packVisBufferId(42u, 17u))) == packVisBufferId(42u, 17u)
);

}   // namespace gp::renderer
