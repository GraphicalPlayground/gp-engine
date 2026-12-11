// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Buffer visualization: replaces the Tonemap pass to show what the deferred and post-process passes produced, either
// one buffer fullscreen or the core six in a 3 x 2 overview. Runs with the Tonemap vertex stage (fullscreen triangle).
//
// | Tile | Buffer (pass)                          | Shown as                                                       |
// | :--- | :------------------------------------- | :------------------------------------------------------------- |
// | 0    | SceneColorTAA (TAA)                    | tonemapped lit output                                          |
// | 1    | GBufferA (GBuffer)                     | base color, decoded to linear then shown in sRGB               |
// | 2    | GBufferB (GBuffer)                     | world normal as stored: x red, y green, z blue                 |
// | 3    | SceneDepth (DepthPrePass)              | eye distance: white near, black at the range; sky black        |
// | 4    | GBufferC (GBuffer)                     | metallic in red, roughness in green                            |
// | 5    | LightGridCells (LightGridScatter)      | lights in each pixel's froxel as a heat map over the dimmed lit image |
// | 6    | SSAOBlurred (SSAOBlur)                 | grayscale ambient occlusion (white = unoccluded)               |
// | 7    | VelocityBuffer (Velocity)              | amplified screen-space motion (red = |dx|, green = |dy|)       |
// | 8    | BloomHalf (BloomUpsample)              | tonemapped additive bloom glow                                 |
// | 9    | ShadowCascade0..3 (ShadowCascade*)     | directional sun 3x3 PCF shadow visibility (white = lit)        |
// | 10   | VisibilityBuffer (VisBufferPass*)      | per-cluster hash color (`ClusterID`)                           |
// | 11   | VisibilityBuffer (VisBufferPass*)      | per-triangle hash color (`TriangleID`)                         |
// | 12   | VisibilityBuffer (VisBufferPass*)      | HW (green) vs. SW compute (magenta) cluster routing            |
// | 13   | VisibilityBuffer (VisBufferPass*)      | Active cluster LOD level (green=0, cyan=1, yellow=2, red=3+)   |
// | 14   | VisibilityBuffer (VisBufferPass*)      | Overdraw / local micropolygon density heat map (`NG-501`)      |
// | 15   | VisibilityBuffer + ClusterPageFixups   | DAG `ClusterGroup` ID hash color (`NG-501`)                    |
// | 16   | VisibilityBuffer + PageResidencyTable  | `GeometryPagePool` residency & physical slot state (`NG-501`)  |

#include "/Engine/Shaders/private/deferred/DeferredCommon.hlsli"
#include "/Engine/Shaders/private/lighting/LightGridCommon.hlsli"
#include "/Engine/Shaders/private/visbuffer/VisibilityBuffer.hlsli"
#include "/Engine/RenderCore/RenderCoreLayouts.hlsli"

struct VisibleCluster
{
    uint instanceIndex;
    uint meshletIndex;
    uint materialIndex;
    uint flags;
};

float4x4 uInvViewProj;
float4x4 uCascadeViewProj[GP_SHADOW_CASCADE_COUNT];
float4 uCascadeSplits;
float4 uShadowParams;     // x: texel size (0 = disabled), y: normal bias, z: depth bias, w: unused.
float4 uCameraPosition;   // xyz: eye, w: distance (m) shown as black in the depth view.
float4 uParams;           // xy: output size (pixels), z: exposure, w: 1 to sRGB-encode (UNorm target), 0 if not.
uint4 uMode;              // x: 0 overview, 1 + tile for one buffer fullscreen; y: unused; zw: render size.
LightGridParams uLightGrid;

[[vk::binding(1)]] Texture2D<float4> gSceneColorHDR;
[[vk::binding(2)]] Texture2D<float4> gGBufferA;
[[vk::binding(3)]] Texture2D<float4> gGBufferB;
[[vk::binding(4)]] Texture2D<float4> gGBufferC;
[[vk::binding(5)]] Texture2D<float> gSceneDepth;
[[vk::binding(6)]] StructuredBuffer<uint2> gLightGridCells;
[[vk::binding(7)]] Texture2D<float> gSSAO;
[[vk::binding(8)]] Texture2D<float2> gVelocity;
[[vk::binding(9)]] Texture2D<float4> gBloom;
[[vk::binding(10)]] Texture2D<float> gShadowCascade0;
[[vk::binding(11)]] Texture2D<float> gShadowCascade1;
[[vk::binding(12)]] Texture2D<float> gShadowCascade2;
[[vk::binding(13)]] Texture2D<float> gShadowCascade3;
[[vk::binding(14)]] SamplerState gLinearClampSampler;
[[vk::binding(15)]] Texture2D<uint> gVisibilityBuffer;
[[vk::binding(16)]] StructuredBuffer<VisibleCluster> gVisibleClusters;
[[vk::binding(17)]] StructuredBuffer<ClusterPageFixupEntry> gClusterPageFixups;
[[vk::binding(18)]] StructuredBuffer<PageResidencyEntry> gPageResidencyTable;

