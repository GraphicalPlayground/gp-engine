// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Tonemap: blends the lens bloom in, applies the exposure the eye adapted to and the local exposure around the pixel, looks
// the color up in the graded tone curve (`CombineLuts.hlsl`), and encodes it for the display.

#include "/Engine/Shaders/private/deferred/DeferredCommon.hlsli"
#include "/Engine/Shaders/private/postprocess/ColorLutCommon.hlsli"
#include "/Engine/Shaders/private/postprocess/LocalExposureCommon.hlsli"

float4 uParams;          // xy: source pixels per target pixel, z: nits of paper white, w: `kEncode*`.
float4 uPostParams;      // x: share of bloom in the image, y: stored to exposed color, last read back, z: inv output width, w: inv output height.
float4 uLocalExposure;   // x: contrast kept above middle gray, y: below it (1: off), zw: grid tiles per screen axis.

[[vk::binding(1)]] Texture2D<float4> gSceneColorHDR;
[[vk::binding(2)]] Texture2D<float4> gBloom;
[[vk::binding(3)]] SamplerState gLinearClampSampler;
[[vk::binding(4)]] StructuredBuffer<float> gExposure;   // `ExposureData` of `CameraExposure.hpp`.
[[vk::binding(5)]] Texture3D<float2> gLocalExposureGrid;
[[vk::binding(6)]] Texture3D<float4> gColorLut;

static const uint kEncodeNone = 0u;    // The target encodes sRGB on store.
static const uint kEncodeSrgb = 1u;
static const uint kEncodePq = 2u;      // BT.2020 primaries, SMPTE ST 2084.
static const uint kEncodeScRgb = 3u;   // Linear, 1 is 80 nits.

/// Multiplier that pulls the surroundings of the pixel toward middle gray and leaves the detail in them alone.
float computeLocalExposure(float3 storedColor, float exposure, float2 uv)
{
    if (uLocalExposure.x >= 1.0f && uLocalExposure.y >= 1.0f)
    {
        return 1.0f;
    }
    const float logLuminance = log2(max(computeLuminance(storedColor) * uPostParams.y, 1e-8f));
    const float slice = (getLocalExposureSlice(logLuminance) + 0.5f) / float(GP_LOCAL_EXPOSURE_SLICE_COUNT);
    const float2 cell = gLocalExposureGrid.SampleLevel(gLinearClampSampler, float3(uv * uLocalExposure.zw, slice), 0.0f);
    const float base = (cell.y > 1e-5f) ? cell.x / cell.y : logLuminance;
    const float fromGray = base + log2(max(exposure, 1e-8f) / (uPostParams.y * 0.18f));
    const float kept = (fromGray > 0.0f) ? uLocalExposure.x : uLocalExposure.y;
    return exp2(fromGray * (kept - 1.0f));
}

float3 encodePq(float3 nits)
{
    const float3 y = pow(saturate(nits / 10000.0f), 0.1593017578125f);
    return pow((0.8359375f + 18.8515625f * y) / (1.0f + 18.6875f * y), 78.84375f);
}

float3 encodeForDisplay(float3 displayLight)
{
    static const float3x3 kRec709ToRec2020 = float3x3(
        0.6274040f, 0.3292820f, 0.0433136f,
        0.0690970f, 0.9195400f, 0.0113612f,
        0.0163916f, 0.0880132f, 0.8955950f
    );
    switch (uint(uParams.w))
    {
        case kEncodeSrgb:
            return encodeSRGB(displayLight);
        case kEncodePq:
            return encodePq(mul(kRec709ToRec2020, displayLight) * uParams.z);
        case kEncodeScRgb:
            return displayLight * uParams.z / 80.0f;
        default:
            return displayLight;
    }
}

float4 mainVS(uint vertexId : SV_VertexID) : SV_Position
{
    // (0,0) (2,0) (0,2) in UV space: one triangle covering the whole viewport, no diagonal seam.
    const float2 uv = float2((vertexId << 1) & 2, vertexId & 2);
    return float4(uv * 2.0f - 1.0f, 0.0f, 1.0f);
}

float4 mainPS(float4 position : SV_Position) : SV_Target0
{
    const int2 sourcePixel = int2(position.xy * uParams.xy);
    const float2 uv = position.xy * uPostParams.zw;

    float3 hdr = gSceneColorHDR.Load(int3(sourcePixel, 0)).rgb;
    if (uPostParams.x > 0.0f)
    {
        hdr = lerp(hdr, gBloom.SampleLevel(gLinearClampSampler, uv, 0.0f).rgb, uPostParams.x);
    }

    // Scene color already carries the pre-exposure: only what the eye adapted since is left to apply.
    const float exposure = gExposure[1] * gExposure[3];
    const float3 exposed = hdr * exposure * computeLocalExposure(hdr, exposure, uv);
    const float3 coordinate =
        (encodeColorLutInput(exposed) * float(GP_COLOR_LUT_SIZE - 1) + 0.5f) / float(GP_COLOR_LUT_SIZE);
    const float3 displayLight = decodeColorLutOutput(gColorLut.SampleLevel(gLinearClampSampler, coordinate, 0.0f).rgb);
    return float4(encodeForDisplay(displayLight), 1.0f);
}
