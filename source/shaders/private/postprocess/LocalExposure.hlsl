// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Local exposure (async compute): builds the bilateral grid `Tonemap.hlsl` reads to find how bright the surroundings of a
// pixel are (`LocalExposureCommon.hlsli`).
//   buildGridCS  one group per 64 x 64 tile, reading every other pixel.
//   blurGridCS   3 x 3 x 3 tent, so neighboring tiles blend without steps.

#include "/Engine/Shaders/private/deferred/DeferredCommon.hlsli"
#include "/Engine/Shaders/private/postprocess/LocalExposureCommon.hlsli"

uint4 uSize;     // xy: scene color size (build) or grid tiles (blur), zw: unused.
float4 uScale;   // x: stored scene color to exposed color, as last read back (build).

#if defined(GP_LOCAL_EXPOSURE_BLUR)

[[vk::binding(1)]] Texture3D<float2> gGridIn;
[[vk::binding(2)]] [[vk::image_format("rg16f")]] RWTexture3D<float2> gGridOut;

[numthreads(4, 4, 4)]
void blurGridCS(uint3 cell : SV_DispatchThreadID)
{
    const int3 last = int3(uSize.xy, GP_LOCAL_EXPOSURE_SLICE_COUNT) - 1;
    if (any(int3(cell) > last))
    {
        return;
    }
    float2 sum = float2(0.0f, 0.0f);
    for (int z = -1; z <= 1; ++z)
    {
        for (int y = -1; y <= 1; ++y)
        {
            for (int x = -1; x <= 1; ++x)
            {
                const int3 offset = int3(x, y, z);
                const float weight = float((2 - abs(x)) * (2 - abs(y)) * (2 - abs(z))) / 64.0f;
                sum += gGridIn.Load(int4(clamp(int3(cell) + offset, int3(0, 0, 0), last), 0)) * weight;
            }
        }
    }
    gGridOut[cell] = sum;
}

#else

[[vk::binding(1)]] Texture2D<float4> gSceneColor;
[[vk::binding(2)]] [[vk::image_format("rg16f")]] RWTexture3D<float2> gGridOut;

static const float kFixedPoint = 256.0f;

groupshared uint gs_logSum[GP_LOCAL_EXPOSURE_SLICE_COUNT];
groupshared uint gs_count[GP_LOCAL_EXPOSURE_SLICE_COUNT];

[numthreads(16, 16, 1)]
void buildGridCS(uint3 groupId : SV_GroupID, uint3 threadId : SV_GroupThreadID, uint threadIndex : SV_GroupIndex)
{
    if (threadIndex < GP_LOCAL_EXPOSURE_SLICE_COUNT)
    {
        gs_logSum[threadIndex] = 0u;
        gs_count[threadIndex] = 0u;
    }
    GroupMemoryBarrierWithGroupSync();

    for (uint i = 0u; i < 4u; ++i)
    {
        const uint2 pixel = groupId.xy * GP_LOCAL_EXPOSURE_TILE_SIZE + threadId.xy * 4u + uint2(i & 1u, i >> 1u) * 2u;
        if (all(pixel < uSize.xy))
        {
            const float luminance = computeLuminance(gSceneColor.Load(int3(pixel, 0)).rgb) * uScale.x;
            const float logLuminance =
                clamp(log2(max(luminance, 1e-8f)), kLocalExposureMinLog2, kLocalExposureMinLog2 + kLocalExposureLog2Range);
            const uint slice = uint(getLocalExposureSlice(logLuminance) + 0.5f);
            InterlockedAdd(gs_logSum[slice], uint((logLuminance - kLocalExposureMinLog2) * kFixedPoint + 0.5f));
            InterlockedAdd(gs_count[slice], 1u);
        }
    }
    GroupMemoryBarrierWithGroupSync();

    if (threadIndex < GP_LOCAL_EXPOSURE_SLICE_COUNT)
    {
        // 1024 samples a tile: scaled so that a weight stays in the range of 16-bit floats.
        const float count = float(gs_count[threadIndex]);
        const float logSum = float(gs_logSum[threadIndex]) / kFixedPoint + count * kLocalExposureMinLog2;
        gGridOut[uint3(groupId.xy, threadIndex)] = float2(logSum, count) / 1024.0f;
    }
}

#endif
