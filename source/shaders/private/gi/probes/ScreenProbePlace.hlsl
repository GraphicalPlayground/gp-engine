// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// P6.1 Adaptive Screen Probe Placement.
// Places one uniform probe per 16x16 screen tile (with temporal jitter inside the tile) and appends
// adaptive refinement probes whenever a tile exhibits depth or normal discontinuities.

#include "/Engine/Shaders/private/gi/probes/ScreenProbeCommon.hlsli"
#include "/Engine/Shaders/private/lighting/stochastic/StochasticLightingCommon.hlsli"

float4x4 uInvViewProj;
uint4 uScreenAndGridDims;   // xy = screen width/height, zw = probesX/probesY
uint4 uAdaptiveAndFrame;    // x = maxAdaptive, y = frameIndex, z = stochasticTileCountX (0=off), w = stochasticTileCountY
float4 uThresholds;         // x = depthDiscontinuity, y = normalMinDot, z = skyEps

[[vk::binding(1)]] Texture2D<float> gSceneDepth;
[[vk::binding(2)]] Texture2D<float4> gWorldNormal;
[[vk::binding(3)]] RWStructuredBuffer<ScreenProbeHeaderGpu> gUniformProbes;
[[vk::binding(4)]] RWStructuredBuffer<ScreenProbeHeaderGpu> gAdaptiveProbes;
[[vk::binding(5)]] RWStructuredBuffer<uint> gAdaptiveCount;
[[vk::binding(6)]] StructuredBuffer<uint> gStochasticTileBitmask;

[numthreads(8, 8, 1)]
void placeProbesCS(uint3 dispatchId : SV_DispatchThreadID)
{
    const uint2 probeCoord = dispatchId.xy;
    if (probeCoord.x >= uScreenAndGridDims.z || probeCoord.y >= uScreenAndGridDims.w)
    {
        return;
    }

    const uint2 screenSize = uScreenAndGridDims.xy;
    const uint probeIndex = probeCoord.y * uScreenAndGridDims.z + probeCoord.x;

    // P5.8: Skip probe placement when all 4 underlying 8x8 stochastic tiles are sky/empty.
    if (uAdaptiveAndFrame.z > 0u && uAdaptiveAndFrame.w > 0u)
    {
        const uint tx0 = min(probeCoord.x * 2u, uAdaptiveAndFrame.z - 1u);
        const uint ty0 = min(probeCoord.y * 2u, uAdaptiveAndFrame.w - 1u);
        const uint tx1 = min(tx0 + 1u, uAdaptiveAndFrame.z - 1u);
        const uint ty1 = min(ty0 + 1u, uAdaptiveAndFrame.w - 1u);
        const uint mask = gStochasticTileBitmask[ty0 * uAdaptiveAndFrame.z + tx0] |
                          gStochasticTileBitmask[ty0 * uAdaptiveAndFrame.z + tx1] |
                          gStochasticTileBitmask[ty1 * uAdaptiveAndFrame.z + tx0] |
                          gStochasticTileBitmask[ty1 * uAdaptiveAndFrame.z + tx1];
        if ((mask & GP_STOCHASTIC_TILE_NEEDS_GI) == 0u)
        {
            ScreenProbeHeaderGpu emptyHeader;
            emptyHeader.worldPosAndDepth = float4(0.0f, 0.0f, 0.0f, 0.0f);
            emptyHeader.normalAndPackedCoord = float4(0.0f, 1.0f, 0.0f, 0.0f);
            gUniformProbes[probeIndex] = emptyHeader;
            return;
        }
    }

    // Halton-like jittered offset within the 16x16 tile.
    const uint jitterX = ((uAdaptiveAndFrame.y * 5u + probeCoord.x * 3u) & 7u) + 4u;
    const uint jitterY = ((uAdaptiveAndFrame.y * 7u + probeCoord.y * 5u) & 7u) + 4u;
    const uint2 centerPixel = min(probeCoord * GP_SCREEN_PROBE_SPACING + uint2(jitterX, jitterY), screenSize - 1u);

    const float depth = gSceneDepth.Load(int3(centerPixel, 0));
    ScreenProbeHeaderGpu header;
    if (depth <= uThresholds.z)
    {
        header.worldPosAndDepth = float4(0.0f, 0.0f, 0.0f, 0.0f);
        header.normalAndPackedCoord = float4(0.0f, 1.0f, 0.0f, 0.0f);
        gUniformProbes[probeIndex] = header;
        return;
    }

    const float3 worldPos = reconstructWorldPosition(centerPixel, float2(screenSize), depth, uInvViewProj);
    const float3 normal = normalize(gWorldNormal.Load(int3(centerPixel, 0)).xyz * 2.0f - 1.0f);
    const uint packedCoord = (centerPixel.x & 0xFFFFu) | ((centerPixel.y & 0xFFFFu) << 16u);

    header.worldPosAndDepth = float4(worldPos, depth);
    header.normalAndPackedCoord = float4(normal, asfloat(packedCoord));
    gUniformProbes[probeIndex] = header;

    // Adaptive refinement: test tile corners for depth or normal discontinuity and emit extra probes.
    const uint2 cornerOffsets[4] = { uint2(2u, 2u), uint2(13u, 2u), uint2(2u, 13u), uint2(13u, 13u) };
    [unroll]
    for (uint c = 0u; c < 4u; ++c)
    {
        const uint2 cornerPixel = min(probeCoord * GP_SCREEN_PROBE_SPACING + cornerOffsets[c], screenSize - 1u);
        const float cornerDepth = gSceneDepth.Load(int3(cornerPixel, 0));
        if (cornerDepth <= uThresholds.z)
        {
            continue;
        }
        const float3 cornerNormal = normalize(gWorldNormal.Load(int3(cornerPixel, 0)).xyz * 2.0f - 1.0f);
        const float relDepthDiff = abs(cornerDepth - depth) / max(depth, 1e-4f);
        const float normalDot = dot(normal, cornerNormal);
        if (relDepthDiff > uThresholds.x || normalDot < uThresholds.y)
        {
            uint slot = 0u;
            InterlockedAdd(gAdaptiveCount[0], 1u, slot);
            if (slot < uAdaptiveAndFrame.x)
            {
                ScreenProbeHeaderGpu adaptive;
                const float3 cornerPos = reconstructWorldPosition(cornerPixel, float2(screenSize), cornerDepth, uInvViewProj);
                const uint cornerPacked = (cornerPixel.x & 0xFFFFu) | ((cornerPixel.y & 0xFFFFu) << 16u);
                adaptive.worldPosAndDepth = float4(cornerPos, cornerDepth);
                adaptive.normalAndPackedCoord = float4(cornerNormal, asfloat(cornerPacked));
                gAdaptiveProbes[slot] = adaptive;
            }
            break;
        }
    }
}
