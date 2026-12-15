// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "dispatch/RDGComputePass.hpp"
#include "gi/translucency/TranslucencyVolumeTypes.hpp"
#include "maths/matrix/Matrix4x4.hpp"
#include "Renderer.hpp"

namespace gp::rdg
{
class RDGBuilder;
}   // namespace gp::rdg

namespace gp::renderer
{

/// @brief Inputs for the P6.4 froxel SH2 translucency GI volume injection pass.
struct TranslucencyVolumeInputs
{
    RadianceCacheFrameData radianceCache{};   ///< World radiance cache atlas & clipmap parameters (P6.2).
    math::Matrix4x4F invViewProj{};           ///< Inverse view-projection matrix for froxel world reconstruction.
    UInt32 dimX{ kTranslucencyVolumeDefaultX };
    UInt32 dimY{ kTranslucencyVolumeDefaultY };
    UInt32 dimZ{ kTranslucencyVolumeDefaultZ };
    Float32 nearPlane{ 0.1f };              ///< Froxel grid near Z in meters.
    Float32 farPlane{ 64.0f };              ///< Froxel grid far Z in meters.
    UInt32 frameIndex{ 0u };                ///< Monotonic frame index.
    rdg::RDGComputeShader injectShader{};   ///< `TranslucencyVolumeInject.hlsl:injectSh2VolumeCS`.
};

/// @brief Adds the `TranslucencyVolumeInject` compute pass populating the 3D froxel SH2 GI volume from the
///        P6.2 world radiance cache and publishes `TranslucencyVolumeFrameData` on the RDG blackboard.
/// @param[in,out] builder Active render graph builder.
/// @param[in] inputs Radiance cache data, camera frustum, froxel dimensions, and compute shader.
/// @return Published `TranslucencyVolumeFrameData`.
[[nodiscard]] GP_RENDERER_API TranslucencyVolumeFrameData
    addTranslucencyVolumePass(rdg::RDGBuilder& builder, const TranslucencyVolumeInputs& inputs) noexcept;

}   // namespace gp::renderer
