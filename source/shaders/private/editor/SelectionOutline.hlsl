// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Editor selection outline, two fullscreen passes with the Tonemap vertex stage (fullscreen triangle):
//
// 1. `resolvePS` (`SelectionMaskResolve`, render resolution): a pixel is selected when the Visibility Buffer's cluster
//    there was drawn from one of the selected instance's GPU draw slots. That binary mask inherits TAA's sub-pixel
//    camera jitter, so its silhouette steps by a pixel every frame. The pass resolves it temporally, exactly as TAA does
//    color: reproject last frame's mask with the velocity buffer, clamp it to the current 3x3 neighborhood (no ghosts
//    where the selection left), and blend. Edge pixels converge to their coverage, which no longer flickers.
// 2. `mainPS` (`SelectionOutline`, over the final display-referred image): every pixel whose resolved mask is below
//    one half, within `kRadius` of a pixel above it, becomes the outline.

#include "/Engine/Shaders/private/visbuffer/VisibilityBuffer.hlsli"

struct VisibleCluster
{
    uint instanceIndex;   // GPU draw slot (one per mesh section).
    uint meshletIndex;
    uint materialIndex;
    uint flags;
};

float4 uColor;      // Outline color, already in the target's encoding (`mainPS`).
float4 uParams;     // xy: render pixels per target pixel, z: 1 if the history is valid, w: history blend factor.
uint4 uSelection;   // x: first draw slot of the selection, y: draw slot count, zw: render size (pixels).

// Bindings stay dense per entry point (the RHI layout has no holes): both share 0-2, only `resolvePS` uses 3-5.
[[vk::binding(1)]] Texture2D<float> gSelectionMask;   // `resolvePS`: last frame's mask; `mainPS`: this frame's.
[[vk::binding(2)]] SamplerState gLinearClampSampler;
[[vk::binding(3)]] Texture2D<uint> gVisibilityBuffer;
[[vk::binding(4)]] StructuredBuffer<VisibleCluster> gVisibleClusters;
[[vk::binding(5)]] Texture2D<float2> gVelocity;

// Outline thickness in render pixels.
static const int kRadius = 2;

float isSelected(int2 pixel)
{
    if (any(pixel < 0) || any(pixel >= int2(uSelection.zw)))
    {
        return 0.0f;
    }
    const uint visId = gVisibilityBuffer.Load(int3(pixel, 0));
    if (!isVisBufferValid(visId))
    {
        return 0.0f;
    }
    const uint drawSlot = gVisibleClusters[unpackVisBufferClusterSlot(visId)].instanceIndex;
    // Unsigned wrap-around also rejects slots below the range.
    return ((drawSlot - uSelection.x) < uSelection.y) ? 1.0f : 0.0f;
}

float4 resolvePS(float4 position : SV_Position) : SV_Target0
{
    const int2 pixel = int2(position.xy);
    const float current = isSelected(pixel);
    if (uParams.z < 0.5f)
    {
        return float4(current, 0.0f, 0.0f, 1.0f);
    }

    float neighborhoodMin = current;
    float neighborhoodMax = current;
    for (int y = -1; y <= 1; ++y)
    {
        for (int x = -1; x <= 1; ++x)
        {
            const float neighbor = isSelected(pixel + int2(x, y));
            neighborhoodMin = min(neighborhoodMin, neighbor);
            neighborhoodMax = max(neighborhoodMax, neighbor);
        }
    }

    const float2 uv = position.xy / float2(uSelection.zw);
    const float2 historyUV = uv - gVelocity.Load(int3(pixel, 0));
    if (any(historyUV < 0.0f) || any(historyUV > 1.0f))
    {
        return float4(current, 0.0f, 0.0f, 1.0f);
    }
    const float history = clamp(
        gSelectionMask.SampleLevel(gLinearClampSampler, historyUV, 0.0f), neighborhoodMin, neighborhoodMax
    );
    return float4(lerp(history, current, uParams.w), 0.0f, 0.0f, 1.0f);
}

float sampleMask(float2 renderPosition)
{
    return gSelectionMask.SampleLevel(gLinearClampSampler, renderPosition / float2(uSelection.zw), 0.0f);
}

float4 mainPS(float4 position : SV_Position) : SV_Target0
{
    const float2 center = position.xy * uParams.xy;
    // The outline sits outside the silhouette, so the selected surface itself stays untouched.
    if (sampleMask(center) < 0.5f)
    {
        for (int y = -kRadius; y <= kRadius; ++y)
        {
            for (int x = -kRadius; x <= kRadius; ++x)
            {
                if (x * x + y * y <= kRadius * kRadius && sampleMask(center + float2(x, y)) >= 0.5f)
                {
                    return uColor;
                }
            }
        }
    }
    discard;
    return uColor;
}
