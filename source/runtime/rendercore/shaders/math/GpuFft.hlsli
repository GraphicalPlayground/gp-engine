// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Fourier transform of one line of up to 1024 texels in shared memory. A `float4` holds two complex signals, `xy` and
// `zw`, transformed together. A real signal needs half a complex one, so two real signals `a` and `b` travel as
// `a + i b` and are told apart in the frequency domain (`splitTwoForOne`). Include it in one compute shader per file:
//   1. every thread of the group calls `gpuFftSetInput` for its share of the line, then a group barrier;
//   2. `gpuFft`;
//   3. `gpuFftGetOutput`.
// Radix-2, decimation in time: the input is stored in bit-reversed order, the output comes out in order.

#pragma once

#include "/Engine/RenderCore/math/MathConstants.hlsli"

#define GP_GPU_FFT_MAX_SIZE 1024
#define GP_GPU_FFT_GROUP_SIZE 256

groupshared float4 gs_fftLine[GP_GPU_FFT_MAX_SIZE];

float2 complexMultiply(float2 a, float2 b)
{
    return float2(a.x * b.x - a.y * b.y, a.x * b.y + a.y * b.x);
}

/// Spectra of the real signals `a` and `b` at frequency `k`, from the spectrum of `a + i b` at `k` and `-k`.
void splitTwoForOne(float2 atK, float2 atMinusK, out float2 a, out float2 b)
{
    const float2 conjugated = float2(atMinusK.x, -atMinusK.y);
    a = 0.5f * (atK + conjugated);
    const float2 difference = 0.5f * (atK - conjugated);
    b = float2(difference.y, -difference.x);
}

/// Inverse of `splitTwoForOne`: the spectrum of `a + i b` at `k`.
float2 mergeTwoForOne(float2 a, float2 b)
{
    return float2(a.x - b.y, a.y + b.x);
}

void gpuFftSetInput(uint index, float4 value, uint log2Size)
{
    gs_fftLine[reversebits(index) >> (32u - log2Size)] = value;
}

float4 gpuFftGetOutput(uint index)
{
    return gs_fftLine[index];
}

/// Transforms the line in place; ends with a group barrier. The inverse divides by the size.
void gpuFft(uint threadIndex, uint log2Size, bool isInverse)
{
    const uint size = 1u << log2Size;
    for (uint stage = 0u; stage < log2Size; ++stage)
    {
        const uint halfSpan = 1u << stage;
        for (uint pair = threadIndex; pair < size / 2u; pair += GP_GPU_FFT_GROUP_SIZE)
        {
            const uint offset = pair & (halfSpan - 1u);
            const uint low = ((pair >> stage) << (stage + 1u)) + offset;
            const uint high = low + halfSpan;
            const float angle = (isInverse ? kPi : -kPi) * float(offset) / float(halfSpan);
            float2 twiddle;
            sincos(angle, twiddle.y, twiddle.x);
            const float4 a = gs_fftLine[low];
            const float4 b = float4(
                complexMultiply(gs_fftLine[high].xy, twiddle), complexMultiply(gs_fftLine[high].zw, twiddle)
            );
            gs_fftLine[low] = a + b;
            gs_fftLine[high] = a - b;
        }
        GroupMemoryBarrierWithGroupSync();
    }
    if (isInverse)
    {
        for (uint index = threadIndex; index < size; index += GP_GPU_FFT_GROUP_SIZE)
        {
            gs_fftLine[index] /= float(size);
        }
        GroupMemoryBarrierWithGroupSync();
    }
}
