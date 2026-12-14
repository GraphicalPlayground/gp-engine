// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "maths/base/Constants.hpp"
#include "maths/matrix/Matrix3x4.hpp"
#include "maths/matrix/Matrix4x4.hpp"
#include "maths/simd/matrix/Matrix3x4F.hpp"
#include "maths/simd/vector/Vector4F.hpp"
#include "maths/vector/Vector3.hpp"

namespace gp::math
{

/// @brief Axis-aligned bounding box stored as its minimum and maximum corners.
/// @details The default-constructed box is *empty* (`min = +big`, `max = -big`), so the first `merge()` snaps it onto
///          the merged point or box without a special case. This is the accumulator form used by the mesh cooker to
///          compute section bounds in a single linear pass over the vertex positions.
struct Aabb
{
public:
    Vector3<Float32> min{ Constants<Float32>::bigNumber };    //<! Minimum corner (inclusive).
    Vector3<Float32> max{ -Constants<Float32>::bigNumber };   //<! Maximum corner (inclusive).

public:
    /// @brief Builds a box from its center and half-size.
    /// @param[in] center Box center.
    /// @param[in] extent Half-size along each axis; components must be non-negative.
    /// @return The box `[center - extent, center + extent]`.
    [[nodiscard]] static constexpr Aabb
        fromCenterExtent(const Vector3<Float32>& center, const Vector3<Float32>& extent) noexcept
    {
        return Aabb{ center - extent, center + extent };
    }

    /// @brief Checks whether the box contains no point (any `min` component above its `max` counterpart).
    /// @return True for the default-constructed accumulator before any merge; false otherwise.
    [[nodiscard]] constexpr bool isEmpty() const noexcept
    {
        return min.x > max.x || min.y > max.y || min.z > max.z;
    }

    /// @brief Returns the box center.
    /// @return `(min + max) / 2`. Meaningless on an empty box.
    [[nodiscard]] constexpr Vector3<Float32> getCenter() const noexcept
    {
        return (min + max) * 0.5f;
    }

    /// @brief Returns the box half-size.
    /// @return `(max - min) / 2`. Meaningless on an empty box.
    [[nodiscard]] constexpr Vector3<Float32> getExtent() const noexcept
    {
        return (max - min) * 0.5f;
    }

    /// @brief Grows the box to include a point.
    /// @param[in] point Point to include.
    constexpr void merge(const Vector3<Float32>& point) noexcept
    {
        min = math::min(min, point);
        max = math::max(max, point);
    }

    /// @brief Grows the box to include another box.
    /// @param[in] other Box to include. Merging an empty box is a no-op.
    constexpr void merge(const Aabb& other) noexcept
    {
        min = math::min(min, other.min);
        max = math::max(max, other.max);
    }

    /// @brief Checks whether a point lies inside or on the boundary of the box.
    /// @param[in] point Point to test.
    /// @return True if every component of `point` lies within `[min, max]`.
    [[nodiscard]] constexpr bool contains(const Vector3<Float32>& point) const noexcept
    {
        return point.x >= min.x && point.y >= min.y && point.z >= min.z && point.x <= max.x && point.y <= max.y &&
               point.z <= max.z;
    }

    /// @brief Returns the world-space box that encloses this box after an affine transform.
    /// @details Arvo's method: the center is transformed as a point, and the new half-size is
    ///          `|xAxis| * e.x + |yAxis| * e.y + |zAxis| * e.z` (row-vector convention, `p' = p * M`). The result is
    ///          the tightest AABB of the transformed box, in 3 multiply-adds instead of transforming 8 corners.
    /// @param[in] transform Affine local-to-world matrix.
    /// @return The enclosing box. An empty box stays empty.
    [[nodiscard]] inline Aabb transform(const simd::Matrix3x4F& transform) const noexcept
    {
        if (isEmpty())
        {
            return *this;
        }

        const Vector3<Float32> center = getCenter();
        const Vector3<Float32> extent = getExtent();

        const simd::Vector4F newCenter =
            simd::matrixMulPoint3(simd::vectorSet(center.x, center.y, center.z, 0.0f), transform);
        simd::Vector4F newExtent = simd::vectorMul(simd::vectorAbs(transform.xAxis), simd::vectorSet(extent.x));
        newExtent = simd::vectorMulAdd(simd::vectorAbs(transform.yAxis), simd::vectorSet(extent.y), newExtent);
        newExtent = simd::vectorMulAdd(simd::vectorAbs(transform.zAxis), simd::vectorSet(extent.z), newExtent);

        return fromCenterExtent(
            Vector3<Float32>{ simd::vectorGetX(newCenter), simd::vectorGetY(newCenter), simd::vectorGetZ(newCenter) },
            Vector3<Float32>{ simd::vectorGetX(newExtent), simd::vectorGetY(newExtent), simd::vectorGetZ(newExtent) }
        );
    }

    /// @copydoc Aabb::transform(const simd::Matrix3x4F&) const
    /// @note Scalar column-vector overload: converts once through `Matrix3x4F::toSimd()` (which transposes into the
    ///       SIMD row-vector convention), so renderer code never hand-converts.
    [[nodiscard]] inline Aabb transform(const Matrix3x4F& transform) const noexcept
    {
        return this->transform(transform.toSimd());
    }

    /// @copydoc Aabb::transform(const simd::Matrix3x4F&) const
    /// @note Affine-only: the projective fourth row is ignored (`toMatrix3x4()`). Never pass a projection matrix.
    [[nodiscard]] inline Aabb transform(const Matrix4x4F& transform) const noexcept
    {
        return this->transform(transform.toMatrix3x4().toSimd());
    }
};

}   // namespace gp::math
