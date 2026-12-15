// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "AssetBlobWriter.hpp"
#include "containers/arrays/Vector.hpp"      // IWYU pragma: keep
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CookerMesh.hpp"
#include "CoreMinimal.hpp"
#include "geometry/MeshCardsLayout.hpp"
#include "maths/vector/Vector3.hpp"

namespace gp::cooker
{

/// @brief Tuning knobs for baking per-mesh axis-aligned surface cache cards (`<= 6`).
struct MeshCardsCookSettings
{
    /// @brief Maximum cards to emit per mesh (clamped to `[1, rendercore::kMeshCardsMaxPerMesh]`).
    UInt32 maxCards{ rendercore::kMeshCardsMaxPerMesh };

    /// @brief Minimum share of total mesh surface area a cardinal direction must own to emit a card.
    Float32 minDirectionAreaFraction{ 0.01f };

    /// @brief Minimum half-depth padding fraction relative to the mesh's longest axis (keeps flat quads
    /// non-degenerate).
    Float32 minDepthFraction{ 0.02f };
};

/// @brief Cooked per-mesh axis-aligned surface cards payload (`<= 6` cards).
struct MeshCardsData
{
    /// @brief Chunk root header.
    rendercore::MeshCardsHeader header{};

    /// @brief Cooked card descriptors (`header.cardCount` entries, sorted by descending `surfaceAreaWeight`).
    gp::Vector<rendercore::MeshCardDesc> cards{};
};

/// @brief Bakes up to 6 axis-aligned surface cards for a mesh by clustering triangles onto dominant cardinal normals.
/// @param[in] positions Mesh vertex positions in local space.
/// @param[in] indices Triangle list indices (length must be a non-zero multiple of 3).
/// @param[in] settings Card budget and pruning thresholds.
/// @param[out] outCards Receives the cooked cards payload.
/// @return True on success; false if the input geometry is empty or malformed.
[[nodiscard]] GP_COOKER_MESH_API bool buildMeshCards(
    gp::ConstVectorView<math::Vector3<Float32>> positions,
    gp::ConstVectorView<UInt32> indices,
    const MeshCardsCookSettings& settings,
    MeshCardsData& outCards
) noexcept;

/// @brief Serializes `cards` into a flat byte buffer matching `ChunkType::SurfaceCards`.
/// @param[in] cards Cooked cards payload from `buildMeshCards()`.
/// @param[out] outBytes Receives the serialized chunk bytes.
/// @return True when valid and serialized cleanly; false otherwise.
[[nodiscard]] GP_COOKER_MESH_API bool
    serializeMeshCardsChunk(const MeshCardsData& cards, gp::Vector<UInt8>& outBytes) noexcept;

/// @brief Writes `cards` into `writer` as a `ChunkType::SurfaceCards` chunk.
/// @param[in] cards Cooked cards payload from `buildMeshCards()`.
/// @param[in,out] writer Asset blob writer receiving the chunk.
/// @return True on success; false if `cards` is invalid.
[[nodiscard]] GP_COOKER_MESH_API bool writeMeshCardsChunk(const MeshCardsData& cards, AssetBlobWriter& writer) noexcept;

}   // namespace gp::cooker
