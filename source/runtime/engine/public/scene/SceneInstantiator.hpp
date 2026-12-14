// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "AssetTypes.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "EcsTypes.hpp"
#include "EngineForward.hpp"
#include "format/SceneBlob.hpp"

namespace gp::ecs
{
class World;
}   // namespace gp::ecs

namespace gp::engine
{

class RenderAssetBridge;

/// @brief Spawns one entity per row of a cooked scene table, in table order.
/// @details Every entity gets a `LocalTransform` and a `WorldTransform`; a child also gets a `Parent` (the table
///          lists parents first, so the parent entity always exists). A mesh row adds a `StaticMeshComponent`, a
///          light row a `LightComponent`, a camera row a `CameraComponent`; meshes and materials come from `bridge`.
/// @param[in] scene Scene tables.
/// @param[in,out] bridge Resolves mesh and material ids to renderer handles.
/// @param[in,out] world World receiving the entities.
/// @param[out] outEntities Receives the entity of each row.
GP_ENGINE_API void spawnSceneEntities(
    const asset::SceneBlobView& scene,
    RenderAssetBridge& bridge,
    ecs::World& world,
    gp::Vector<ecs::Entity>& outEntities
) noexcept;

/// @brief Loads a cooked scene through `bridge` and spawns its entities.
/// @param[in] sceneId Scene asset id.
/// @param[in,out] bridge Loads the scene blob and its meshes and materials.
/// @param[in,out] world World receiving the entities.
/// @return False if the scene blob is missing or invalid (nothing is spawned).
[[nodiscard]] GP_ENGINE_API bool
    instantiateScene(const asset::AssetId sceneId, RenderAssetBridge& bridge, ecs::World& world) noexcept;

}   // namespace gp::engine
