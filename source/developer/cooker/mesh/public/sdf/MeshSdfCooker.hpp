// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "AssetBlobWriter.hpp"
#include "containers/arrays/Vector.hpp"      // IWYU pragma: keep
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CookerMesh.hpp"
#include "CoreMinimal.hpp"
#include "geometry/MeshSdfLayout.hpp"
#include "maths/vector/Vector3.hpp"

namespace gp::cooker
{

/// @brief Tuning knobs for baking a per-mesh sparse `8^3`-brick signed distance field.
struct MeshSdfCookSettings
{
    /// @brief Maximum voxel resolution along the mesh's longest axis (rounded up to a multiple of `8`; clamped to
    ///        `[8, 64]`).
    UInt32 maxResolution{ 24u };

    /// @brief Narrow-band half-width expressed in mip-0 voxels (`>= 2.0`).
    Float32 narrowBandVoxels{ 4.0f };

    /// @brief Maximum mip levels to generate (`[1, rendercore::kMeshSdfMaxMipCount]`).
    UInt32 maxMipCount{ 3u };
};

/// @brief Cooked per-mesh sparse `8^3`-brick signed distance field payload.
struct MeshSdfData
{
    /// @brief Chunk root header.
    rendercore::MeshSdfHeader header{};

    /// @brief Per-mip descriptors (`header.mipCount` entries).
    gp::Vector<rendercore::MeshSdfMipHeader> mips{};

    /// @brief Flat brick indirection table across all mips (`header.totalIndirectionCount` entries).
    gp::Vector<UInt32> indirection{};

    /// @brief Dense quantized narrow-band brick voxels (`header.totalBrickCount * 512` `UInt8` entries).
    gp::Vector<UInt8> bricks{};
};

/// @brief Bakes a per-mesh sparse `8^3`-brick signed distance field with narrow band and mip chain.
/// @details Computes exact point-to-triangle distance using Ericson's Voronoi region closest-point algorithm and
///          determines the sign via angle-weighted vertex/edge/face pseudonormals (Baerentzen & Aanaes 2005).
///          Bricks lying entirely outside `+W` or inside `-W` are omitted from the dense payload and marked with
///          `kMeshSdfInvalidBrick` / `kMeshSdfSolidInsideBrick` in the indirection table.
/// @param[in] positions Mesh vertex positions in local space.
/// @param[in] indices Triangle list indices (length must be a non-zero multiple of 3).
/// @param[in] settings Resolution, narrow band, and mip depth settings.
/// @param[out] outSdf Receives the baked sparse brick SDF and mip chain.
/// @return True on success; false if the input geometry is empty or malformed.
[[nodiscard]] GP_COOKER_MESH_API bool buildMeshSdf(
    gp::ConstVectorView<math::Vector3<Float32>> positions,
    gp::ConstVectorView<UInt32> indices,
    const MeshSdfCookSettings& settings,
    MeshSdfData& outSdf
) noexcept;

/// @brief Serializes `sdf` into a flat byte buffer matching `ChunkType::DistanceField`.
/// @param[in] sdf Baked SDF payload from `buildMeshSdf()`.
/// @param[out] outBytes Receives the serialized chunk bytes.
/// @return True if `sdf` is valid and serialized cleanly; false otherwise.
[[nodiscard]] GP_COOKER_MESH_API bool
    serializeMeshSdfChunk(const MeshSdfData& sdf, gp::Vector<UInt8>& outBytes) noexcept;

/// @brief Writes `sdf` into `writer` as a `ChunkType::DistanceField` chunk.
/// @param[in] sdf Baked SDF payload from `buildMeshSdf()`.
/// @param[in,out] writer Asset blob writer receiving the chunk.
/// @return True on success; false if `sdf` is invalid.
[[nodiscard]] GP_COOKER_MESH_API bool writeMeshSdfChunk(const MeshSdfData& sdf, AssetBlobWriter& writer) noexcept;

}   // namespace gp::cooker
