// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "maths/vector/Vector3.hpp"

namespace gp::cooker
{

/// @brief Voronoi feature region on a triangle where the closest point landed.
enum class ClosestFeature : UInt8
{
    VertexA = 0u,
    VertexB = 1u,
    VertexC = 2u,
    EdgeAB = 3u,
    EdgeBC = 4u,
    EdgeCA = 5u,
    Face = 6u
};

/// @brief Ericson closest point on triangle `(a, b, c)` to query point `p`, also reporting the Voronoi feature.
/// @tparam InFloatType `Float32`, or `Float64` for long thin triangles, where single precision is off by centimeters.
/// @param[in] p Query point.
/// @param[in] a First triangle corner.
/// @param[in] b Second triangle corner.
/// @param[in] c Third triangle corner.
/// @param[out] outFeature Receives the vertex, edge, or face that holds the closest point.
/// @return Closest point on the triangle.
template <typename InFloatType>
[[nodiscard]] math::Vector3<InFloatType> closestPointOnTriangle(
    const math::Vector3<InFloatType>& p,
    const math::Vector3<InFloatType>& a,
    const math::Vector3<InFloatType>& b,
    const math::Vector3<InFloatType>& c,
    ClosestFeature& outFeature
) noexcept
{
    const math::Vector3<InFloatType> ab = b - a;
    const math::Vector3<InFloatType> ac = c - a;
    const math::Vector3<InFloatType> ap = p - a;

    const InFloatType d1 = ab.dot(ap);
    const InFloatType d2 = ac.dot(ap);
    if (d1 <= InFloatType{ 0 } && d2 <= InFloatType{ 0 })
    {
        outFeature = ClosestFeature::VertexA;
        return a;
    }

    const math::Vector3<InFloatType> bp = p - b;
    const InFloatType d3 = ab.dot(bp);
    const InFloatType d4 = ac.dot(bp);
    if (d3 >= InFloatType{ 0 } && d4 <= d3)
    {
        outFeature = ClosestFeature::VertexB;
        return b;
    }

    const InFloatType vc = d1 * d4 - d3 * d2;
    if (vc <= InFloatType{ 0 } && d1 >= InFloatType{ 0 } && d3 <= InFloatType{ 0 })
    {
        const InFloatType v = d1 / (d1 - d3);
        outFeature = ClosestFeature::EdgeAB;
        return a + ab * v;
    }

    const math::Vector3<InFloatType> cp = p - c;
    const InFloatType d5 = ab.dot(cp);
    const InFloatType d6 = ac.dot(cp);
    if (d6 >= InFloatType{ 0 } && d5 <= d6)
    {
        outFeature = ClosestFeature::VertexC;
        return c;
    }

    const InFloatType vb = d5 * d2 - d1 * d6;
    if (vb <= InFloatType{ 0 } && d2 >= InFloatType{ 0 } && d6 <= InFloatType{ 0 })
    {
        const InFloatType w = d2 / (d2 - d6);
        outFeature = ClosestFeature::EdgeCA;
        return a + ac * w;
    }

    const InFloatType va = d3 * d6 - d5 * d4;
    if (va <= InFloatType{ 0 } && (d4 - d3) >= InFloatType{ 0 } && (d5 - d6) >= InFloatType{ 0 })
    {
        const InFloatType w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
        outFeature = ClosestFeature::EdgeBC;
        return b + (c - b) * w;
    }

    const InFloatType denom = InFloatType{ 1 } / (va + vb + vc);
    const InFloatType v = vb * denom;
    const InFloatType w = vc * denom;
    outFeature = ClosestFeature::Face;
    return a + ab * v + ac * w;
}

}   // namespace gp::cooker
