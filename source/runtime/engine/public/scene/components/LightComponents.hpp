// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "component/ComponentMacros.hpp"
#include "CoreMinimal.hpp"
#include "scene/GpuLight.hpp"
#include "scene/RenderSceneTypes.hpp"

namespace gp::engine
{

/// @brief A light placed by its `WorldTransform`: position from the translation, direction along local -Z.
/// @details Physical units: `intensity` is candela for point and spot lights (irradiance falls off as `1 / d^2`) and
///          lux for directional lights (irradiance arrives unchanged). Shaders use it as-is, no conversion.
struct LightComponent
{
    renderer::GpuLightType type{ renderer::GpuLightType::Point };   //<! Shape.
    Float32 color[3]{ 1.0f, 1.0f, 1.0f };                           //<! Linear RGB color.
    Float32 intensity{ 1.0f };                                      //<! Candela (point/spot) or lux (directional).
    Float32 range{ 10.0f };                                         //<! Point/spot falloff distance.
    Float32 spotCosInner{ 1.0f };                                   //<! Spot: cosine of the fully lit half-angle.
    Float32 spotCosOuter{ 0.0f };                                   //<! Spot: cosine of the unlit half-angle.
};

GP_ECS_COMPONENT(LightComponent);

/// @brief The `RenderScene` light created for an entity; added by `RenderSyncSystem`, never by gameplay code.
struct RenderLightLink
{
    renderer::LightHandle handle{};   //<! Light in the render scene.
};

GP_ECS_COMPONENT(RenderLightLink);

}   // namespace gp::engine
