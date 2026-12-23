// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "component/ComponentMacros.hpp"
#include "CoreMinimal.hpp"

namespace gp::engine
{

/// @brief Perspective camera looking down its local -Z axis with +Y up; placed by its `WorldTransform`.
struct CameraComponent
{
    Float32 verticalFovRadians{ 1.04719755f };   //<! Vertical field of view (60 degrees: 91 across on a 16:9 screen).
    Float32 nearPlane{ 0.1f };                   //<! Near clip distance.
    Float32 farPlane{ 100.0f };                  //<! Far clip distance.
};

GP_ECS_COMPONENT(CameraComponent);

}   // namespace gp::engine
