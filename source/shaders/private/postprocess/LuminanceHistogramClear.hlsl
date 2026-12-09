// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Zeroes the 256-bin luminance histogram on the async compute queue (contiguous binding 0, zero transfer-stage hazards).

#include "/Engine/Shaders/private/deferred/DeferredCommon.hlsli"

[[vk::binding(0)]] RWStructuredBuffer<uint> gHistogram;

[numthreads(GP_HISTOGRAM_BIN_COUNT, 1, 1)]
void mainCS(uint3 dispatchId : SV_DispatchThreadID)
{
    if (dispatchId.x < GP_HISTOGRAM_BIN_COUNT)
    {
        gHistogram[dispatchId.x] = 0u;
    }
}