static const uint kOverviewColumns = 3;
static const uint kOverviewRows = 2;

// Lights per froxel that saturate the heat map.
static const float kHeatMapMaxLights = 8.0f;

// Blue -> cyan -> green -> yellow -> red over [0, 1].
float3 heatColor(float t)
{
    return saturate(float3(1.5f - abs(4.0f * t - 3.0f), 1.5f - abs(4.0f * t - 2.0f), 1.5f - abs(4.0f * t - 1.0f)));
}

float loadCascadeDepth(uint cascadeIndex, int2 coord)
{
    if (cascadeIndex == 0u)
    {
        return gShadowCascade0.Load(int3(coord, 0));
    }
    if (cascadeIndex == 1u)
    {
        return gShadowCascade1.Load(int3(coord, 0));
    }
    if (cascadeIndex == 2u)
    {
        return gShadowCascade2.Load(int3(coord, 0));
    }
    return gShadowCascade3.Load(int3(coord, 0));
}

float evaluateShadowVisibility(float3 worldPos, float3 N, float cameraDist)
{
    if (cameraDist >= uCascadeSplits.w || uShadowParams.x <= 0.0f)
    {
        return 1.0f;
    }

    uint cascadeIndex = 3u;
    if (cameraDist < uCascadeSplits.x)
    {
        cascadeIndex = 0u;
    }
    else if (cameraDist < uCascadeSplits.y)
    {
        cascadeIndex = 1u;
    }
    else if (cameraDist < uCascadeSplits.z)
    {
        cascadeIndex = 2u;
    }

    const float normalBias = uShadowParams.y * (1.0f + float(cascadeIndex) * 0.75f);
    const float4 lightClip = mul(uCascadeViewProj[cascadeIndex], float4(worldPos + N * normalBias, 1.0f));
    if (lightClip.w <= 0.00001f)
    {
        return 1.0f;
    }

    const float3 ndc = lightClip.xyz / lightClip.w;
    const float2 shadowUV = ndcToUV(ndc.xy);
    if (any(shadowUV <= 0.001f) || any(shadowUV >= 0.999f) || ndc.z <= 0.0f || ndc.z >= 1.0f)
    {
        return 1.0f;
    }

    const int mapSize = max(int(round(1.0f / max(uShadowParams.x, 0.0001f))), 1);
    const int2 centerTexel = clamp(int2(shadowUV * float(mapSize)), int2(0, 0), int2(mapSize - 1, mapSize - 1));
    const float compareDepth = ndc.z + uShadowParams.z;

    float lit = 0.0f;
    [unroll]
    for (int dy = -1; dy <= 1; ++dy)
    {
        [unroll]
        for (int dx = -1; dx <= 1; ++dx)
        {
            const int2 tap = clamp(centerTexel + int2(dx, dy), int2(0, 0), int2(mapSize - 1, mapSize - 1));
            const float shadowDepth = loadCascadeDepth(cascadeIndex, tap);
            lit += (compareDepth >= shadowDepth) ? 1.0f : 0.0f;
        }
    }
    const float visibility = lit * (1.0f / 9.0f);
    const float fadeStart = uCascadeSplits.w * 0.88f;
    const float fade = saturate((cameraDist - fadeStart) / max(uCascadeSplits.w - fadeStart, 0.001f));
    return lerp(visibility, 1.0f, fade);
}

