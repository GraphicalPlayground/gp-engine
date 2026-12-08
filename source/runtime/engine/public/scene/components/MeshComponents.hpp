// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "component/ComponentMacros.hpp"
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"                   // IWYU pragma: keep
#include "EngineForward.hpp"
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

/// @brief The `RenderScene` instance created for an entity; added by `RenderSyncSystem`, never by gameplay code.
struct RenderInstanceLink
{
    renderer::RenderInstanceHandle handle{};   //<! Instance in the render scene.
};

GP_ECS_COMPONENT(RenderInstanceLink);

}   // namespace gp::engine
