// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include <cstddef>

namespace gp::rendercore
{

/// @brief Threads per `SkinVertices.hlsl` workgroup: one per vertex.
inline constexpr UInt32 kSkinningGroupSize = 64u;

/// @brief `float4` rows of one bone in the skinning bone buffer (a row-major 3x4 matrix).
inline constexpr UInt32 kSkinningBoneRows = 3u;

/// @brief `SkinningJobGpu::flags` bit: the instance has no previous pose yet, so the shader writes the current pose
///        into both halves of its skinned copy (zero skinned motion on its first frame).
inline constexpr UInt32 kSkinningJobFlagFirstFrame = 1u << 0u;

/// @brief One skinned instance `SkinVertices.hlsl` poses this frame (32 bytes, std430).
/// @details The instance owns `2 * vertexCount` elements of the `Position` arena from `targetPosition`: the current
///          pose, then the previous one. Each thread moves its vertex's current pose to the previous half before
///          writing the new pose, so velocity reads last frame's skinning without a second bone palette.
///          Tangent frames keep the current pose only.
struct SkinningJobGpu
{
    UInt32 sourcePosition{ 0u };       ///< `Position` element of the mesh's vertex 0 (bind pose).
    UInt32 sourceTangentFrame{ 0u };   ///< `TangentFrame` element of the mesh's vertex 0.
    UInt32 sourceSkin{ 0u };           ///< `Skin` element of the mesh's vertex 0.
    UInt32 targetPosition{ 0u };       ///< `Position` element of the skinned vertex 0 (current pose).
    UInt32 targetTangentFrame{ 0u };   ///< `TangentFrame` element of the skinned vertex 0.
    UInt32 vertexCount{ 0u };          ///< Vertices of every LOD; also the distance to the previous pose.
    UInt32 firstBone{ 0u };            ///< First bone of the instance's palette in the frame's bone buffer.
    UInt32 flags{ 0u };                ///< `kSkinningJobFlag*` bits.
};

static_assert(sizeof(SkinningJobGpu) == 32u, "SkinningJobGpu must be 32 bytes.");
static_assert(offsetof(SkinningJobGpu, targetPosition) == 12u);
static_assert(offsetof(SkinningJobGpu, vertexCount) == 20u);
static_assert(offsetof(SkinningJobGpu, flags) == 28u);

}   // namespace gp::rendercore
