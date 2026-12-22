// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "dispatch/RDGGroupCount.hpp"
#include "resources/MaterialDesc.hpp"
#include "shaders/RDGShaderPermutation.hpp"
#include <type_traits>

namespace gp::renderer
{

/// @brief Maximum per-material shading bins supported in a single prefix-sum workgroup (bin 0 = sky, 1..1023 =
/// materials).
/// @details Sized to match the 1024-thread single-workgroup exclusive prefix sum in `ShadingBinBuild.hlsl:reserveCS`.
inline constexpr UInt32 kMaxShadingBins = 1024u;

/// @brief Compute workgroup size (threads along X) used by `VisBufferShadeBin.hlsl:mainCS` (64 pixels per group).
inline constexpr UInt32 kShadingBinShadeGroupSize = 64u;

/// @brief Compute workgroup edge (8x8 pixels) used by `ShadingBinBuild.hlsl:{countCS,scatterCS}`.
inline constexpr UInt32 kShadingBinBuildTileSize = 8u;

/// @brief Bin index reserved for empty / sky Visibility Buffer pixels (`!isVisBufferValid(visId)`).
inline constexpr UInt32 kShadingBinSky = 0u;

/// @brief Per-bin pixel range emitted by `ShadingBinBuild.hlsl:reserveCS` (8 bytes, mirrors `ShadingBinMeta` in HLSL).
struct ShadingBinMeta
{
public:
    UInt32 pixelOffset{ 0u };   ///< Start index in `gShadingBinPixels` (exclusive prefix sum of prior bins).
    UInt32 pixelCount{ 0u };    ///< Number of screen pixels assigned to this bin.
};

static_assert(sizeof(ShadingBinMeta) == 8u, "ShadingBinMeta must match ShadingBinCommon.hlsli (8 bytes).");
static_assert(std::is_trivially_copyable_v<ShadingBinMeta>);

/// @brief `$Globals` uniform block for `ShadingBinBuild.hlsl` (`countCS`, `reserveCS`, `scatterCS`; 16 bytes).
struct ShadingBinBuildParams
{
public:
    UInt32 params[4]{};   ///< `x`: target width, `y`: target height, `z`: active binCount (`<= kMaxShadingBins`), `w`:
                          ///< unused.
};

static_assert(
    sizeof(ShadingBinBuildParams) == 16u, "ShadingBinBuildParams must match ShadingBinBuild.hlsl (16 bytes)."
);
static_assert(std::is_trivially_copyable_v<ShadingBinBuildParams>);

/// @brief Specialization constant ID 0: shades empty/sky pixels (`bin == 0`) instead of geometry.
GP_SHADER_SPECIALIZATION_BOOL(ShadingBinSpecIsSky);

/// @brief Specialization constant ID 1: evaluates material emissive texture and factor.
GP_SHADER_SPECIALIZATION_BOOL(ShadingBinSpecHasEmissive);

/// @brief Specialization constant ID 2: evaluates extended PBR lobes (transmission / clearcoat).
GP_SHADER_SPECIALIZATION_BOOL(ShadingBinSpecHasExtendedPbr);

/// @brief Specialization constant ID 3: supports paged cluster vertex/triangle fetch from `GeometryPagePool`.
GP_SHADER_SPECIALIZATION_BOOL(ShadingBinSpecHasPagedGeometry);

/// @brief Specialization constant ID 4: marks the pre-warmed fallback material pipeline used while a specialized PSO
///        compiles on a background thread.
GP_SHADER_SPECIALIZATION_BOOL(ShadingBinSpecFallbackMaterial);

/// @brief Specialization constant ID 5: closure tier. Set for a material with any layered BSDF closure beyond the
///        plain metallic-roughness slab (`kGpuMaterialLayeredClosureFlags`): the bin reads the closure cache line and
///        evaluates the full stack; unset, the 1-slab fast path never touches it.
GP_SHADER_SPECIALIZATION_BOOL(ShadingBinSpecClosureTier);

/// @brief Bounded feature specialization domain of `VisBufferShadeBin.hlsl`.
/// @details Compiles to a single SPIR-V shader (`kCompilePermutationCount == 1`) with 6 ordered Vulkan specialization
///          constants (`[[vk::constant_id(0)]] .. [[vk::constant_id(5)]]`), yielding at most `2^6 = 64` specialized
///          pipelines.
using ShadingBinFeatureDomain = gp::rdg::ShaderPermutationDomain<
    ShadingBinSpecIsSky,
    ShadingBinSpecHasEmissive,
    ShadingBinSpecHasExtendedPbr,
    ShadingBinSpecHasPagedGeometry,
    ShadingBinSpecFallbackMaterial,
    ShadingBinSpecClosureTier>;

static_assert(ShadingBinFeatureDomain::kCompilePermutationCount == 1u);
static_assert(ShadingBinFeatureDomain::kSpecializationCount == 6u);
static_assert(ShadingBinFeatureDomain::kSpecializationVariantCount == 64u);

/// @brief Packs a pixel coordinate `(x, y)` into a 32-bit shading-bin worklist element.
/// @param[in] pixelX Pixel X coordinate (`< 65536`).
/// @param[in] pixelY Pixel Y coordinate (`< 65536`).
/// @return Packed pixel coordinate `(pixelY << 16) | (pixelX & 0xFFFF)`.
[[nodiscard]] constexpr UInt32 packShadingBinPixel(const UInt32 pixelX, const UInt32 pixelY) noexcept
{
    return (pixelY << 16u) | (pixelX & 0xFFFFu);
}

/// @brief Unpacks pixel X coordinate from a packed shading-bin element.
/// @param[in] packedPixel Packed 32-bit pixel coordinate.
/// @return Pixel X coordinate.
[[nodiscard]] constexpr UInt32 unpackShadingBinPixelX(const UInt32 packedPixel) noexcept
{
    return packedPixel & 0xFFFFu;
}

/// @brief Unpacks pixel Y coordinate from a packed shading-bin element.
/// @param[in] packedPixel Packed 32-bit pixel coordinate.
/// @return Pixel Y coordinate.
[[nodiscard]] constexpr UInt32 unpackShadingBinPixelY(const UInt32 packedPixel) noexcept
{
    return packedPixel >> 16u;
}

/// @brief Computes the active shading-bin count for a scene with `materialCount` materials.
/// @details Bin 0 is always reserved for sky; bins `1 .. materialCount` map 1:1 to `GpuMaterial` indices, clamped to
///          `kMaxShadingBins`.
/// @param[in] materialCount Number of materials in `GpuScene`.
/// @return Active bin count in `[1, kMaxShadingBins]`.
[[nodiscard]] constexpr UInt32 getShadingBinCount(const UInt32 materialCount) noexcept
{
    const UInt32 total = 1u + materialCount;
    return (total > kMaxShadingBins) ? kMaxShadingBins : total;
}

/// @brief Maps a `GpuMaterial` index to its shading bin index in `[1, binCount)`.
/// @param[in] materialIndex Zero-based index into `gMaterialTable`.
/// @param[in] binCount Active bin count (`>= 2` when materials exist).
/// @return Clamped bin index.
[[nodiscard]] constexpr UInt32 getMaterialShadingBin(const UInt32 materialIndex, const UInt32 binCount) noexcept
{
    if (binCount <= 1u)
    {
        return kShadingBinSky;
    }
    const UInt32 bin = 1u + materialIndex;
    return (bin < binCount) ? bin : (binCount - 1u);
}

/// @brief Builds the sky shading-bin specialization domain (`bin == kShadingBinSky`).
/// @return Sky specialization domain.
[[nodiscard]] constexpr ShadingBinFeatureDomain makeSkyShadingBinDomain() noexcept
{
    ShadingBinFeatureDomain domain{};
    domain.set<ShadingBinSpecIsSky>(true);
    return domain;
}

/// @brief Builds the pre-warmed fallback material specialization domain used while a specialized PSO compiles offline.
/// @details Enables emissive, extended PBR, and paged geometry paths so materials render accurately with zero visual
///          pop during background pipeline compilation.
/// @return Fallback material specialization domain.
[[nodiscard]] constexpr ShadingBinFeatureDomain makeFallbackShadingBinDomain() noexcept
{
    ShadingBinFeatureDomain domain{};
    domain.set<ShadingBinSpecIsSky>(false);
    domain.set<ShadingBinSpecHasEmissive>(true);
    domain.set<ShadingBinSpecHasExtendedPbr>(true);
    domain.set<ShadingBinSpecHasPagedGeometry>(true);
    domain.set<ShadingBinSpecFallbackMaterial>(true);
    domain.set<ShadingBinSpecClosureTier>(true);
    return domain;
}

/// @brief Builds the specialized shading-bin feature domain for a `GpuMaterial` entry.
/// @param[in] materialFlags Raw `GpuMaterial::textures2AndFlags[1]` bitmask.
/// @param[in] hasPagedGeometry True when the scene has paged virtual-geometry clusters.
/// @return Material feature specialization domain.
[[nodiscard]] constexpr ShadingBinFeatureDomain
    makeMaterialShadingBinDomain(const UInt32 materialFlags, const bool hasPagedGeometry) noexcept
{
    constexpr UInt32 kHasEmissive = static_cast<UInt32>(GpuMaterialFlags::HasEmissive);
    constexpr UInt32 kHasExtended =
        static_cast<UInt32>(GpuMaterialFlags::HasTransmission) | static_cast<UInt32>(GpuMaterialFlags::HasClearcoat);
    ShadingBinFeatureDomain domain{};
    domain.set<ShadingBinSpecIsSky>(false);
    domain.set<ShadingBinSpecHasEmissive>((materialFlags & kHasEmissive) != 0u);
    domain.set<ShadingBinSpecHasExtendedPbr>((materialFlags & kHasExtended) != 0u);
    domain.set<ShadingBinSpecHasPagedGeometry>(hasPagedGeometry);
    domain.set<ShadingBinSpecFallbackMaterial>(false);
    domain.set<ShadingBinSpecClosureTier>((materialFlags & kGpuMaterialLayeredClosureFlags) != 0u);
    return domain;
}

/// @brief Computes wrapped indirect dispatch dimensions for `pixelCount` pixels at `kShadingBinShadeGroupSize` threads.
/// @details Returns `{ 0, 1, 1 }` when `pixelCount == 0` so empty bins execute zero workgroups on the GPU.
/// @param[in] pixelCount Number of pixels in the bin.
/// @return Wrapped 3D group count (`groupCountX <= 65535`).
[[nodiscard]] constexpr gp::rdg::RDGGroupCount computeShadingBinDispatchGroups(const UInt32 pixelCount) noexcept
{
    if (pixelCount == 0u)
    {
        return gp::rdg::RDGGroupCount{ 0u, 1u, 1u };
    }
    return gp::rdg::computeGroupCountWrapped(pixelCount, kShadingBinShadeGroupSize);
}

static_assert(unpackShadingBinPixelX(packShadingBinPixel(1919u, 1079u)) == 1919u);
static_assert(unpackShadingBinPixelY(packShadingBinPixel(1919u, 1079u)) == 1079u);
static_assert(getShadingBinCount(0u) == 1u);
static_assert(getShadingBinCount(132u) == 133u);
static_assert(getShadingBinCount(2000u) == kMaxShadingBins);
static_assert(getMaterialShadingBin(0u, 133u) == 1u);
static_assert(getMaterialShadingBin(131u, 133u) == 132u);
static_assert(computeShadingBinDispatchGroups(0u).x == 0u);
static_assert(computeShadingBinDispatchGroups(64u).x == 1u);
static_assert(computeShadingBinDispatchGroups(65u).x == 2u);

}   // namespace gp::renderer
