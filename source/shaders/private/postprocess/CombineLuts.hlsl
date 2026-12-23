// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Bakes color grading and the tone curve into one 32 x 32 x 32 table (async compute). Runs only when a setting changes.
// Input: exposed scene color. Output: light on the display, 1 is paper white; above 1 only on an HDR display.
//
// The default tone curve is the fitted ACES reference and output transform of Stephen Hill; the neutral one leaves
// colors as they are and only rolls off highlights, so a picture can be compared with a photo or another renderer. On an
// HDR display its shoulder is opened up by the exact inverse of an extended Reinhard display map, so mapping the HDR picture back to paper white
// gives the SDR picture: both displays show one grade.

#include "/Engine/Shaders/private/deferred/DeferredCommon.hlsli"
#include "/Engine/Shaders/private/postprocess/ColorLutCommon.hlsli"

float4 uWhiteBalance;   // rgb: gain per cone response, w: saturation.
float4 uGrade;          // x: contrast around middle gray, y: gain, z: gamma, w: peak of the display / paper white.
float4 uCurve;          // x: 1 for the neutral tone curve, 0 for the filmic one, yzw: unused.

[[vk::binding(1)]] [[vk::image_format("rgba16f")]] RWTexture3D<float4> gOutLut;

static const float kMiddleGray = 0.18f;

// The fit was made for a brighter input; this puts middle gray back near where it was.
static const float kAcesExposure = 1.0f / 0.6f;

// Rec. 709 to the ACES rendering primaries with the reference saturation, and back.
static const float3x3 kAcesInput = float3x3(
    0.59719f, 0.35458f, 0.04823f,
    0.07600f, 0.90834f, 0.01566f,
    0.02840f, 0.13383f, 0.83777f
);
static const float3x3 kAcesOutput = float3x3(
     1.60475f, -0.53108f, -0.07367f,
    -0.10208f,  1.10813f, -0.00605f,
    -0.00327f, -0.07276f,  1.07602f
);

// Linear Rec. 709 to cone responses, where changing the light source is a gain per channel, and back.
static const float3x3 kRec709ToCones = float3x3(
    0.390405f,  0.549941f, 0.00892632f,
    0.0708416f, 0.963172f, 0.00135775f,
    0.0231082f, 0.128021f, 0.936245f
);
static const float3x3 kConesToRec709 = float3x3(
     2.85847f,   -1.62879f,  -0.0248910f,
    -0.210182f,   1.15820f,   0.000324281f,
    -0.0418120f, -0.118169f,  1.06867f
);

float3 applyAces(float3 color)
{
    const float3 v = mul(kAcesInput, color * kAcesExposure);
    const float3 a = v * (v + 0.0245786f) - 0.000090537f;
    const float3 b = v * (0.983729f * v + 0.4329510f) + 0.238081f;
    return saturate(mul(kAcesOutput, a / b));
}

// The neutral curve shows light up to this share of paper white unchanged.
static const float kNeutralShoulderStart = 0.8f;

/// Neutral tone curve: rolls the brightest channel off toward 1 and scales the others with it, which keeps the hue;
/// far above white the color fades to white, as film and eyes show it.
float3 applyNeutral(float3 color)
{
    const float peak = max(color.r, max(color.g, color.b));
    if (peak <= kNeutralShoulderStart)
    {
        return color;
    }
    const float range = 1.0f - kNeutralShoulderStart;
    const float excess = peak - kNeutralShoulderStart;
    const float mappedPeak = 1.0f - range * range / (excess + range);
    const float fade = 1.0f - rcp(0.15f * (peak - mappedPeak) + 1.0f);
    return lerp(color * (mappedPeak / peak), mappedPeak.xxx, fade);
}

// Light below this share of paper white is the same on every display.
static const float kShoulderStart = 0.5f;

/// Inverse of `r = t (1 + t / T^2) / (1 + t)`, with `t` and `r` measured from the start of the shoulder and `T` the peak.
/// With a peak of 1 it changes nothing.
float3 expandToPeak(float3 displayLight, float peak)
{
    const float top = (max(peak, 1.0f) - kShoulderStart) / (1.0f - kShoulderStart);
    const float topSquared = top * top;
    const float3 r = saturate((displayLight - kShoulderStart) / (1.0f - kShoulderStart));
    const float3 t = 0.5f * topSquared * (sqrt((1.0f - r) * (1.0f - r) + 4.0f * r / topSquared) - (1.0f - r));
    return min(displayLight, kShoulderStart) + t * (1.0f - kShoulderStart);
}

[numthreads(4, 4, 4)]
void mainCS(uint3 entry : SV_DispatchThreadID)
{
    float3 color = decodeColorLutInput(float3(entry) / float(GP_COLOR_LUT_SIZE - 1));
    color = max(mul(kConesToRec709, mul(kRec709ToCones, color) * uWhiteBalance.rgb), 0.0f);
    color = max(lerp(computeLuminance(color).xxx, color, uWhiteBalance.w), 0.0f);
    color = kMiddleGray * pow(color / kMiddleGray, uGrade.x) * uGrade.y;
    const float3 sdr = pow((uCurve.x > 0.5f) ? applyNeutral(color) : applyAces(color), 1.0f / uGrade.z);
    gOutLut[entry] = float4(encodeColorLutOutput(expandToPeak(sdr, uGrade.w)), 1.0f);
}
