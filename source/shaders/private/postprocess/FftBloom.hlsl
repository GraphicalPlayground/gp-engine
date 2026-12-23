// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Lens bloom by convolution: the glare a point of light leaves on the sensor, applied to the whole image at once in the
// frequency domain, where a convolution is one multiplication per texel whatever the size of the glare.
//   kernelCS    draws the glare of a point, centered on texel (0, 0) and wrapped around the edges.
//   spectrumCS  transforms every row or every column; the inverse column pass multiplies by the glare first.
//   resolveCS   transforms the rows back and writes the image region.
// Glare is wider for red than for blue, as in any diffraction. Two of the three real channels share one complex signal.

#include "/Engine/RenderCore/math/GpuFft.hlsli"

uint4 uFft;      // x: log2 of the line length, y: `kFft*` flags, zw: transform width and height.
float4 uImage;   // xy: image region in texels, zw: 1 / region (`kernelCS`: x: radius in texels, y: core in texels).

static const uint kFftVertical = 1u;     // Lines are columns.
static const uint kFftInverse = 2u;      // Back to the image.
static const uint kFftLoadsImage = 4u;   // Input is `gImage`, black outside the region.
static const uint kFftConvolves = 8u;    // Multiply the input by the glare.

[[vk::binding(1)]] Texture2D<float4> gImage;
[[vk::binding(2)]] SamplerState gLinearClampSampler;
[[vk::binding(3)]] Texture2D<float4> gSpectrum;
[[vk::binding(4)]] Texture2D<float4> gKernelSpectrum;
[[vk::binding(5)]] [[vk::image_format("rgba32f")]] RWTexture2D<float4> gOutSpectrum;
[[vk::binding(6)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> gOutBloom;

/// Size of the glare per color channel: proportional to the wavelength.
static const float3 kWavelengthScale = float3(1.15f, 1.0f, 0.85f);

[numthreads(8, 8, 1)]
void kernelCS(uint3 dispatchId : SV_DispatchThreadID)
{
    const uint2 size = uFft.zw;
    const float2 offset = float2(min(dispatchId.xy, size - dispatchId.xy));
    const float distanceSquared = dot(offset, offset);
    // Scattered light falls with the cube of the angle. The window reaches zero before the glare wraps around.
    const float3 core = uImage.y * kWavelengthScale;
    const float3 falloff = pow(core * core + distanceSquared, -1.5f) * core;
    const float window = saturate(1.0f - distanceSquared / (uImage.x * uImage.x));
    gOutSpectrum[dispatchId.xy] = float4(falloff * window * window, 0.0f);
}

/// The product of the image and the glare at one frequency. The glare is real and symmetric, so its spectrum is real and
/// red and green stay side by side in `xy`; its value at frequency 0 is its sum, which makes it add no light.
float4 convolve(uint2 frequency)
{
    const float4 atK = gSpectrum.Load(int3(frequency, 0));
    const float4 atMinusK = gSpectrum.Load(int3((uFft.zw - frequency) & (uFft.zw - 1u), 0));
    const float3 glare = gKernelSpectrum.Load(int3(frequency, 0)).xyz / gKernelSpectrum.Load(int3(0, 0, 0)).xyz;
    float2 red;
    float2 green;
    splitTwoForOne(atK.xy, atMinusK.xy, red, green);
    return float4(mergeTwoForOne(red * glare.r, green * glare.g), atK.zw * glare.b);
}

float4 loadInput(uint2 texel)
{
    if ((uFft.y & kFftLoadsImage) != 0u)
    {
        if (any(float2(texel) >= uImage.xy))
        {
            return float4(0.0f, 0.0f, 0.0f, 0.0f);
        }
        return float4(gImage.SampleLevel(gLinearClampSampler, (float2(texel) + 0.5f) * uImage.zw, 0.0f).rgb, 0.0f);
    }
    return ((uFft.y & kFftConvolves) != 0u) ? convolve(texel) : gSpectrum.Load(int3(texel, 0));
}

void transformLine(uint lineIndex, uint threadIndex)
{
    const bool isVertical = (uFft.y & kFftVertical) != 0u;
    const uint size = 1u << uFft.x;
    for (uint index = threadIndex; index < size; index += GP_GPU_FFT_GROUP_SIZE)
    {
        gpuFftSetInput(index, loadInput(isVertical ? uint2(lineIndex, index) : uint2(index, lineIndex)), uFft.x);
    }
    GroupMemoryBarrierWithGroupSync();
    gpuFft(threadIndex, uFft.x, (uFft.y & kFftInverse) != 0u);
}

[numthreads(GP_GPU_FFT_GROUP_SIZE, 1, 1)]
void spectrumCS(uint3 groupId : SV_GroupID, uint threadIndex : SV_GroupIndex)
{
    transformLine(groupId.y, threadIndex);
    const bool isVertical = (uFft.y & kFftVertical) != 0u;
    for (uint index = threadIndex; index < (1u << uFft.x); index += GP_GPU_FFT_GROUP_SIZE)
    {
        gOutSpectrum[isVertical ? uint2(groupId.y, index) : uint2(index, groupId.y)] = gpuFftGetOutput(index);
    }
}

[numthreads(GP_GPU_FFT_GROUP_SIZE, 1, 1)]
void resolveCS(uint3 groupId : SV_GroupID, uint threadIndex : SV_GroupIndex)
{
    transformLine(groupId.y, threadIndex);
    for (uint index = threadIndex; index < uint(uImage.x); index += GP_GPU_FFT_GROUP_SIZE)
    {
        gOutBloom[uint2(index, groupId.y)] = float4(max(gpuFftGetOutput(index).rgb, 0.0f), 1.0f);
    }
}
