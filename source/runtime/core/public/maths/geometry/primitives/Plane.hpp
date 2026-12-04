// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "maths/base/Constants.hpp"
#include "maths/vector/Vector3.hpp"

namespace gp::math
{

/// @brief Oriented plane in Hessian normal form: the set of points `p` with `dot(normal, p) + distance == 0`.
/// @details `normal` is unit length, so `signedDistance()` returns a true Euclidean distance. Points on the side the
///          normal points to have a positive distance.
struct Plane
{
public:
    Vector3<Float32> normal{ 0.0f, 1.0f, 0.0f };   //<! Unit plane normal.
    Float32 distance{ 0.0f };                      //<! Signed offset `d` of `n.p + d = 0`.

public:
    /// @brief Builds a plane through a point with a given normal.
    /// @param[in] point Any point on the plane.
    /// @param[in] unitNormal Plane normal; must be unit length.
    /// @return The plane `dot(unitNormal, p) - dot(unitNormal, point) = 0`.
    [[nodiscard]] static constexpr Plane
        fromPointNormal(const Vector3<Float32>& point, const Vector3<Float32>& unitNormal) noexcept
    {
        return Plane{ unitNormal, -unitNormal.dot(point) };
    }

    /// @brief Builds a normalized plane from raw `ax + by + cz + d` coefficients.
    /// @details This is the form produced by Gribb-Hartmann frustum extraction. A degenerate normal (for example the
    ///          far plane of an infinite projection) yields the zero plane, whose signed distance is always 0, so it
    ///          never rejects anything.
    /// @param[in] a X coefficient.
    /// @param[in] b Y coefficient.
    /// @param[in] c Z coefficient.
    /// @param[in] d Constant coefficient.
    /// @return The coefficients divided by `|(a, b, c)|`, or the zero plane if that length is near zero.
    [[nodiscard]] static constexpr Plane
        fromCoefficients(const Float32 a, const Float32 b, const Float32 c, const Float32 d) noexcept
    {
        const Vector3<Float32> rawNormal{ a, b, c };
        const Float32 length = rawNormal.length();
        if (length <= Constants<Float32>::smallNumber)
        {
            return Plane{ Vector3<Float32>{ 0.0f }, 0.0f };
        }

        const Float32 invLength = 1.0f / length;
        return Plane{ rawNormal * invLength, d * invLength };
    }

    /// @brief Returns the signed distance from a point to the plane.
    /// @param[in] point Point to evaluate.
    /// @return Positive on the normal side, negative behind, zero on the plane.
    [[nodiscard]] constexpr Float32 signedDistance(const Vector3<Float32>& point) const noexcept
    {
        return normal.dot(point) + distance;
    }
};

}   // namespace gp::math
