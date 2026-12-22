// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "builder/RDGBlackboard.hpp"
#include "core/RDGHandle.hpp"
#include "CoreMinimal.hpp"
#include "gi/radiancecache/RadianceCacheTypes.hpp"
#include <type_traits>

namespace gp::renderer
{

/// @brief Default froxel grid dimensions for the P6.4 translucency GI SH2 volume (`32 x 16 x 32`).
inline constexpr UInt32 kTranslucencyVolumeDefaultX = 32u;
inline constexpr UInt32 kTranslucencyVolumeDefaultY = 16u;
inline constexpr UInt32 kTranslucencyVolumeDefaultZ = 32u;

/// @brief GPU-visible constant buffer for `TranslucencyVolumeInject.hlsl` (400 bytes).
struct alignas(16) TranslucencyVolumeParamsGpu
{
    RadianceCacheParamsGpu radianceCache{};              ///< 304 B: camera-centered world radiance cache clipmaps.
    Float32 invViewProj[16]{};                           ///< 64 B: column-major inverse view-projection matrix.
    UInt32 volumeDimsAndFrame[4]{};                      ///< 16 B: `xyz` = froxel dims, `w` = frameIndex.
    Float32 depthParams[4]{ 0.1f, 64.0f, 0.0f, 0.0f };   ///< 16 B: `x`=nearZ, `y`=farZ, `zw`=reserved.
};

static_assert(sizeof(TranslucencyVolumeParamsGpu) == 400u, "TranslucencyVolumeParamsGpu must be 400 bytes.");
static_assert(
    std::is_trivially_copyable_v<TranslucencyVolumeParamsGpu>, "TranslucencyVolumeParamsGpu is uploaded raw."
);

/// @brief Per-frame blackboard contract published by the P6.4 translucency SH2 GI volume.
/// @details Three 3D `R16G16B16A16_Float` froxel volumes store full 4-coefficient `SH2` (L0 + L1) per RGB channel,
///          enabling translucent surfaces (glass) and GPU particles to sample directional multi-bounce GI.
struct TranslucencyVolumeFrameData
{
    GP_RDG_BLACKBOARD_STRUCT(TranslucencyVolumeFrameData);

    rdg::RDGTextureHandle shVolumeR{};   ///< 3D froxel `SH2` for Red channel (`R16G16B16A16_Float`).
    rdg::RDGTextureHandle shVolumeG{};   ///< 3D froxel `SH2` for Green channel (`R16G16B16A16_Float`).
    rdg::RDGTextureHandle shVolumeB{};   ///< 3D froxel `SH2` for Blue channel (`R16G16B16A16_Float`).
    UInt32 dimX{ 0u };
    UInt32 dimY{ 0u };
    UInt32 dimZ{ 0u };
    Float32 nearPlane{ 0.1f };
    Float32 farPlane{ 64.0f };

    /// @brief Returns true when all three RGB SH2 3D volumes were built for this frame.
    [[nodiscard]] bool isValid() const noexcept
    {
        return shVolumeR.isValid() && shVolumeG.isValid() && shVolumeB.isValid() && dimX > 0u && dimY > 0u && dimZ > 0u;
    }
};

}   // namespace gp::renderer
