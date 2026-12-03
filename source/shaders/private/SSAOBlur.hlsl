// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Depth-aware 5x5 bilateral blur for SSAO (async compute). Smooths high-frequency IGN noise while preserving crisp
// silhouette discontinuities.

float4 uParams;   // x: target width, y: target height, z: depth sensitivity, w: unused.

[[vk::binding(1)]] Texture2D<float> gSSAORaw;
[[vk::binding(2)]] Texture2D<float> gSceneDepth;
[[vk::binding(3)]] [[vk::image_format("r8")]] RWTexture2D<unorm float> gSSAOBlurred;

[numthreads(8, 8, 1)]
void mainCS(uint3 dispatchId : SV_DispatchThreadID)
{
    const int2 pixel = int2(dispatchId.xy);
    const int2 targetSize = int2(uParams.xy);
    if (any(pixel >= targetSize))
    {
        return;
    }

    const float centerDepth = gSceneDepth.Load(int3(pixel, 0));
    if (centerDepth >= 1.0f)
    {
        gSSAOBlurred[pixel] = 1.0f;
        return;
    }

    float weightedSum = 0.0f;
    float weightTotal = 0.0f;
    const float depthScale = max(uParams.z, 1.0f);

    for (int dy = -2; dy <= 2; ++dy)
    {
        for (int dx = -2; dx <= 2; ++dx)
        {
            const int2 samplePixel = clamp(pixel + int2(dx, dy), int2(0, 0), targetSize - 1);
            const float sampleDepth = gSceneDepth.Load(int3(samplePixel, 0));
            const float sampleAO = gSSAORaw.Load(int3(samplePixel, 0));

            const float spatialWeight = exp(-0.18f * float(dx * dx + dy * dy));
            const float depthDelta = abs(sampleDepth - centerDepth) * depthScale;
            const float depthWeight = exp(-depthDelta * depthDelta);
            const float weight = spatialWeight * depthWeight;

            weightedSum += sampleAO * weight;
            weightTotal += weight;
        }
    }

    gSSAOBlurred[pixel] = (weightTotal > 0.0001f) ? (weightedSum / weightTotal) : 1.0f;
}
