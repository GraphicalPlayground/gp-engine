// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "maths/geometry/primitives/Aabb.hpp"
#include "maths/geometry/primitives/Plane.hpp"
#include "maths/geometry/primitives/Sphere.hpp"
#include "maths/simd/matrix/Matrix4x4F.hpp"
#include "maths/simd/vector/Vector4F.hpp"

namespace gp::math
{

/// @brief Index of each plane inside `Frustum::planes`.
enum class FrustumPlane : UInt8
{
    Left = 0,
    Right,
    Bottom,
    Top,
    Near,
    Far,
    Count
};

/// @brief Convex view volume bounded by six inward-facing planes.
/// @details A point is inside when its signed distance to every plane is non-negative. Tests are conservative: a
///          volume that straddles a corner of the frustum can be reported as intersecting while lying fully outside.
///          That is the right error for culling, which must never drop a visible object.
struct Frustum
{
public:
    static constexpr UInt32 kPlaneCount = static_cast<UInt32>(FrustumPlane::Count);   //<! Number of planes.

    Plane planes[kPlaneCount];   //<! Inward-facing planes, indexed by `FrustumPlane`.

public:
    /// @brief Extracts the six frustum planes from a view-projection matrix (Gribb-Hartmann).
    /// @details With the engine's row-vector convention (`clip = p * M`), clip component `i` is `dot(p, column i)`.
    ///          The clip-space inequalities `-w <= x <= w`, `-w <= y <= w` and `0 <= z <= w` (left-handed, depth in
    ///          `[0, 1]`, as built by `simd::projPerspectiveFov`) therefore become the planes `c3 + c0`, `c3 - c0`,
    ///          `c3 + c1`, `c3 - c1`, `c2` and `c3 - c2`. Passing a projection alone yields the frustum in view space;
    ///          passing `view * projection` yields it in world space.
    /// @note Reverse-Z only swaps which plane is called near and far. An infinite far plane degenerates to the zero
    ///       plane, which never rejects anything.
    /// @param[in] viewProjection World-to-clip (or view-to-clip) matrix.
    /// @return The frustum with normalized, inward-facing planes.
    [[nodiscard]] static inline Frustum fromViewProjection(const simd::Matrix4x4F& viewProjection) noexcept
    {
        const simd::Matrix4x4F columns = simd::matrixTranspose(viewProjection);
        const simd::Vector4F rawPlanes[kPlaneCount] = {
            simd::vectorAdd(columns.wAxis, columns.xAxis),
            simd::vectorSub(columns.wAxis, columns.xAxis),
            simd::vectorAdd(columns.wAxis, columns.yAxis),
            simd::vectorSub(columns.wAxis, columns.yAxis),
            columns.zAxis,
            simd::vectorSub(columns.wAxis, columns.zAxis),
        };

        Frustum frustum;
        for (UInt32 index = 0; index < kPlaneCount; ++index)
        {
            frustum.planes[index] = Plane::fromCoefficients(
                simd::vectorGetX(rawPlanes[index]),
                simd::vectorGetY(rawPlanes[index]),
                simd::vectorGetZ(rawPlanes[index]),
                simd::vectorGetW(rawPlanes[index])
            );
        }
        return frustum;
    }

    /// @brief Returns the plane at a given slot.
    /// @param[in] plane Plane selector.
    /// @return Reference to the requested plane.
    [[nodiscard]] constexpr const Plane& getPlane(const FrustumPlane plane) const noexcept
    {
        return planes[static_cast<UInt32>(plane)];
    }

    /// @brief Tests whether a sphere is at least partially inside the frustum.
    /// @param[in] sphere Sphere to test. An empty sphere never intersects.
    /// @return False only if the sphere lies fully behind one plane.
    [[nodiscard]] constexpr bool intersects(const Sphere& sphere) const noexcept
    {
        if (sphere.isEmpty())
        {
            return false;
        }

        for (const Plane& plane: planes)
        {
            if (plane.signedDistance(sphere.center) < -sphere.radius)
            {
                return false;
            }
        }
        return true;
    }

    /// @brief Tests whether a box is at least partially inside the frustum.
    /// @details For each plane, the box is projected onto the normal: its projected radius is
    ///          `dot(|normal|, extent)`. The box is rejected when its center is further behind the plane than that.
    /// @param[in] box Box to test. An empty box never intersects.
    /// @return False only if the box lies fully behind one plane.
    [[nodiscard]] constexpr bool intersects(const Aabb& box) const noexcept
    {
        if (box.isEmpty())
        {
            return false;
        }

        const Vector3<Float32> center = box.getCenter();
        const Vector3<Float32> extent = box.getExtent();
        for (const Plane& plane: planes)
        {
            const Float32 projectedRadius = plane.normal.getAbsolute().dot(extent);
            if (plane.signedDistance(center) < -projectedRadius)
            {
                return false;
            }
        }
        return true;
    }
};

}   // namespace gp::math
