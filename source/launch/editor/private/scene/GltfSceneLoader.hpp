// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/views/StringView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"                   // IWYU pragma: keep
#include "EcsTypes.hpp"

namespace gp::renderer
{
class GpuResourceManager;
}   // namespace gp::renderer

namespace gp::ecs
{
class World;
}   // namespace gp::ecs

namespace gp::editor
{

/// @brief Parses a glTF 2.0 file (`.gltf` or `.glb`) through the VFS and spawns its meshes as entities.
/// @details Pipeline, run once at startup with no offline cooking (a temporary adapter until the asset pipeline):
///          1. The file and every external buffer / image it references are read through `gp::vfs`
///             (relative URIs resolve against the glTF's own VFS directory); `fastgltf` never touches the disk.
///          2. Every triangle primitive becomes one renderer mesh (`MeshUploadDesc`: `rendercore` split streams,
///             `UInt32` indices, one LOD, one section) sub-allocated in the `GeometryPool`.
///          3. Images are decoded to RGBA8 with `stb_image` and created as single-mip textures; materials reference
///             them by handle (missing ones resolve to the manager's fallbacks).
///          4. The default scene's node tree is flattened into one root entity per (node, primitive), at its
///             glTF world placement (`LocalTransform`, `WorldTransform`, `StaticMeshComponent`).
/// @note Main / render thread only: the manager records uploads on the immediate command list.
/// @param[in] vfsUri Logical VFS URI of the glTF file (e.g. `game://models/DamagedHelmet/DamagedHelmet.gltf`).
/// @param[in,out] resources Manager creating the meshes, textures and materials.
/// @param[in,out] world Receives the entities; untouched on failure (every created resource is released).
/// @return True if the scene was loaded with at least one drawable entity; false otherwise (errors are logged).
[[nodiscard]] bool
    loadGltfScene(const gp::StringView vfsUri, renderer::GpuResourceManager& resources, ecs::World& world) noexcept;

/// @brief Builds the built-in demo scene: a spinning cube (animated by the host) over a floor slab.
/// @details Used when no glTF asset loads; it goes through the same resource and scene path as any asset.
/// @param[in,out] resources Manager creating the cube mesh and its two materials.
/// @param[in,out] world Receives the two entities.
/// @param[out] outAnimatedEntity Receives the cube entity the host spins.
/// @return True if the resources were created.
[[nodiscard]] bool
    loadDemoScene(renderer::GpuResourceManager& resources, ecs::World& world, ecs::Entity& outAnimatedEntity) noexcept;

}   // namespace gp::editor
