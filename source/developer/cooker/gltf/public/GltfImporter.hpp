// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "AssetTypes.hpp"
#include "containers/views/StringView.hpp"   // IWYU pragma: keep
#include "CookerGLTF.hpp"
#include "CoreMinimal.hpp"

namespace gp::cooker
{

class CookContext;
class ManifestWriter;

/// @brief Version of the glTF importer's material and scene output; bump it when either layout changes.
inline constexpr UInt32 kGltfImporterVersion = 1u;

/// @brief Cooks a glTF 2.0 file and everything it references into the context's derived-data cache.
/// @details One source file becomes several assets, each named by a URI fragment of the source URI:
///          - `#mesh<i>`: glTF mesh `i`; its triangle primitives become the mesh's sections, in order.
///          - `#image<i>.<usage>`: glTF image `i` cooked for one material slot. The slot sets the usage
///            (`basecolor` for base color and emissive, `normal` for normal maps).
///          - `#orm<o>.<m>`: occlusion image `o` packed with metallic-roughness image `m` (`x` when absent).
///          - `#material<i>`: glTF material `i`.
///          - the source URI itself: the default scene, one entity per node, parents before children.
///          Geometry is kept in the file's units and placement: nothing is rescaled or recentered.
///          Textures and meshes are looked up in the cache first and cooked only on a miss.
///          Every asset is added to `manifest` with its cached URI.
/// @param[in] sourceUri VFS URI of the `.gltf` file. External buffers and images resolve next to it.
/// @param[in,out] context Cook context; it must have a derived-data cache.
/// @param[in,out] manifest Receives one row per cooked asset.
/// @return The scene asset id, or `asset::kInvalidAssetId` if the file could not be read, parsed or cooked.
[[nodiscard]] GP_COOKER_GLTF_API asset::AssetId
    importGltf(const gp::StringView sourceUri, CookContext& context, ManifestWriter& manifest) noexcept;

}   // namespace gp::cooker
