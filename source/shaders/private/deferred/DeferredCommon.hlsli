// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Shared constants and helpers of the deferred pipeline. The constants mirror `DeferredRenderer.cpp` one-to-one.

#pragma once

// Screen tile edge (pixels) of the light grid; also the thread-group edge of the cull and lighting dispatches.
#define GP_LIGHT_TILE_SIZE 16

// `UInt32` slots per tile in the light grid: slot 0 holds the count, the rest hold light indices.
#define GP_MAX_LIGHTS_PER_TILE 64

// Point lights the host can upload per frame (they ride in `$Globals`, no buffer upload needed).
#define GP_MAX_SCENE_LIGHTS 32

// Directional shadow cascades rendered per frame.
#define GP_SHADOW_CASCADE_COUNT 4

// Log2-luminance histogram bins used by auto-exposure.
#define GP_HISTOGRAM_BIN_COUNT 256

// Maximum opaque draws handled by the GPU indirect culling pass (main view + 4 shadow cascades).
#define GP_MAX_CULLED_DRAWS 256

static const float kPi = 3.14159265f;

// Rec. 709 linear RGB relative luminance.
float computeLuminance(float3 color)
{
    return dot(color, float3(0.2126f, 0.7152f, 0.0722f));
}

// Encodes a unit direction onto [0, 1]^2 using equal-area octahedral mapping.
float2 octahedralEncode(float3 n)
{
    const float invL1 = 1.0f / max(abs(n.x) + abs(n.y) + abs(n.z), 0.00001f);
    float2 p = n.xz * invL1;
    if (n.y < 0.0f)
    {
        const float2 signNotZero = float2(p.x >= 0.0f ? 1.0f : -1.0f, p.y >= 0.0f ? 1.0f : -1.0f);
        p = (1.0f - abs(p.yx)) * signNotZero;
    }
    return p * 0.5f + 0.5f;
}

// Decodes an octahedral UV in [0, 1]^2 back to a unit world direction.
float3 octahedralDecode(float2 uv)
{
    const float2 f = uv * 2.0f - 1.0f;
    float3 n = float3(f.x, 1.0f - abs(f.x) - abs(f.y), f.y);
    if (n.y < 0.0f)
    {
        const float2 signNotZero = float2(n.x >= 0.0f ? 1.0f : -1.0f, n.z >= 0.0f ? 1.0f : -1.0f);
        n.xz = (1.0f - abs(n.zx)) * signNotZero;
    }
    return normalize(n);
}

// Maps a local octahedral UV in [0, 1]^2 into one quadrant of the 2x2 SkyIBL atlas, inset by half a texel to prevent
// bilinear bleeding across quadrant boundaries.
float2 getIBLAtlasUV(float2 octUV, uint quadrant, float quadrantTexels)
{
    const float2 qOrigin = float2(float(quadrant & 1u), float(quadrant >> 1u)) * 0.5f;
    const float pad = 0.5f / quadrantTexels;
    const float2 clamped = lerp(pad, 1.0f - pad, saturate(octUV));
    return qOrigin + clamped * 0.5f;
}

// Converts top-left framebuffer UV [0, 1]^2 to clip/NDC [-1, 1]^2 matching Vulkan's negated-height viewport
// (`VulkanPendingGfxState`: ndc.y = +1 maps to top row uv.y = 0, ndc.y = -1 maps to bottom row uv.y = 1).
float2 uvToNDC(float2 uv)
{
    return float2(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f);
}

// Converts clip/NDC [-1, 1]^2 to top-left framebuffer UV [0, 1]^2 (inverse of `uvToNDC`).
float2 ndcToUV(float2 ndc)
{
    return float2(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f);
}

// Rebuilds a world position from a pixel center and its Reverse-Z hardware depth (`1.0` near, `0.0` far). Matches the
// flipped-Y Vulkan viewport used by the rasterizer (`uv.y = 0` at `ndc.y = +1`, depth in `[0, 1]`).
float3 reconstructWorldPosition(uint2 pixel, float2 targetSize, float depth, float4x4 invViewProj)
{
    const float2 ndc = uvToNDC((float2(pixel) + 0.5f) / targetSize);
    const float4 world = mul(invViewProj, float4(ndc, depth, 1.0f));
    return world.xyz / world.w;
}

// Same as above for an arbitrary framebuffer-space point (tile corners), not just pixel centers.
float3 reconstructWorldPositionAt(float2 framebufferPos, float2 targetSize, float depth, float4x4 invViewProj)
{
    const float2 ndc = uvToNDC(framebufferPos / targetSize);
    const float4 world = mul(invViewProj, float4(ndc, depth, 1.0f));
    return world.xyz / world.w;
}

// Linearizes a finite Reverse-Z hardware depth (`1.0` near, `0.0` far) to positive view-space distance in `[nearPlane,
// farPlane]`.
float linearizeReverseZDepth(float depth, float nearPlane, float farPlane)
{
    return (nearPlane * farPlane) / max(nearPlane + depth * (farPlane - nearPlane), 1e-6f);
}

// Smooth inverse-square falloff that reaches exactly zero at `radius`, so culling by radius never pops.
float computeDistanceAttenuation(float distanceSquared, float radius)
{
    const float ratio = distanceSquared / (radius * radius);
    const float window = saturate(1.0f - ratio * ratio);
    return (window * window) / max(distanceSquared, 0.0001f);
}

// Fitted ACES filmic curve: soft shoulder, slight toe, saturated highlights desaturate gracefully.
float3 tonemapACES(float3 x)
{
    return saturate((x * (2.51f * x + 0.03f)) / (x * (2.43f * x + 0.59f) + 0.14f));
}

// Linear -> sRGB transfer function (for UNorm targets that do not encode on store).
float3 encodeSRGB(float3 linearColor)
{
    const float3 low = linearColor * 12.92f;
    const float3 high = 1.055f * pow(linearColor, 1.0f / 2.4f) - 0.055f;
    return lerp(high, low, step(linearColor, 0.0031308f));
}

// sRGB -> linear transfer function (inverse of `encodeSRGB`).
float3 decodeSRGB(float3 srgbColor)
{
    const float3 low = srgbColor / 12.92f;
    const float3 high = pow((srgbColor + 0.055f) / 1.055f, 2.4f);
    return lerp(high, low, step(srgbColor, 0.04045f));
}
