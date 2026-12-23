// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "algorithms/Find.hpp"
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
    Compiled = 2u,        ///< Compiled masked / WPO material (P8.1): HW only, drawn once per compiled shader.
    Count = 3u
};

/// @brief Compiled material shaders the `Compiled` bin can draw in one frame (`RasterBinBuildParams::compiledShaders`).
/// @note shortcut: shaders past the eighth keep the masked uber bin (no WPO); raise the cap or bin per shader on the
///       GPU once a scene carries more masked / WPO shapes.
inline constexpr UInt32 kMaxCompiledRasterShaders = 8u;

/// @brief Total number of raster bins (`FixedFunction`, `Masked` and `Compiled`).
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

/// @brief `$Globals` uniform block for `RasterBinBuild.hlsl` (48 bytes).
struct RasterBinBuildParams
{
public:
    UInt32 params[4]{};   ///< `x`: maxClustersPerBin, `y`: hwCountSlot, `z`: swArgsRecordOffset, `w`: unused.
    /// @brief `MaterialShaderId`s routed to the `Compiled` bin (ready masked / WPO shaders); `0` ends the list.
    UInt32 compiledShaders[kMaxCompiledRasterShaders]{};
};

static_assert(sizeof(RasterBinBuildParams) == 48u, "RasterBinBuildParams must match RasterBinBuild.hlsl (48 bytes).");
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

/// @brief Classifies a cluster, first routing a material whose compiled shader is in `compiledShaders` to `Compiled`.
/// @param[in] visibleClusterFlags `VisibleCluster::flags`.
/// @param[in] materialFlags Raw `GpuMaterial::textures2AndFlags[1]` bitmask.
/// @param[in] materialShaderId `GpuMaterial::reserved[1]` (`0` = no compiled shader).
/// @param[in] compiledShaders `RasterBinBuildParams::compiledShaders`.
/// @return `Compiled` when the shader is listed, otherwise the fixed-function / masked classification.
[[nodiscard]] constexpr RasterBinKind classifyClusterRasterBin(
    const UInt32 visibleClusterFlags,
    const UInt32 materialFlags,
    const UInt32 materialShaderId,
    const UInt32 (&compiledShaders)[kMaxCompiledRasterShaders]
) noexcept
{
    if (materialShaderId != 0u &&
        gp::algorithm::find(compiledShaders, kMaxCompiledRasterShaders, materialShaderId) != kMaxCompiledRasterShaders)
    {
        return RasterBinKind::Compiled;
    }
    return classifyClusterRasterBin(visibleClusterFlags, materialFlags);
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
