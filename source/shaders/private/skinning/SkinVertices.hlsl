// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// GPU skinning: poses every skinned instance into its own copy of the `Position` and `TangentFrame` arenas.
//
// One dispatch row per instance (`SV_GroupID.y`), one thread per vertex. Linear blend skinning: the four weighted bones
// of the vertex's `Skin` element blend into one 3x4 matrix that takes the bind-pose vertex to the instance's local
// space (`SkinningSceneExtension`). Every raster path, the visibility buffer, velocity and the ray tracing BLAS then
// read the copy through the instance's `vertexOffsets` like any rigid mesh. Before writing the new pose, each thread
// moves its vertex's current pose to the previous half of the copy: last frame's skinning, read back by velocity.

#include "/Engine/RenderCore/RenderCoreLayouts.hlsli"
#include "/Engine/RenderCore/geometry/SkinningLayouts.hlsli"

uint4 uSkinningParams;   // x: job count.

[[vk::binding(1)]] StructuredBuffer<SkinningJob> gJobs;
[[vk::binding(2)]] StructuredBuffer<float4> gBones;   // `GP_SKINNING_BONE_ROWS` rows per bone.
[[vk::binding(3)]] ByteAddressBuffer gSkin;
[[vk::binding(4)]] RWByteAddressBuffer gPositions;
[[vk::binding(5)]] RWByteAddressBuffer gTangentFrames;

/// Accumulates `weight * bone` into the three rows of a blended matrix.
void accumulateBone(inout float4 rows[3], uint bone, float weight)
{
    const uint row = bone * GP_SKINNING_BONE_ROWS;
    rows[0] += weight * gBones[row + 0u];
    rows[1] += weight * gBones[row + 1u];
    rows[2] += weight * gBones[row + 2u];
}

[numthreads(GP_SKINNING_GROUP_SIZE, 1, 1)]
void mainCS(uint3 groupId : SV_GroupID, uint threadIndex : SV_GroupIndex)
{
    if (groupId.y >= uSkinningParams.x)
    {
        return;
    }
    const SkinningJob job = gJobs[groupId.y];
    const uint vertex = groupId.x * GP_SKINNING_GROUP_SIZE + threadIndex;
    if (vertex >= job.vertexCount)
    {
        return;
    }

    // `VertexSkin`: x = joints 0|1, y = joints 2|3, z = weights 0|1, w = weights 2|3 (16 bits each).
    const uint4 skin = gSkin.Load4((job.sourceSkin + vertex) * GP_VERTEX_SKIN_STRIDE);
    const float2 weights01 = decodeUNorm16x2(skin.z);
    const float2 weights23 = decodeUNorm16x2(skin.w);
    float4 rows[3] = { float4(0.0f, 0.0f, 0.0f, 0.0f), float4(0.0f, 0.0f, 0.0f, 0.0f), float4(0.0f, 0.0f, 0.0f, 0.0f) };
    accumulateBone(rows, job.firstBone + (skin.x & 0xFFFFu), weights01.x);
    accumulateBone(rows, job.firstBone + (skin.x >> 16u), weights01.y);
    accumulateBone(rows, job.firstBone + (skin.y & 0xFFFFu), weights23.x);
    accumulateBone(rows, job.firstBone + (skin.y >> 16u), weights23.y);

    const float3 bindPosition = asfloat(gPositions.Load3((job.sourcePosition + vertex) * GP_VERTEX_POSITION_STRIDE));
    const float3 position = float3(
        dot(rows[0].xyz, bindPosition) + rows[0].w,
        dot(rows[1].xyz, bindPosition) + rows[1].w,
        dot(rows[2].xyz, bindPosition) + rows[2].w
    );

    const uint currentByte = (job.targetPosition + vertex) * GP_VERTEX_POSITION_STRIDE;
    const uint previousByte = (job.targetPosition + job.vertexCount + vertex) * GP_VERTEX_POSITION_STRIDE;
    const bool isFirstFrame = (job.flags & GP_SKINNING_JOB_FLAG_FIRST_FRAME) != 0u;
    const uint3 previous = isFirstFrame ? asuint(position) : gPositions.Load3(currentByte);
    gPositions.Store3(previousByte, previous);
    gPositions.Store3(currentByte, asuint(position));

    // shortcut: the blended matrix rotates normals as directions (exact for rigid and uniform-scale bones), switch to
    //           its inverse transpose when non-uniformly scaled joints show lighting errors.
    const TangentFrame frame =
        decodeTangentFrame(gTangentFrames.Load2((job.sourceTangentFrame + vertex) * GP_VERTEX_TANGENT_FRAME_STRIDE));
    const float3 normal = float3(dot(rows[0].xyz, frame.normal), dot(rows[1].xyz, frame.normal), dot(rows[2].xyz, frame.normal));
    const float3 tangent =
        float3(dot(rows[0].xyz, frame.tangent), dot(rows[1].xyz, frame.tangent), dot(rows[2].xyz, frame.tangent));
    const float normalLengthSq = dot(normal, normal);
    const float tangentLengthSq = dot(tangent, tangent);
    gTangentFrames.Store2(
        (job.targetTangentFrame + vertex) * GP_VERTEX_TANGENT_FRAME_STRIDE,
        encodeTangentFrame(
            (normalLengthSq > 1e-12f) ? normal * rsqrt(normalLengthSq) : frame.normal,
            (tangentLengthSq > 1e-12f) ? tangent * rsqrt(tangentLengthSq) : frame.tangent,
            frame.bitangentSign
        )
    );
}
