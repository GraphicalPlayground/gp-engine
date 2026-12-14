// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/views/StringView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"                   // IWYU pragma: keep
#include "EcsTypes.hpp"

namespace gp::engine
{
class Engine;
}   // namespace gp::engine

namespace gp::thread
{
class JobSystem;
}   // namespace gp::thread

namespace gp::editor
{

/// @brief Cooks a glTF scene into the derived-data cache when it changed, then loads the cooked scene.
/// @details Textures and meshes already in the cache are not cooked again. The manifest of everything cooked is
///          written to `engine::kCookedManifestUri`, which the standalone player reads. When the glTF file cannot be
///          cooked, a cube demo (a cooked cube mesh drawn twice: a spinning cube and a floor slab) is loaded instead.
/// @param[in] sceneUri VFS URI of the `.gltf` file.
/// @param[in,out] engine Engine whose world and asset bridge receive the scene.
/// @param[out] outAnimatedEntity Receives the demo's spinning cube; invalid for a glTF scene.
/// @param[in,out] jobSystem Optional job system used to parallelize offline asset cooking.
/// @return False if neither the scene nor the demo could be loaded.
[[nodiscard]] bool loadCookedScene(
    const gp::StringView sceneUri,
    engine::Engine& engine,
    ecs::Entity& outAnimatedEntity,
    gp::thread::JobSystem* const jobSystem = nullptr
) noexcept;

}   // namespace gp::editor
