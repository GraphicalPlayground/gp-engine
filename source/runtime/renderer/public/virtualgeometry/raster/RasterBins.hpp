// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "geometry/Meshlet.hpp"
#include "resources/MaterialDesc.hpp"
#include "shaders/RDGShaderPermutation.hpp"
#include <type_traits>

namespace gp::renderer
{

/// @brief Rasterization pipeline bin separating fixed-function opaque clusters from programmable (alpha-masked) ones.
/// @details Mirrors `kRasterBin*` in `SH/virtualgeometry/raster/RasterBinCommon.hlsli`.
enum class RasterBinKind : UInt32
{
    FixedFunction = 0u,   ///< Opaque clusters: no alpha test, no UV fetch in raster, full hardware Early-Z.
    Masked = 1u,          ///< Programmable alpha-masked clusters: UV interpolation + bindless alpha discard.
    Count = 2u
};

/// @brief Total number of raster bins (`FixedFunction` and `Masked`).
inline constexpr UInt32 kRasterBinCount = static_cast<UInt32>(RasterBinKind::Count);

/// @brief Compute workgroup size (threads along X) used by `RasterBinBuild.hlsl`.
inline constexpr UInt32 kRasterBinBuildGroupSize = 64u;

/// @brief Stride in `UInt32` words of each HW raster-bin indirect count record (`{ count, 1, 1, 0 }` for both
///        `vkCmdDrawIndirectCount` and `vkCmdDrawMeshTasksIndirectEXT`).
inline constexpr UInt32 kHwRasterBinCountStride = 4u;

/// @brief Total `UInt32` words in `HwRasterBinCounts` (`kRasterBinCount * kHwRasterBinCountStride`).
inline constexpr UInt32 kHwRasterBinCountUintCount = kRasterBinCount * kHwRasterBinCountStride;

/// @brief Number of `UInt32` words in `SwRasterBinArgs` (`kRasterBinCount` 4-uint records: `{groupsX, groupsY, 1,
/// count}`).
inline constexpr UInt32 kSwRasterBinArgsUintCount = kRasterBinCount * 4u;

/// @brief Specialization constant ID 0 of `MicropolyRaster.hlsl`: enables UV load + bindless alpha discard (`0` =
/// opaque).
GP_SHADER_SPECIALIZATION_BOOL(SwRasterSpecAlphaMasked);

/// @brief Bounded specialization domain of `MicropolyRaster.hlsl` (1 compile permutation, 2 specialized pipelines).
using SwRasterPermutationDomain = gp::rdg::ShaderPermutationDomain<SwRasterSpecAlphaMasked>;

static_assert(SwRasterPermutationDomain::kCompilePermutationCount == 1u);
static_assert(SwRasterPermutationDomain::kSpecializationCount == 1u);
static_assert(SwRasterPermutationDomain::kSpecializationVariantCount == 2u);

/// @brief `$Globals` uniform block for `RasterBinBuild.hlsl` (16 bytes).
struct RasterBinBuildParams
{
public:
    UInt32 params[4]{};   ///< `x`: maxClustersPerBin, `y`: hwCountSlot, `z`: swArgsRecordOffset, `w`: unused.
};

static_assert(sizeof(RasterBinBuildParams) == 16u, "RasterBinBuildParams must match RasterBinBuild.hlsl (16 bytes).");
static_assert(std::is_trivially_copyable_v<RasterBinBuildParams>);

/// @brief Classifies a cluster into its `RasterBinKind` from its meshlet flags and material flags.
/// @param[in] visibleClusterFlags `VisibleCluster::flags` (carries `MeshletFlags` in low bits).
/// @param[in] materialFlags Raw `GpuMaterial::textures2AndFlags[1]` bitmask.
/// @return `RasterBinKind::Masked` if either flag marks alpha-masked; `RasterBinKind::FixedFunction` otherwise.
[[nodiscard]] constexpr RasterBinKind
    classifyClusterRasterBin(const UInt32 visibleClusterFlags, const UInt32 materialFlags) noexcept
{
    constexpr UInt32 kMeshletMasked = static_cast<UInt32>(rendercore::MeshletFlags::AlphaMasked);
    constexpr UInt32 kMaterialMasked = static_cast<UInt32>(GpuMaterialFlags::AlphaMasked);
    const bool isMasked = ((visibleClusterFlags & kMeshletMasked) != 0u) || ((materialFlags & kMaterialMasked) != 0u);
    return isMasked ? RasterBinKind::Masked : RasterBinKind::FixedFunction;
}

/// @brief Builds the `SwRasterPermutationDomain` for `bin`.
/// @param[in] bin Target raster bin (`FixedFunction` or `Masked`).
/// @return Specialized SW raster domain.
[[nodiscard]] constexpr SwRasterPermutationDomain makeSwRasterDomain(const RasterBinKind bin) noexcept
{
    SwRasterPermutationDomain domain{};
    domain.set<SwRasterSpecAlphaMasked>(bin == RasterBinKind::Masked);
    return domain;
}

static_assert(classifyClusterRasterBin(0u, 0u) == RasterBinKind::FixedFunction);
static_assert(
    classifyClusterRasterBin(static_cast<UInt32>(rendercore::MeshletFlags::AlphaMasked), 0u) == RasterBinKind::Masked
);
static_assert(
    classifyClusterRasterBin(0u, static_cast<UInt32>(GpuMaterialFlags::AlphaMasked)) == RasterBinKind::Masked
);

}   // namespace gp::renderer
