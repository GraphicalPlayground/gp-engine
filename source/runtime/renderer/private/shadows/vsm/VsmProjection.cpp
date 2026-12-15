// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "shadows/vsm/VsmProjection.hpp"
#include "maths/base/Arithmetic.hpp"
#include "scene/GpuMatrixPacking.hpp"

namespace gp::renderer
{

Float32 computeSmrtPenumbraRadiusUv(
    const Float32 occluderDepthDelta, const Float32 rayMaxDepthDelta, const Float32 maxPenumbraUv
) noexcept
{
    if (occluderDepthDelta <= 0.0f || rayMaxDepthDelta <= 1.0e-6f || maxPenumbraUv <= 0.0f)
    {
        return 0.0f;
    }
    const Float32 normalizedDistance = gp::math::clamp(occluderDepthDelta / rayMaxDepthDelta, 0.0f, 1.0f);
    return normalizedDistance * maxPenumbraUv;
}

VsmProjectionParams makeVsmProjectionParams(
    const math::Matrix4x4F& invViewProj,
    const math::Vector3F& lightDirection,
    const Float32 maxPenumbraUv,
    const VsmSmrtSettings& smrt,
    const UInt32 width,
    const UInt32 height,
    const UInt32 vsmId,
    const UInt32 atlasPagesX,
    const UInt32 sliceCount,
    const UInt32 frameIndex
) noexcept
{
    VsmProjectionParams params{};
    rendercore::toGpuColumnMajor(invViewProj, params.invViewProj);

    const Float32 len = lightDirection.length();
    const math::Vector3F unitLight = (len > 1.0e-6f) ? (lightDirection / len) : math::Vector3F{ 0.0f, 1.0f, 0.0f };
    params.lightDirAndPenumbra[0] = unitLight.x;
    params.lightDirAndPenumbra[1] = unitLight.y;
    params.lightDirAndPenumbra[2] = unitLight.z;
    params.lightDirAndPenumbra[3] = gp::math::max(maxPenumbraUv, 0.0f);

    params.smrtParams[0] = gp::math::max(smrt.rayMaxDepthDelta, 1.0e-4f);
    params.smrtParams[1] = smrt.depthBias;
    params.smrtParams[2] = static_cast<Float32>(gp::math::max(smrt.rayCount, 1u));
    params.smrtParams[3] = static_cast<Float32>(gp::math::max(smrt.stepsPerRay, 1u));

    params.targetParams[0] = width;
    params.targetParams[1] = height;
    params.targetParams[2] = vsmId;
    params.targetParams[3] = gp::math::max(atlasPagesX, 1u);

    params.poolParams[0] = gp::math::max(sliceCount, 1u);
    params.poolParams[1] = smrt.useNoise ? 1u : 0u;
    params.poolParams[2] = frameIndex;
    params.poolParams[3] = 0u;
    return params;
}

}   // namespace gp::renderer
