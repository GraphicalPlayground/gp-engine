// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/views/StringView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"                   // IWYU pragma: keep

namespace gp::editor
{

struct RenderScene;

/// @brief Parses a glTF 2.0 file (`.gltf` or `.glb`) through the VFS and uploads it into a flat `RenderScene`.
/// @details Pipeline, run once at startup with no offline cooking:
///          1. The file and every external buffer / image it references are read through `gp::vfs`
///             (relative URIs resolve against the glTF's own VFS directory); `fastgltf` never touches the disk.
///          2. Every triangle primitive becomes one `RenderMesh` (interleaved `MeshVertex` + `UInt32` indices).
///          3. Images are decoded to RGBA8 with `stb_image` and uploaded as single-mip textures.
///          4. The default scene's node tree is flattened into world matrices, then rescaled and recentered so the
///             whole scene fits the editor's origin-centered orbit camera.
/// @note Main / render thread only: records uploads on the immediate command list. Requires an active RHI.
/// @param[in] vfsUri Logical VFS URI of the glTF file (e.g. `game://models/DamagedHelmet/DamagedHelmet.gltf`).
/// @param[out] outScene Receives the loaded scene; reset first, left empty on failure.
/// @return True if the scene was loaded with at least one drawable instance; false otherwise (errors are logged).
[[nodiscard]] bool loadGltfScene(const gp::StringView vfsUri, RenderScene& outScene) noexcept;

}   // namespace gp::editor
