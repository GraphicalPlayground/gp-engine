// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "component/ComponentMacros.hpp"
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"                   // IWYU pragma: keep
#include "EcsTypes.hpp"
#include "EngineForward.hpp"
#include "maths/matrix/Matrix3x4.hpp"
#include "resources/RenderResourceHandles.hpp"
#include "scene/RenderSceneTypes.hpp"

namespace gp::engine
{

/// @brief A mesh drawn at the entity's `WorldTransform`.
/// @details Single-material meshes populate `material` directly (`materialRunCount == 0`). Multi-section meshes
///          (e.g. Sponza with 103 sections, Buggy with 34 multi-section parts) store their full material slot list
///          in the engine's material-run table referenced by `(materialRunOffset, materialRunCount)`.
struct StaticMeshComponent
{
    renderer::MeshHandle mesh{};           //<! Mesh drawn.
    renderer::MaterialHandle material{};   //<! Material of section 0.
    UInt32 materialRunOffset{ 0u };        //<! Offset in material-run pool.
    UInt32 materialRunCount{ 0u };         //<! Count in material-run pool (0 = use `material`).
    renderer::RenderInstanceFlags flags{ renderer::RenderInstanceFlags::CastShadows };   //<! Instance flags.
};

/// @brief Appends a multi-section material slice to the engine's material-run pool and returns its starting offset.
/// @param[in] materials Per-section material handles in section order.
/// @return Starting offset in the material-run pool.
[[nodiscard]] GP_ENGINE_API UInt32
    appendStaticMeshMaterials(gp::ConstVectorView<renderer::MaterialHandle> materials) noexcept;

/// @brief Returns the per-section material slice stored at `(offset, count)` in the engine's material-run pool.
/// @param[in] offset Starting offset returned by `appendStaticMeshMaterials`.
/// @param[in] count Number of material handles in the run.
/// @return View over the stored material handles (empty if out of bounds).
[[nodiscard]] GP_ENGINE_API gp::ConstVectorView<renderer::MaterialHandle>
    getStaticMeshMaterials(UInt32 offset, UInt32 count) noexcept;

GP_ECS_COMPONENT(StaticMeshComponent);

/// @brief One joint of a skin: the entity whose `WorldTransform` animates it and its bind pose.
struct SkinJoint
{
    ecs::Entity entity{};                                                 //<! Joint entity.
    math::Matrix3x4F inverseBindMatrix{ math::Matrix3x4F::identity() };   //<! Mesh bind space to joint space.
};

/// @brief Deforms the entity's `StaticMeshComponent` with a skeleton of ordinary joint entities.
/// @details The joints live in the engine's joint-run pool at `(jointRunOffset, jointCount)`; the `Skin` stream's
///          joint indices are positions in that run. Every frame `RenderSyncSystem` turns the joints' world transforms
///          into the instance's bone palette. Animating a joint is moving its entity.
struct SkinnedMeshComponent
{
    UInt32 jointRunOffset{ 0u };   //<! Offset in the joint-run pool.
    UInt32 jointCount{ 0u };       //<! Joint count.
};

/// @brief Appends a skin's joints to the engine's joint-run pool and returns its starting offset.
/// @param[in] joints Joints in skin order.
/// @return Starting offset in the joint-run pool.
[[nodiscard]] GP_ENGINE_API UInt32 appendSkinJoints(gp::ConstVectorView<SkinJoint> joints) noexcept;

/// @brief Returns the joints stored at `(offset, count)` in the engine's joint-run pool.
/// @param[in] offset Starting offset returned by `appendSkinJoints`.
/// @param[in] count Number of joints in the run.
/// @return View over the stored joints (empty if out of bounds).
[[nodiscard]] GP_ENGINE_API gp::ConstVectorView<SkinJoint> getSkinJoints(UInt32 offset, UInt32 count) noexcept;

GP_ECS_COMPONENT(SkinnedMeshComponent);

/// @brief The `RenderScene` instance created for an entity; added by `RenderSyncSystem`, never by gameplay code.
struct RenderInstanceLink
{
    renderer::RenderInstanceHandle handle{};   //<! Instance in the render scene.
};

GP_ECS_COMPONENT(RenderInstanceLink);

}   // namespace gp::engine
