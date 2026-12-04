// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "maths/vector/Vector3.hpp"
#include <cstddef>
#include <type_traits>

namespace gp::rendercore
{

/// @brief Maximum vertices per meshlet (one 64-lane wave, or two 32-lane waves, per meshlet).
inline constexpr UInt32 kMaxMeshletVertices = 64u;

/// @brief Maximum triangles per meshlet (meshoptimizer's recommended limit for NVIDIA and AMD mesh shaders).
inline constexpr UInt32 kMaxMeshletTriangles = 124u;

/// @brief Bytes per meshlet-local triangle: three `UInt8` indices into the meshlet's vertex list.
inline constexpr UInt32 kMeshletTriangleStride = 3u;

/// @brief Alignment, in bytes, of each meshlet's run in the local triangle buffer.
/// @details Each run starts on a 4-byte boundary so a shader can fetch it with 32-bit `ByteAddressBuffer` loads.
inline constexpr UInt32 kMeshletTriangleAlignment = 4u;

/// @brief One meshlet: a small cluster of triangles sharing at most 64 vertices (16 bytes).
/// @details A meshlet owns two ranges, both laid out as meshoptimizer's `meshopt_buildMeshlets` writes them:
///          - `vertexCount` entries of the `UInt32` vertex remap buffer, starting at `vertexOffset`. Each entry is a
///            vertex index relative to the LOD's first vertex, so the meshlet reads the regular split streams.
///          - `triangleCount * 3` bytes of the `UInt8` local triangle buffer, starting at byte `triangleOffset`
///            (a multiple of `kMeshletTriangleAlignment`). Each byte indexes the meshlet's vertex list.
/// @note A later cluster LOD system groups meshlets into a DAG (`ClusterGroup`); that layout is reserved and lives in
///       its own chunk so this one never changes.
struct Meshlet
{
public:
    UInt32 vertexOffset{ 0u };     //<! First entry in the `UInt32` vertex remap buffer.
    UInt32 triangleOffset{ 0u };   //<! First byte in the `UInt8` local triangle buffer.
    UInt32 vertexCount{ 0u };      //<! Vertex count, at most `kMaxMeshletVertices`.
    UInt32 triangleCount{ 0u };    //<! Triangle count, at most `kMaxMeshletTriangles`.
};

/// @brief Culling bounds of one meshlet: bounding sphere and backface normal cone (32 bytes, two `float4`).
/// @details Matches `meshopt_computeMeshletBounds`. The cone test needs no apex: a meshlet is entirely back-facing
///          when `dot(center - cameraPosition, coneAxis) >= coneCutoff * length(center - cameraPosition) + radius`.
///          A `coneCutoff` of `1` disables the test (the normals spread too much for a useful cone).
/// @note Kept in `Float32` instead of meshoptimizer's 4-byte `SNorm8` cone: the layout stays two `float4` loads, and
///       the quantized cone's extra conservativeness would cull fewer meshlets.
struct MeshletBounds
{
public:
    math::Vector3<Float32> center{ 0.0f };     //<! Bounding sphere center (mesh local space).
    Float32 radius{ 0.0f };                    //<! Bounding sphere radius.
    math::Vector3<Float32> coneAxis{ 0.0f };   //<! Unit axis of the normal cone.
    Float32 coneCutoff{ 1.0f };                //<! `cos(coneHalfAngle + pi / 2)`; `1` means never culled.
};

static_assert(sizeof(Meshlet) == 16, "Meshlet must match meshopt_Meshlet (4 x UInt32).");
static_assert(sizeof(MeshletBounds) == 32, "MeshletBounds must be two float4.");
static_assert(offsetof(MeshletBounds, coneAxis) == 16, "coneAxis must start the second float4.");
static_assert(std::is_trivially_copyable_v<Meshlet>);
static_assert(std::is_trivially_copyable_v<MeshletBounds>);

}   // namespace gp::rendercore
