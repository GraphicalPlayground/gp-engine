// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "builder/RDGBlackboard.hpp"
#include "core/RDGHandle.hpp"
#include "CoreMinimal.hpp"
#include "gi/clipmaps/Clipmap3DTypes.hpp"
#include <type_traits>

namespace gp::renderer
{

/// @brief Octahedral directional resolution per world radiance-cache probe (`8x8`).
inline constexpr UInt32 kRadianceCacheProbeOctRes = 8u;

/// @brief Default cubic grid resolution per radiance-cache clipmap level (`16^3 = 4096` probes/level).
inline constexpr UInt32 kRadianceCacheDefaultGridRes = 16u;

/// @brief Default number of camera-centered world radiance-cache clipmap levels.
inline constexpr UInt32 kRadianceCacheDefaultLevels = 4u;

/// @brief Maximum clipmap levels embedded in `RadianceCacheParamsGpu`.
inline constexpr UInt32 kRadianceCacheMaxLevels = 4u;

/// @brief Configuration descriptor for `RadianceCache`.
struct RadianceCacheDesc
{
    UInt32 gridResolution{ kRadianceCacheDefaultGridRes };   ///< Probes per axis per clipmap level (power of two).
    UInt32 levelCount{ kRadianceCacheDefaultLevels };        ///< Number of nested clipmap levels (`[1, 4]`).
    Float32 baseHalfExtent{ 16.0f };                         ///< World half-extent of clipmap level 0 in meters.
    Float32 extentScale{ 2.0f };                             ///< Extent multiplier between consecutive levels.
};

/// @brief GPU-visible clipmap and trace constants for `RadianceCacheTrace.hlsl` and `RadianceCacheQuery.hlsl` (288 B).
struct alignas(16) RadianceCacheParamsGpu
{
    Clipmap3DLevelGpuData levels[kRadianceCacheMaxLevels]{};   ///< Toroidal clipmap levels (256 bytes).
    UInt32 gridAndFrame[4]{};   ///< `x`=gridRes, `y`=levelCount, `z`=atlasProbesX, `w`=frameIndex.
    Float32 skyAndBlend[4]{ 0.25f, 0.40f, 0.65f, 0.25f };     ///< `xyz`=sky radiance, `w`=temporal hysteresis alpha.
    Float32 groundRadiance[4]{ 0.28f, 0.22f, 0.18f, 0.0f };   ///< `xyz`=radiance of the far ground, `w`=unused.
};

static_assert(sizeof(RadianceCacheParamsGpu) == 304u, "RadianceCacheParamsGpu must be 304 bytes.");
static_assert(std::is_trivially_copyable_v<RadianceCacheParamsGpu>, "RadianceCacheParamsGpu is uploaded raw.");

/// @brief GPU-visible world ray query input for `RadianceCacheQuery.hlsl` (32 bytes).
struct alignas(16) RadianceCacheQueryInputGpu
{
    Float32 worldPosAndMinT[4]{};   ///< `xyz` = world position, `w` = min distance / reserved.
    Float32 directionAndPad[4]{};   ///< `xyz` = unit ray direction, `w` = reserved.
};

static_assert(sizeof(RadianceCacheQueryInputGpu) == 32u, "RadianceCacheQueryInputGpu must be 32 bytes.");

/// @brief Per-frame blackboard contract published by the P6.2 world radiance cache.
struct RadianceCacheFrameData
{
    GP_RDG_BLACKBOARD_STRUCT(RadianceCacheFrameData);

    rdg::RDGTextureHandle probeRadianceAtlas{};   ///< Persistent octahedral radiance atlas (`R16G16B16A16_Float`).
    UInt32 gridResolution{ 0u };                  ///< Probes per axis per clipmap level.
    UInt32 levelCount{ 0u };                      ///< Active clipmap levels.
    UInt32 atlasProbesX{ 0u };                    ///< Probes along atlas X axis.
    UInt32 updatedProbesThisFrame{ 0u };          ///< Total probes scheduled in partial clipmap slabs this frame.
    RadianceCacheParamsGpu gpuParams{};           ///< Ready-to-upload clipmap parameters for consumers.

    /// @brief Returns true when the radiance cache atlas is valid for downstream GI queries.
    [[nodiscard]] bool isValid() const noexcept
    {
        return probeRadianceAtlas.isValid() && gridResolution > 0u && levelCount > 0u;
    }
};

}   // namespace gp::renderer
