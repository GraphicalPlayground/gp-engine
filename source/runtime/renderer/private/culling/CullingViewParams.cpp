// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "culling/CullingViewParams.hpp"
#include "maths/geometry/primitives/Frustum.hpp"

namespace gp::renderer
{

void packFrustumPlanes(const math::Matrix4x4F& viewProjection, Float32 (&outPlanes)[6][4]) noexcept
{
    const math::Frustum frustum = math::Frustum::fromViewProjection(viewProjection.transposed().toSimd());
    for (UInt32 p = 0u; p < math::Frustum::kPlaneCount; ++p)
    {
        const math::Plane& plane = frustum.planes[p];
        outPlanes[p][0] = plane.normal.x;
        outPlanes[p][1] = plane.normal.y;
        outPlanes[p][2] = plane.normal.z;
        outPlanes[p][3] = plane.distance;
    }
}

}   // namespace gp::renderer
