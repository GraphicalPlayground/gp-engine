// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "lighting/Restir.hpp"

namespace gp::renderer
{

void computeRadianceLuminanceStats(
    const Float32 (*const rgbaPixels)[4], const UInt32 pixelCount, Float32& outMean, Float32& outVariance
) noexcept
{
    outMean = 0.0f;
    outVariance = 0.0f;
    if (rgbaPixels == nullptr || pixelCount == 0u)
    {
        return;
    }

    // Welford's online algorithm for numerically stable mean and variance.
    Float64 mean = 0.0;
    Float64 m2 = 0.0;
    for (UInt32 i = 0u; i < pixelCount; ++i)
    {
        const Float64 lum = 0.2126 * static_cast<Float64>(rgbaPixels[i][0]) +
                            0.7152 * static_cast<Float64>(rgbaPixels[i][1]) +
                            0.0722 * static_cast<Float64>(rgbaPixels[i][2]);
        const Float64 delta = lum - mean;
        mean += delta / static_cast<Float64>(i + 1u);
        const Float64 delta2 = lum - mean;
        m2 += delta * delta2;
    }

    outMean = static_cast<Float32>(mean);
    outVariance = (pixelCount > 1u) ? static_cast<Float32>(m2 / static_cast<Float64>(pixelCount - 1u)) : 0.0f;
}

}   // namespace gp::renderer