// Display-space (sRGB) color of buffer `tile` at render-target pixel `pixel` and normalized `uv`.
float3 shadeTile(uint tile, uint2 pixel, float2 uv)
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
        if (depth <= 0.0f)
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
        const float depth = gSceneDepth.Load(location);
        if (depth <= 0.0f)
        {
            return dimmedLit;
        }
        const float3 worldPosition = reconstructWorldPosition(pixel, float2(uMode.zw), depth, uInvViewProj);
        const uint lightCount = gLightGridCells[computeLightGridCellIndexAtPixel(uLightGrid, pixel, worldPosition)].y;
        if (lightCount == 0u)
        {
            return dimmedLit;
        }
        return lerp(dimmedLit, heatColor(saturate(float(lightCount) / kHeatMapMaxLights)), 0.6f);
    }
    case 6u:
    {
        const float ao = gSSAO.Load(location);
        return ao.xxx;
    }
    case 7u:
    {
        const float2 vel = gVelocity.Load(location);
        // Amplify UV motion so sub-pixel and slow spinning motion reads clearly; blue encodes speed magnitude.
        const float2 scaled = abs(vel) * 48.0f;
        const float speed = saturate(length(vel) * 24.0f);
        return saturate(float3(scaled.x, scaled.y, speed * 0.35f));
    }
    case 8u:
    {
        const float3 bloom = gBloom.SampleLevel(gLinearClampSampler, saturate(uv), 0.0f).rgb;
        return encodeSRGB(tonemapACES(bloom * uParams.z));
    }
    case 9u:
    {
        const float depth = gSceneDepth.Load(location);
        if (depth <= 0.0f)
        {
            return float3(0.08f, 0.10f, 0.14f);
        }
        const float3 worldPosition = reconstructWorldPosition(pixel, float2(uMode.zw), depth, uInvViewProj);
        const float3 N = normalize(gGBufferB.Load(location).xyz * 2.0f - 1.0f);
        const float cameraDist = distance(worldPosition, uCameraPosition.xyz);
        const float shadow = evaluateShadowVisibility(worldPosition, N, cameraDist);
        return shadow.xxx;
    }
    case 10u:
    {
        const uint visId = gVisibilityBuffer.Load(location);
        if (!isVisBufferValid(visId))
        {
            return float3(0.05f, 0.06f, 0.09f);
        }
        const uint clusterSlot = unpackVisBufferClusterSlot(visId);
        const VisibleCluster vc = gVisibleClusters[clusterSlot];
        return visBufferHashColor(vc.instanceIndex * 2654435761u ^ vc.meshletIndex);
    }
    case 11u:
    {
        const uint visId = gVisibilityBuffer.Load(location);
        if (!isVisBufferValid(visId))
        {
            return float3(0.05f, 0.06f, 0.09f);
        }
        const uint clusterSlot = unpackVisBufferClusterSlot(visId);
        const uint triId = unpackVisBufferTriangleId(visId);
        const VisibleCluster vc = gVisibleClusters[clusterSlot];
        // Hash stable (instanceIndex, meshletIndex, triId) instead of per-frame atomic `clusterSlot`
        // so triangle colors stay temporally rock-solid across frames.
        const uint stableKey = ((vc.instanceIndex * 2654435761u) ^ (vc.meshletIndex * 40503u)) * 131u + triId + 1u;
        return visBufferHashColor(stableKey);
    }
    case 12u:
    {
        const uint visId = gVisibilityBuffer.Load(location);
        if (!isVisBufferValid(visId))
        {
            return float3(0.05f, 0.06f, 0.09f);
        }
        const uint clusterSlot = unpackVisBufferClusterSlot(visId);
        const VisibleCluster vc = gVisibleClusters[clusterSlot];
        const bool isSwRaster = (vc.flags & GP_VISIBLE_CLUSTER_FLAG_SW_RASTER) != 0u;
        const float3 baseColor = isSwRaster ? float3(0.92f, 0.15f, 0.85f) : float3(0.15f, 0.85f, 0.25f);
        const float shade = 0.80f + 0.20f * frac(float(vc.meshletIndex) * 0.61803399f);
        return baseColor * shade;
    }
    case 13u:
    {
        const uint visId = gVisibilityBuffer.Load(location);
        if (!isVisBufferValid(visId))
        {
            return float3(0.05f, 0.06f, 0.09f);
        }
        const uint clusterSlot = unpackVisBufferClusterSlot(visId);
        const VisibleCluster vc = gVisibleClusters[clusterSlot];
        const uint lod = (vc.flags >> GP_VISIBLE_CLUSTER_LOD_SHIFT) & GP_VISIBLE_CLUSTER_LOD_MASK;
        float3 baseColor = float3(0.95f, 0.22f, 0.18f);   // LOD 3+: Red
        if (lod == 0u)
        {
            baseColor = float3(0.18f, 0.86f, 0.34f);      // LOD 0: Emerald green
        }
        else if (lod == 1u)
        {
            baseColor = float3(0.15f, 0.78f, 0.95f);      // LOD 1: Cyan
        }
        else if (lod == 2u)
        {
            baseColor = float3(0.98f, 0.82f, 0.16f);      // LOD 2: Gold / yellow
        }
        const float shade = 0.78f + 0.22f * frac(float(vc.meshletIndex) * 0.61803399f);
        return baseColor * shade;
    }
    case 14u:
    {
        // NG-501: Overdraw / local micropolygon density heat map from 3x3 neighborhood visibility transitions.
        const uint centerVisId = gVisibilityBuffer.Load(location);
        if (!isVisBufferValid(centerVisId))
        {
            return float3(0.02f, 0.02f, 0.04f);
        }
        const uint centerSlot = unpackVisBufferClusterSlot(centerVisId);
        const VisibleCluster centerVc = gVisibleClusters[centerSlot];
        float density = ((centerVc.flags & GP_VISIBLE_CLUSTER_FLAG_SW_RASTER) != 0u) ? 2.5f : 1.0f;
        const int2 maxCoord = int2(uMode.zw) - int2(1, 1);
        [unroll]
        for (int dy = -1; dy <= 1; ++dy)
        {
            [unroll]
            for (int dx = -1; dx <= 1; ++dx)
            {
                if (dx == 0 && dy == 0)
                {
                    continue;
                }
                const int2 tap = clamp(int2(pixel) + int2(dx, dy), int2(0, 0), maxCoord);
                const uint tapVis = gVisibilityBuffer.Load(int3(tap, 0));
                if (tapVis != centerVisId)
                {
                    density += isVisBufferValid(tapVis) ? 0.75f : 0.25f;
                }
            }
        }
        return heatColor(saturate((density - 1.0f) / 7.5f));
    }
    case 15u:
    {
        // NG-501: DAG `ClusterGroup` ID hash color (sibling clusters sharing a cut boundary share one color).
        const uint visId = gVisibilityBuffer.Load(location);
        if (!isVisBufferValid(visId))
        {
            return float3(0.05f, 0.06f, 0.09f);
        }
        const uint clusterSlot = unpackVisBufferClusterSlot(visId);
        const VisibleCluster vc = gVisibleClusters[clusterSlot];
        const ClusterPageFixupEntry fixup = gClusterPageFixups[vc.meshletIndex];
        const uint groupKey =
            (fixup.pageIndex != GP_CLUSTER_PAGE_INVALID_INDEX) ? fixup.groupIndex : (vc.meshletIndex >> 2u);
        return visBufferHashColor((vc.instanceIndex * 2654435761u) ^ (groupKey * 40503u + 17u));
    }
    case 16u:
    {
        // NG-501: `GeometryPagePool` residency & physical slot visualization.
        const uint visId = gVisibilityBuffer.Load(location);
        if (!isVisBufferValid(visId))
        {
            return float3(0.05f, 0.06f, 0.09f);
        }
        const uint clusterSlot = unpackVisBufferClusterSlot(visId);
        const VisibleCluster vc = gVisibleClusters[clusterSlot];
        const ClusterPageFixupEntry fixup = gClusterPageFixups[vc.meshletIndex];
        if (fixup.pageIndex == GP_CLUSTER_PAGE_INVALID_INDEX)
        {
            return float3(0.32f, 0.42f, 0.56f);   // Unpaged legacy GeometryPool mesh
        }
        const PageResidencyEntry res = gPageResidencyTable[fixup.pageIndex];
        if ((res.flags & GP_PAGE_RESIDENCY_FLAG_PINNED) != 0u)
        {
            return float3(0.16f, 0.85f, 0.36f);   // Always-resident pinned Root Page 0 (emerald)
        }
        if ((res.flags & GP_PAGE_RESIDENCY_FLAG_RESIDENT) != 0u)
        {
            const float3 slotTint = visBufferHashColor(res.physicalSlot * 747796405u + 2891336453u);
            return lerp(float3(0.12f, 0.78f, 0.94f), slotTint, 0.55f);   // Resident streaming physical slot
        }
        if ((res.flags & GP_PAGE_RESIDENCY_FLAG_PENDING_UPLOAD) != 0u)
        {
            return float3(0.98f, 0.72f, 0.14f);   // Async upload in flight (amber)
        }
        return float3(0.95f, 0.16f, 0.65f);       // Non-resident fallback (magenta)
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
    display = shadeTile(tile, pixel, uv);
    return float4(uParams.w > 0.5f ? display : decodeSRGB(display), 1.0f);
}
