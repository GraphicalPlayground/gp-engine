// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "component/ComponentMacros.hpp"
#include "CoreMinimal.hpp"
#include "EcsTypes.hpp"
#include "EngineForward.hpp"
#include "maths/matrix/Matrix3x4.hpp"
#include "maths/simd/transform/VQVF.hpp"   // IWYU pragma: keep
#include "maths/vector/Vector3.hpp"

namespace gp::engine
{

/// @brief Transform relative to the `Parent` (or to the world for a root): what gameplay code writes.
/// @details SIMD rotation/translation/scale; `TransformSystem` turns it into a `WorldTransform` matrix. Non-uniform
///          scale under a rotated parent would need shear, which a VQV cannot hold: the matrix product keeps it.
struct LocalTransform
{
    simd::VQVF transform = simd::vqvIdentity();   //<! Parent-from-local rotation, translation and scale.
};

GP_ECS_COMPONENT(LocalTransform);

/// @brief World-from-local matrix written only by `TransformSystem`; what the renderer and cameras read.
struct WorldTransform
{
    math::Matrix3x4F worldFromLocal{ math::Matrix3x4F::identity() };   //<! Row-major, translation in column 3.
};

GP_ECS_COMPONENT(WorldTransform);

/// @brief Makes `LocalTransform` relative to another entity's `WorldTransform`.
struct Parent
{
    ecs::Entity entity{};   //<! Parent entity; a dead or invalid parent acts as the world origin.
};

GP_ECS_COMPONENT(Parent);

/// @brief Decomposes an affine matrix into a local transform (shear, if any, is dropped).
/// @param[in] parentFromLocal Row-major matrix, translation in column 3.
/// @return The rotation/translation/scale it holds.
[[nodiscard]] GP_ENGINE_API LocalTransform makeLocalTransform(const math::Matrix3x4F& parentFromLocal) noexcept;

/// @brief Builds an unscaled transform placed at `eye` whose -Z axis points at `target` (camera and light convention).
/// @param[in] eye Position.
/// @param[in] target Point looked at; must differ from `eye`.
/// @param[in] up Approximate up direction; must not be parallel to `target - eye`.
/// @return The transform.
[[nodiscard]] GP_ENGINE_API LocalTransform makeLookAtTransform(
    const math::Vector3<Float32>& eye, const math::Vector3<Float32>& target, const math::Vector3<Float32>& up
) noexcept;

}   // namespace gp::engine
