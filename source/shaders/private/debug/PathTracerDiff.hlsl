// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// P6.1 Image-Difference-vs-Path-Tracer Debug View.
// Computes per-pixel RGB difference heatmap against a path-traced reference and accumulates
// fixed-point MAE / RMSE / max-error metrics into `gDiffMetrics`.

uint4 uImageDims;           // xy = width/height, z = mode (0=heatmap, 1=absRGB)
float4 uScaleAndTolerance;  // x = errorGain, y = tolerance

[[vk::binding(1)]] Texture2D<float4> gCandidateImage;
[[vk::binding(2)]] Texture2D<float4> gReferenceImage;
[[vk::binding(3)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> gDiffOut;
[[vk::binding(4)]] RWStructuredBuffer<uint> gDiffMetrics;

float3 errorHeatmap(float t)
{
    return saturate(float3(1.5f - abs(4.0f * t - 3.0f), 1.5f - abs(4.0f * t - 2.0f), 1.5f - abs(4.0f * t - 1.0f)));
}

[numthreads(8, 8, 1)]
void mainCS(uint3 dispatchId : SV_DispatchThreadID)
{
    const uint2 pixel = dispatchId.xy;
    if (pixel.x >= uImageDims.x || pixel.y >= uImageDims.y)
    {
        return;
    }

    const float3 cand = max(gCandidateImage.Load(int3(pixel, 0)).rgb, 0.0f);
    const float3 refCol = max(gReferenceImage.Load(int3(pixel, 0)).rgb, 0.0f);
    const float3 absDiff = abs(cand - refCol);

    const float l1Err = (absDiff.r + absDiff.g + absDiff.b) / 3.0f;
    const float sqErr = dot(absDiff, absDiff) / 3.0f;
    const float maxChan = max(absDiff.r, max(absDiff.g, absDiff.b));

    const uint absFixed = uint(min(l1Err * 1024.0f + 0.5f, 65535.0f));
    const uint sqFixed = uint(min(sqErr * 1024.0f + 0.5f, 65535.0f));
    const uint maxFixed = uint(min(maxChan * 65535.0f + 0.5f, 4294967295.0f));

    InterlockedAdd(gDiffMetrics[0], absFixed);
    InterlockedAdd(gDiffMetrics[1], sqFixed);
    InterlockedMax(gDiffMetrics[2], maxFixed);
    InterlockedAdd(gDiffMetrics[3], 1u);

    float3 outColor = absDiff * uScaleAndTolerance.x;
    if (uImageDims.z == 0u)
    {
        const float normErr = saturate((l1Err * uScaleAndTolerance.x) / max(uScaleAndTolerance.y * 4.0f, 1e-4f));
        outColor = errorHeatmap(normErr);
    }
    gDiffOut[pixel] = float4(outColor, 1.0f);
}
