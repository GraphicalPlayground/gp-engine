// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// HW + SW Visibility Buffer merge/resolve pass (RND-1103):
//   Fullscreen-triangle graphics pass (paired with `Tonemap.hlsl:mainVS`) drawn in-place over `VisibilityBuffer`
//   (`R32_UInt`, Load) and `SceneDepth` (`D32_Float`, Load, DepthWrite = true, CompareFunction = DepthNearOrEqual /
//   Reverse-Z `>=`). Reads `gSwVisBuffer64` (`uint64_t` per pixel), discards empty pixels, and outputs `(visId, depth)`
//   so the hardware depth test atomically merges closer SW micropolygon fragments into both the unified Visibility
//   Buffer and `SceneDepth` before Phase 8 Hi-Z downsample and Phase 9 material shading.

#define GP_VISBUFFER_ENABLE_INT64
#include "/Engine/Shaders/private/visbuffer/VisibilityBuffer.hlsli"

uint4 uMergeParams;   // x: target width, y: target height, z: unused, w: unused.

[[vk::binding(1)]] StructuredBuffer<uint64_t> gSwVisBuffer64;

struct MergeOutput
{
    uint visId : SV_Target0;
    float depth : SV_Depth;
};

MergeOutput mainPS(float4 position : SV_Position)
{
    const uint2 coord = uint2(position.xy);
    if (coord.x >= uMergeParams.x || coord.y >= uMergeParams.y)
    {
        discard;
    }

    const uint64_t swWord = gSwVisBuffer64[coord.y * uMergeParams.x + coord.x];
    if (swWord == uint64_t(0))
    {
        discard;
    }

    MergeOutput output;
    output.visId = unpackVisBuffer64Id(swWord);
    output.depth = asfloat(unpackVisBuffer64DepthBits(swWord));
    return output;
}
