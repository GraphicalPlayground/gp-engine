// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Buffer visualization: replaces the Tonemap pass to show what the deferred passes produced, either one buffer
// fullscreen or all six in a 3 x 2 overview. Runs with the Tonemap vertex stage (one fullscreen triangle).
//
// | Tile | Buffer (pass)                          | Shown as                                                  |
// | :--- | :------------------------------------- | :-------------------------------------------------------- |
// | 0    | SceneColorHDR (DeferredLighting)       | tonemapped, exactly as the Tonemap pass would             |
// | 1    | GBufferA (GBuffer)                     | base color, decoded to linear then shown in sRGB          |
// | 2    | GBufferB (GBuffer)                     | world normal as stored: x red, y green, z blue            |
// | 3    | SceneDepth (DepthPrePass)              | eye distance: white near, black at the range; sky black   |
// | 4    | GBufferC (GBuffer)                     | metallic in red, roughness in green                       |
// | 5    | LightGrid (LightCull)                  | lights per 16 x 16 tile as a heat map over the dimmed lit image |
//
// Every tile computes a display-space color; the last step undoes the sRGB encode when the target applies it on store.

#include "DeferredCommon.hlsli"

float4x4 uInvViewProj;
float4 uCameraPosition;   // xyz: eye, w: distance (m) shown as black in the depth view.
float4 uParams;           // xy: output size (pixels), z: exposure, w: 1 to sRGB-encode (UNorm target), 0 if not.
uint4 uMode;              // x: 0 overview, 1 + tile for one buffer fullscreen; y: light tiles along X; zw: render size.

[[vk::binding(1)]] Texture2D<float4> gSceneColorHDR;
[[vk::binding(2)]] Texture2D<float4> gGBufferA;
[[vk::binding(3)]] Texture2D<float4> gGBufferB;
[[vk::binding(4)]] Texture2D<float4> gGBufferC;
[[vk::binding(5)]] Texture2D<float> gSceneDepth;
[[vk::binding(6)]] StructuredBuffer<uint> gLightGrid;

static const uint kOverviewColumns = 3;
static const uint kOverviewRows = 2;

// Lights per tile that saturate the heat map.
static const float kHeatMapMaxLights = 8.0f;

// Blue -> cyan -> green -> yellow -> red over [0, 1].
float3 heatColor(float t)
{
    return saturate(float3(1.5f - abs(4.0f * t - 3.0f), 1.5f - abs(4.0f * t - 2.0f), 1.5f - abs(4.0f * t - 1.0f)));
}

// Display-space (sRGB) color of buffer `tile` at render-target pixel `pixel`.
float3 shadeTile(uint tile, uint2 pixel)
{
    const int3 location = int3(pixel, 0);
    switch (tile)
    {
    case 1u:
    {
        const float3 encodedAlbedo = gGBufferA.Load(location).rgb;
        return encodeSRGB(encodedAlbedo * encodedAlbedo);
    }
    case 2u:
        return gGBufferB.Load(location).xyz;
    case 3u:
    {
        const float depth = gSceneDepth.Load(location);
        if (depth >= 1.0f)
        {
            return float3(0.0f, 0.0f, 0.0f);
        }
        const float3 worldPosition = reconstructWorldPosition(pixel, float2(uMode.zw), depth, uInvViewProj);
        const float eyeDistance = distance(worldPosition, uCameraPosition.xyz);
        return (1.0f - saturate(eyeDistance / uCameraPosition.w)).xxx;
    }
    case 4u:
        return float3(gGBufferC.Load(location).xy, 0.0f);
    case 5u:
    {
        const float3 dimmedLit = 0.35f * encodeSRGB(tonemapACES(gSceneColorHDR.Load(location).rgb * uParams.z));
        const uint2 lightTile = pixel / GP_LIGHT_TILE_SIZE;
        const uint lightCount = gLightGrid[(lightTile.y * uMode.y + lightTile.x) * GP_MAX_LIGHTS_PER_TILE];
        if (lightCount == 0u)
        {
            return dimmedLit;
        }
        return lerp(dimmedLit, heatColor(saturate(float(lightCount) / kHeatMapMaxLights)), 0.6f);
    }
    default:
        return encodeSRGB(tonemapACES(gSceneColorHDR.Load(location).rgb * uParams.z));
    }
}

float4 mainPS(float4 position : SV_Position) : SV_Target0
{
    const float2 renderSize = float2(uMode.zw);
    float2 uv = position.xy / uParams.xy;
    uint tile = uMode.x - 1u;
    float3 display = float3(0.015f, 0.015f, 0.018f);   // Letterbox and separator color.
    if (uMode.x == 0u)
    {
        // Each cell shows the whole render target, scaled to fit and centered (aspect kept, letterboxed).
        const float2 cellSize = uParams.xy / float2(kOverviewColumns, kOverviewRows);
        const uint2 cell = min(uint2(position.xy / cellSize), uint2(kOverviewColumns - 1u, kOverviewRows - 1u));
        const float scale = min(cellSize.x / renderSize.x, cellSize.y / renderSize.y);
        const float2 contentSize = renderSize * scale;
        const float2 contentOrigin = float2(cell) * cellSize + 0.5f * (cellSize - contentSize);
        tile = cell.y * kOverviewColumns + cell.x;
        uv = (position.xy - contentOrigin) / contentSize;
        // A pixel of margin on every side keeps neighboring tiles visibly apart.
        const float2 margin = 1.0f / contentSize;
        if (any(uv < margin) || any(uv > 1.0f - margin))
        {
            return float4(uParams.w > 0.5f ? display : decodeSRGB(display), 1.0f);
        }
    }

    const uint2 pixel = min(uint2(uv * renderSize), uMode.zw - 1u);
    display = shadeTile(tile, pixel);
    return float4(uParams.w > 0.5f ? display : decodeSRGB(display), 1.0f);
}
