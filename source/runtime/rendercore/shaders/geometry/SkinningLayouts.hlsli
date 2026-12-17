// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// GPU skinning job record and tangent-frame encoding. Mirrors `rendercore/public/geometry/SkinningLayouts.hpp`;
// change both together.
//
// Mounted at `/Engine/RenderCore`; include it as `#include "/Engine/RenderCore/geometry/SkinningLayouts.hlsli"`.

#pragma once

#include "/Engine/RenderCore/RenderCoreLayouts.hlsli"

#define GP_SKINNING_GROUP_SIZE            64u
#define GP_SKINNING_BONE_ROWS             3u
#define GP_SKINNING_JOB_FLAG_FIRST_FRAME  (1u << 0u)

/// `SkinningJobGpu`: one skinned instance (32 bytes).
struct SkinningJob
{
    uint sourcePosition;
    uint sourceTangentFrame;
    uint sourceSkin;
    uint targetPosition;
    uint targetTangentFrame;
    uint vertexCount;   // Also the distance from the current pose to the previous one.
    uint firstBone;
    uint flags;
};

/// Octahedral mapping, mirroring `math::encodeOctahedral` (Cigolle et al., JCGT 2014).
float2 encodeOctahedral(float3 v)
{
    const float2 p = v.xy / max(abs(v.x) + abs(v.y) + abs(v.z), 1e-20f);
    if (v.z >= 0.0f)
    {
        return p;
    }
    const float2 signNotZero = float2(p.x >= 0.0f ? 1.0f : -1.0f, p.y >= 0.0f ? 1.0f : -1.0f);
    return (1.0f - abs(p.yx)) * signNotZero;
}

/// `toSNorm<Int16>` for two components, packed like `decodeSNorm16x2` reads them (x low half, y high half).
uint encodeSNorm16x2(float2 v)
{
    const int2 q = int2(round(clamp(v, -1.0f, 1.0f) * 32767.0f));
    return (uint(q.x) & 0xFFFFu) | (uint(q.y) << 16u);
}

/// Packs a `VertexTangentFrame` (inverse of `decodeTangentFrame`): the bitangent sign replaces bit 0 of tangent x.
uint2 encodeTangentFrame(float3 normal, float3 tangent, float bitangentSign)
{
    const uint packedTangent = encodeSNorm16x2(encodeOctahedral(tangent));
    return uint2(encodeSNorm16x2(encodeOctahedral(normal)), (packedTangent & ~1u) | (bitangentSign < 0.0f ? 1u : 0u));
}
