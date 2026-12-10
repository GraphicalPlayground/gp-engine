// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "pathtracing/PathTracerDenoiser.hpp"
#include "console/AutoConsoleVariable.hpp"
#include "maths/base/Arithmetic.hpp"
#include <cmath>

namespace gp::renderer
{

namespace
{

/// @brief Unbiased progressive accumulation mode bypassing spatial filtering for ground-truth validation.
gp::console::AutoConsoleVariable<bool> g_cvarPathTracingReferenceMode(
    "r.PathTracing.ReferenceMode",
    false,
    "Enable unbiased progressive accumulation (1/N blend, no spatial denoising) for ground-truth path tracing."
);

}   // namespace

bool isPathTracingReferenceModeEnabled() noexcept
{
    return g_cvarPathTracingReferenceMode.getValueOnAnyThread(true);
}

void setPathTracingReferenceMode(const bool enabled) noexcept
{
    static_cast<void>(g_cvarPathTracingReferenceMode.set(enabled));
}

Float32 computeRadianceRmse(const Float32 (*const a)[4], const Float32 (*const b)[4], const UInt32 pixelCount) noexcept
{
    if (a == nullptr || b == nullptr || pixelCount == 0u)
    {
        return 0.0f;
    }

    Float64 sumSq = 0.0;
    for (UInt32 i = 0u; i < pixelCount; ++i)
    {
        for (UInt32 c = 0u; c < 3u; ++c)
        {
            const Float64 diff = static_cast<Float64>(a[i][c]) - static_cast<Float64>(b[i][c]);
            sumSq += diff * diff;
        }
    }

    return static_cast<Float32>(gp::math::sqrt(sumSq / static_cast<Float64>(pixelCount * 3u)));
}

}   // namespace gp::renderer
