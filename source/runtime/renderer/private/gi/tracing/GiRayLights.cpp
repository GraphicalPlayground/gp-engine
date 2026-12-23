// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "gi/tracing/GiRayLights.hpp"
#include "maths/base/Arithmetic.hpp"
#include "resources/MaterialDesc.hpp"
#include "scene/GpuScene.hpp"

namespace gp::renderer
{

void normalizeGiEmissiveDraws(gp::Vector<GiEmissiveDraw>& draws) noexcept
{
    Float32 total = 0.0f;
    for (const GiEmissiveDraw& draw: draws)
    {
        total += draw.probability;
    }
    Float32 cumulative = 0.0f;
    for (GiEmissiveDraw& draw: draws)
    {
        draw.probability /= total;
        cumulative += draw.probability;
        draw.cumulative = cumulative;
    }
    if (!draws.isEmpty())
    {
        draws[draws.size() - 1u].cumulative = 1.0f;   // Rounding must not leave a gap past the last draw.
    }
}

void collectGiEmissiveDraws(const GpuScene& gpuScene, gp::Vector<GiEmissiveDraw>& outDraws) noexcept
{
    outDraws.clear();
    const UInt32 drawCount = gpuScene.getInstanceCount();
    for (UInt32 slot = 0u; slot < drawCount; ++slot)
    {
        const GpuSceneInstance& instance = gpuScene.getInstance(slot);
        if (instance.instanceData.indexCount == 0u ||
            instance.instanceData.materialIndex >= gpuScene.getMaterialCount())
        {
            continue;
        }
        const Float32* const emissive = gpuScene.getMaterial(instance.instanceData.materialIndex).emissiveOcclusion;
        const Float32 luminance = 0.2126f * emissive[0] + 0.7152f * emissive[1] + 0.0722f * emissive[2];
        const Float32 radius = gp::math::max(instance.bounds[3], 1.0e-3f);
        if (luminance > 0.0f)
        {
            GiEmissiveDraw draw{};
            draw.drawSlot = slot;
            draw.probability = luminance * radius * radius;
            outDraws.pushBack(draw);
        }
    }
    normalizeGiEmissiveDraws(outDraws);
}

}   // namespace gp::renderer
