// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "shadows/ShadowCascades.hpp"
#include "maths/base/Arithmetic.hpp"
#include "maths/base/FloatingPoint.hpp"
#include <cmath>

namespace gp::renderer
{

void computeShadowCascades(
    const math::Matrix4x4F& inverseViewProjection,
    const Float32 nearPlane,
    const Float32 farPlane,
    const math::Vector3F& sunDirection,
    const UInt32 shadowMapSize,
    const Float32 shadowMaxDistance,
    math::Matrix4x4F (&outCascadeViewProjection)[kDirectionalShadowCascadeCount],
    Float32 (&outCascadeSplits)[kDirectionalShadowCascadeCount]
) noexcept
{
    const Float32 cameraNear = (nearPlane > 0.001f) ? nearPlane : 0.1f;
    const Float32 cameraFar = (farPlane > cameraNear + 0.1f) ? farPlane : 100.0f;
    const Float32 shadowFar = (shadowMaxDistance < cameraFar) ? shadowMaxDistance : cameraFar;
    const Float32 clampedFar = (shadowFar > cameraNear + 0.5f) ? shadowFar : (cameraNear + 10.0f);

    // Practical logarithmic-linear split blend (lambda = 0.55).
    constexpr Float32 kLambda = 0.55f;
    const Float32 ratio = clampedFar / cameraNear;
    for (UInt32 c = 0u; c < kDirectionalShadowCascadeCount; ++c)
    {
        const Float32 p = static_cast<Float32>(c + 1u) / static_cast<Float32>(kDirectionalShadowCascadeCount);
        const Float32 logSplit = cameraNear * std::pow(ratio, p);
        const Float32 linSplit = cameraNear + (clampedFar - cameraNear) * p;
        outCascadeSplits[c] = linSplit + kLambda * (logSplit - linSplit);
    }

    // The 8 corners of the full camera frustum in world space (Reverse-Z: NDC depth 1 is near, 0 is far).
    constexpr Float32 kNdcXY[4][2] = {
        { -1.0f, -1.0f },
        {  1.0f, -1.0f },
        { -1.0f,  1.0f },
        {  1.0f,  1.0f }
    };
    math::Vector3F nearCorners[4]{};
    math::Vector3F farCorners[4]{};
    for (UInt32 k = 0u; k < 4u; ++k)
    {
        nearCorners[k] = inverseViewProjection.projectPoint(math::Vector3F{ kNdcXY[k][0], kNdcXY[k][1], 1.0f });
        farCorners[k] = inverseViewProjection.projectPoint(math::Vector3F{ kNdcXY[k][0], kNdcXY[k][1], 0.0f });
    }

    // Light basis: light travels along `forward = -toSun`. The `+Y` fallback stays here, at the call site.
    const Float32 sunLength = sunDirection.length();
    const math::Vector3F toSun = (sunLength > 1e-5f) ? sunDirection / sunLength : math::Vector3F{ 0.0f, 1.0f, 0.0f };
    const math::Vector3F forward = -toSun;
    const math::Vector3F upReference =
        (gp::math::abs(forward.y) < 0.99f) ? math::Vector3F{ 0.0f, 1.0f, 0.0f } : math::Vector3F{ 1.0f, 0.0f, 0.0f };
    // Rows 0 and 1 of the light rotation are its right and up axes, the texel-snapping directions.
    const math::Matrix4x4F lightRotation = math::Matrix4x4F::lookAtRH(math::Vector3F{ 0.0f }, forward, upReference);
    const math::Vector3F right{ lightRotation.m00, lightRotation.m01, lightRotation.m02 };
    const math::Vector3F up{ lightRotation.m10, lightRotation.m11, lightRotation.m12 };

    const Float32 invFrustumRange = 1.0f / (cameraFar - cameraNear);
    const Float32 mapSizeFloat = static_cast<Float32>((shadowMapSize > 0u) ? shadowMapSize : 1024u);

    Float32 prevSplit = cameraNear;
    for (UInt32 c = 0u; c < kDirectionalShadowCascadeCount; ++c)
    {
        const Float32 currSplit = outCascadeSplits[c];
        const Float32 t0 = (prevSplit - cameraNear) * invFrustumRange;
        const Float32 t1 = (currSplit - cameraNear) * invFrustumRange;
        prevSplit = currSplit;

        math::Vector3F corners[8]{};
        math::Vector3F center{ 0.0f };
        for (UInt32 k = 0u; k < 4u; ++k)
        {
            const math::Vector3F edge = farCorners[k] - nearCorners[k];
            corners[k] = nearCorners[k] + edge * t0;
            corners[k + 4u] = nearCorners[k] + edge * t1;
            center += corners[k] + corners[k + 4u];
        }
        center *= 0.125f;

        Float32 radius = 1.0f;
        for (const math::Vector3F& corner: corners)
        {
            radius = gp::math::max(radius, (corner - center).length());
        }
        // Round radius to 1/16 m increments so rotation does not cause sub-texel swimming.
        radius = std::ceil(radius * 16.0f) / 16.0f;

        // Texel-snap the center along the light right/up axes; keep its depth along `forward`.
        const Float32 texelWorldSize = (2.0f * radius) / mapSizeFloat;
        const Float32 snappedRight = gp::math::floor(center.dot(right) / texelWorldSize) * texelWorldSize;
        const Float32 snappedUp = gp::math::floor(center.dot(up) / texelWorldSize) * texelWorldSize;
        const math::Vector3F snappedCenter = right * snappedRight + up * snappedUp + forward * center.dot(forward);

        // Pull the eye back toward the sun so casters between the sun and the slice still land in the map.
        constexpr Float32 kCasterPullBack = 25.0f;
        const math::Vector3F eye = snappedCenter + toSun * (radius + kCasterPullBack);
        const math::Matrix4x4F lightView = math::Matrix4x4F::lookAtRH(eye, snappedCenter, upReference);
        const math::Matrix4x4F lightProjection = math::Matrix4x4F::orthographicReverseZRH(
            2.0f * radius, 2.0f * radius, 0.1f, 2.0f * radius + kCasterPullBack * 2.0f
        );
        outCascadeViewProjection[c] = lightProjection * lightView;
    }
}

}   // namespace gp::renderer
