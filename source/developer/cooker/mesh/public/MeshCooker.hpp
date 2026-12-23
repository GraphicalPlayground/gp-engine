// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "AssetBlobWriter.hpp"
#include "CookerMesh.hpp"
#include "CoreMinimal.hpp"
#include "MeshCookSettings.hpp"
#include "MeshDescription.hpp"

namespace gp::thread
{

class JobSystem;

}   // namespace gp::thread

namespace gp::cooker
{

/// @brief Version of the `GPMS` payload produced by `cookMesh`; bump it to invalidate every cached mesh.
inline constexpr UInt32 kMeshCookerVersion = 12u;

/// @brief Cooks a mesh into the chunks of a `GPMS` blob.
/// @details Pipeline:
///          1. Expand to per-corner vertices; fill missing normals (flat) and tangents (MikkTSpace).
///          2. Weld corners that quantize identically (`meshopt_generateVertexRemap`); the material slot is in the key,
///          so every
///             vertex belongs to one section and per-section UV scale/bias stays exact.
///          3. Sort triangles by section.
///          4. Build discrete LODs from LOD 0 (`meshopt_simplify`); the stored error is absolute and monotonic.
///          5. Per LOD: optimize the vertex cache per section, compact and reorder the LOD's vertices for fetch.
///          6. Per LOD and section: build meshlets (64 vertices / 124 triangles) and their culling bounds.
///          7. Quantize to the `rendercore` streams and write `MeshLayout`, vertex streams, indices and meshlets.
///          8. Build and write the `ClusterDag` chunk from LOD 0's fetch-reordered vertices and indices.
///          9. Pack the `ClusterDag` and LOD 0 attributes into self-contained `<= 128 KiB` `ClusterPages` chunks.
///          Index values and meshlet vertex values are relative to their LOD's `firstVertex`.
/// @param[in] description Source mesh.
/// @param[in] settings Cook settings.
/// @param[in,out] writer Blob writer (created with `AssetType::Mesh`) that receives the chunks.
/// @param[in,out] jobSystem Job system building the `ClusterDag` in parallel, or nullptr. The blob is the same.
/// @return False if the description is malformed (sizes, out-of-range indices, no triangles).
[[nodiscard]] GP_COOKER_MESH_API bool cookMesh(
    const MeshDescription& description,
    const MeshCookSettings& settings,
    AssetBlobWriter& writer,
    gp::thread::JobSystem* const jobSystem = nullptr
) noexcept;

}   // namespace gp::cooker
