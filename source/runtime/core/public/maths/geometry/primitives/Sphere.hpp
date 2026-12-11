// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "maths/geometry/primitives/Aabb.hpp"
#include "maths/matrix/Matrix3x4.hpp"
#include "maths/matrix/Matrix4x4.hpp"
#include "maths/simd/matrix/Matrix3x4F.hpp"
#include "maths/simd/vector/Vector4F.hpp"
#include "maths/vector/Vector3.hpp"

namespace gp::math
{

/// @brief Bounding sphere stored as a center and a radius.
/// @details This is the instance-bounds format consumed by GPU culling (one `float4` per instance) and the meshlet
///          bounds format. A negative radius marks an empty sphere, so `merge()` can accumulate from the default.
struct Sphere
{
public:
    Vector3<Float32> center{ 0.0f };   //<! Sphere center.
    Float32 radius{ -1.0f };           //<! Sphere radius; negative means empty.

public:
    /// @brief Builds the sphere circumscribing a box.
    /// @param[in] box Source box.
    /// @return Sphere centered on the box with radius equal to its half-diagonal, or an empty sphere for an empty
    ///         box.
    [[nodiscard]] static constexpr Sphere fromAabb(const Aabb& box) noexcept
    {
        if (box.isEmpty())
        {
            return Sphere{};
        }

        return Sphere{ box.getCenter(), box.getExtent().length() };
    }

    /// @brief Checks whether the sphere is empty.
    /// @return True when the radius is negative.
    [[nodiscard]] constexpr bool isEmpty() const noexcept
    {
        return radius < 0.0f;
    }

    /// @brief Checks whether a point lies inside or on the sphere.
    /// @param[in] point Point to test.
    /// @return True if the distance from `center` to `point` is at most `radius`.
    [[nodiscard]] constexpr bool contains(const Vector3<Float32>& point) const noexcept
    {
        return !isEmpty() && (point - center).lengthSquared() <= radius * radius;
    }

    /// @brief Grows the sphere to the smallest sphere enclosing both this sphere and `other`.
    /// @details If one sphere already encloses the other, the larger one wins. Otherwise the new diameter spans the
    ///          two far-side points, and the center slides along the line joining both centers.
    /// @param[in] other Sphere to include. Merging an empty sphere is a no-op.
    constexpr void merge(const Sphere& other) noexcept
    {
        if (other.isEmpty())
        {
            return;
        }
        if (isEmpty())
        {
            *this = other;
            return;
        }

        const Vector3<Float32> offset = other.center - center;
        const Float32 distance = offset.length();
        if (distance + other.radius <= radius)
        {
            return;
        }
        if (distance + radius <= other.radius)
        {
            *this = other;
            return;
        }

        const Float32 newRadius = (distance + radius + other.radius) * 0.5f;
        center += offset * ((newRadius - radius) / distance);
        radius = newRadius;
    }

    /// @brief Returns the sphere enclosing this sphere after an affine transform.
    /// @details The center is transformed as a point, and the radius is scaled by the longest basis axis. Under
    ///          non-uniform scale this is conservative, never tight.
    /// @param[in] transform Affine local-to-world matrix.
    /// @return The enclosing sphere. An empty sphere stays empty.
    [[nodiscard]] inline Sphere transform(const simd::Matrix3x4F& transform) const noexcept
    {
        if (isEmpty())
        {
            return *this;
        }

        const simd::Vector4F newCenter =
            simd::matrixMulPoint3(simd::vectorSet(center.x, center.y, center.z, 0.0f), transform);
        const Float32 maxScaleSquared = simd::scalarMax(
            simd::vectorLengthSquared3(transform.xAxis),
            simd::scalarMax(simd::vectorLengthSquared3(transform.yAxis), simd::vectorLengthSquared3(transform.zAxis))
        );

        return Sphere{
            Vector3<Float32>{ simd::vectorGetX(newCenter), simd::vectorGetY(newCenter), simd::vectorGetZ(newCenter) },
            radius * simd::scalarSqrt(maxScaleSquared)
        };
    }

    /// @copydoc Sphere::transform(const simd::Matrix3x4F&) const
    /// @note Scalar column-vector overload: converts once through `Matrix3x4F::toSimd()` (which transposes into the
    ///       SIMD row-vector convention), so renderer code never hand-converts.
    [[nodiscard]] inline Sphere transform(const Matrix3x4F& transform) const noexcept
    {
        return this->transform(transform.toSimd());
    }

    /// @copydoc Sphere::transform(const simd::Matrix3x4F&) const
    /// @note Affine-only: the projective fourth row is ignored (`toMatrix3x4()`). Never pass a projection matrix.
    [[nodiscard]] inline Sphere transform(const Matrix4x4F& transform) const noexcept
    {
        return this->transform(transform.toMatrix3x4().toSimd());
    }
};

}   // namespace gp::math
