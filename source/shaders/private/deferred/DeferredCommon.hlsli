// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Shared constants and helpers of the deferred pipeline. The constants mirror `DeferredRenderer.cpp` one-to-one.
// `kPi`, the NDC <-> UV convention and `GP_SHADOW_CASCADE_COUNT` come from the `rendercore` headers below, so every
// pass that includes this file keeps them.

#pragma once

#include "/Engine/RenderCore/lighting/ShadowSampling.hlsli"
#include "/Engine/RenderCore/math/MathConstants.hlsli"
#include "/Engine/RenderCore/scene/ScreenSpace.hlsli"

// Thread-group edge (pixels) of the full-screen lighting dispatches and the luminance histogram tiles.
#define GP_SCREEN_TILE_SIZE 16

// Log2-luminance histogram bins used by auto-exposure.
#define GP_HISTOGRAM_BIN_COUNT 256

// Maximum opaque draws handled by the GPU indirect culling pass (main view + 4 shadow cascades).
#define GP_MAX_CULLED_DRAWS 256

// Largest finite value of a 16-bit float target.
static const float kMaxHalfFloat = 65504.0f;

// Traced GI light is stored in half floats at this scale. A sun highlight on metal reaches millions of nits, and unscaled
// it was cut to `kMaxHalfFloat`: reflections of the sun lost most of their light.
static const float kGiStorageScale = 1.0f / 64.0f;

// Scene color is stored multiplied by the frame's pre-exposure, so noon and night both sit in the middle of the 16-bit
// float range. Whoever reads it divides by the same factor (`DeferredViewData::preExposure`).
float3 applyPreExposure(float3 radiance, float preExposure)
{
    return min(radiance * preExposure, kMaxHalfFloat);
}

// Rec. 709 linear RGB relative luminance.
float computeLuminance(float3 color)
{
    return dot(color, float3(0.2126f, 0.7152f, 0.0722f));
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
