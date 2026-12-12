// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "culling/CullingViewParams.hpp"
#include "Renderer.hpp"
#include "shadows/ShadowCascades.hpp"
#include <type_traits>

namespace gp::renderer
{

/// @brief Threads per `InstanceCull.hlsl` workgroup (`[numthreads(64, 1, 1)]`): one instance each.
inline constexpr UInt32 kInstanceCullGroupSize = 64u;

/// @brief Uniform buffer payload matching `$Globals` of `InstanceCull.hlsl` (448 bytes).
struct InstanceCullGlobals
{
public:
    Float32 hzbViewProj[16]{};                                       ///< VP the bound Hi-Z was built with.
    Float32 cascadeViewProj[kDirectionalShadowCascadeCount][16]{};   ///< Pass 1 only: cascades culled alongside.
    Float32 frustumPlanes[6][4]{};   ///< Pass 1 only: inward Reverse-Z planes of the main view.
    Float32 cullParams[4]{};         ///< `x`: drawCount, `y`: enableFrustum, `z`: enableHZB, `w`: hzbMaxMip.
    Float32 hzbSize[4]{};            ///< `xy`: Hi-Z mip-0 size, `z`: indirectViewStride, `w`: cullPass (0/1).
};

static_assert(sizeof(InstanceCullGlobals) == 448u, "InstanceCullGlobals must match InstanceCull.hlsl $Globals.");
static_assert(std::is_trivially_copyable_v<InstanceCullGlobals>);

/// @brief Packs the `InstanceCull.hlsl` constants of one pass.
/// @details Pass 1 also writes the main-view frustum planes from `view.viewProj`; Pass 2 tests only Hi-Z occlusion and
///          leaves them zero. The shadow cascade matrices are the caller's: only Pass 1 culls cascades.
/// @note Pure CPU math: no allocation, no GPU state.
/// @param[in] view Camera and Hi-Z of the pass.
/// @param[in] drawCount Instances to cull.
/// @param[in] enableFrustum Frustum test switch.
/// @param[in] enableHzb Hi-Z occlusion test switch.
/// @param[in] indirectViewStride Draw slots per culled view.
/// @param[in] pass Pass 1 or Pass 2.
/// @return The constants block.
[[nodiscard]] GP_RENDERER_API InstanceCullGlobals makeInstanceCullGlobals(
    const CullingViewParams& view,
    UInt32 drawCount,
    bool enableFrustum,
    bool enableHzb,
    UInt32 indirectViewStride,
    CullPass pass
) noexcept;

}   // namespace gp::renderer
