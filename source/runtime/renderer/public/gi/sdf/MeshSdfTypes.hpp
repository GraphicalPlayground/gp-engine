// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "scene/PackedTransform.hpp"
#include <type_traits>

namespace gp::renderer
{

/// @brief Sentinel mesh SDF slot index indicating no cooked SDF is registered for a mesh.
inline constexpr UInt32 kInvalidMeshSdfIndex = 0xFFFFFFFFu;

/// @brief Default brick grid edge of the 3D mesh SDF brick atlas (`16^3 = 4,096` bricks = `128^3` `R8_UNorm` = 2 MiB).
inline constexpr UInt32 kDefaultSdfAtlasEdgeBricks = 16u;

/// @brief GPU-visible per-mesh SDF descriptor (48 bytes, mirrors `MeshSdfGpuHeader` in `GlobalSdfCommon.hlsli`).
struct MeshSdfGpuHeader
{
    /// @brief `xyz` = padded local-space AABB min, `w` = narrow-band half-width `W`.
    Float32 localBoundsMinAndBand[4]{};

    /// @brief `xyz` = padded local-space AABB max, `w` = mip-0 voxel size.
    Float32 localBoundsMaxAndVoxel[4]{};

    /// @brief `xyz` = mip-0 brick counts `(bx, by, bz)`, `w` = first index in the global indirection buffer.
    UInt32 brickCountAndIndirection[4]{};
};

static_assert(sizeof(MeshSdfGpuHeader) == 48u, "MeshSdfGpuHeader must be 48 bytes (16-byte aligned).");
static_assert(std::is_trivially_copyable_v<MeshSdfGpuHeader>, "MeshSdfGpuHeader is uploaded raw to the GPU.");

/// @brief GPU-visible scene instance record consumed by `GlobalSdfCompose.hlsl` (80 bytes, 16-byte aligned).
struct GlobalSdfInstanceGpu
{
    /// @brief Inverse world transform (`local = localFromWorld * world`, 48 bytes).
    rendercore::PackedTransform3x4 localFromWorld{};

    /// @brief Conservative world-space AABB minimum `(x, y, z)`.
    Float32 worldBoundsMin[3]{};

    /// @brief Minimum positive axis scale converting local SDF distance to world distance.
    Float32 localToWorldScale{ 1.0f };

    /// @brief Conservative world-space AABB maximum `(x, y, z)`.
    Float32 worldBoundsMax[3]{};

    /// @brief Index into `MeshSdfAtlas`'s `MeshSdfGpuHeader` structured buffer.
    UInt32 meshSdfIndex{ kInvalidMeshSdfIndex };
};

static_assert(sizeof(GlobalSdfInstanceGpu) == 80u, "GlobalSdfInstanceGpu must be 80 bytes (16-byte aligned).");
static_assert(std::is_trivially_copyable_v<GlobalSdfInstanceGpu>, "GlobalSdfInstanceGpu is uploaded raw to the GPU.");

/// @brief Telemetry snapshot for `MeshSdfAtlas`.
struct MeshSdfAtlasStats
{
    /// @brief Number of meshes currently registered with cooked SDF bricks.
    UInt32 registeredMeshCount{ 0u };

    /// @brief Number of `8^3` atlas brick slots currently occupied.
    UInt32 allocatedBrickCount{ 0u };

    /// @brief Total `8^3` brick slot capacity (`atlasEdgeBricks^3`).
    UInt32 maxBrickCount{ 0u };

    /// @brief Atlas brick grid edge (`texelEdge = atlasEdgeBricks * 8`).
    UInt32 atlasEdgeBricks{ 0u };
};

}   // namespace gp::renderer
