// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "maths/simd/matrix/MatrixCommon.hpp"
#include "maths/simd/scalar/ScalarD.hpp"
#include "maths/simd/SimdArg.hpp"
#include "maths/simd/SimdConfig.hpp"
#include "maths/simd/SimdTypes.hpp"
#include "maths/simd/vector/Vector4D.hpp"

namespace gp::simd
{

/// @brief Builds a left-handed affine camera-to-world `Matrix3x4D` (X+ right, Y+ up, Z+ forward).
[[nodiscard]] inline Matrix3x4D GP_SIMD_CALL
    matrixLookTo(Vector4DArg position, Vector4DArg direction, Vector4DArg up) noexcept
{
    GP_ASSERT(vectorIsFinite3(position), "Look position must be finite.");
    GP_ASSERT(
        !vectorAllEqual3(direction, vectorZeroD()) && vectorIsFinite3(direction),
        "Look direction must be non-zero and finite."
    );
    GP_ASSERT(
        !vectorAllEqual3(up, vectorZeroD()) && vectorIsFinite3(up), "Look up direction must be non-zero and finite."
    );

    const Vector4D forwardAxis = vectorNormalize3(direction);
    const Vector4D rightAxis = vectorNormalize3(vectorCross3(up, forwardAxis));
    const Vector4D upAxis = vectorCross3(forwardAxis, rightAxis);
    return Matrix3x4D{ rightAxis, upAxis, forwardAxis, position };
}

/// @brief Builds a left-handed affine camera-to-world `Matrix3x4D` looking from `position` toward `location`.
[[nodiscard]] inline Matrix3x4D GP_SIMD_CALL
    matrixLookAt(Vector4DArg position, Vector4DArg location, Vector4DArg up) noexcept
{
    return matrixLookTo(position, vectorSub(location, position), up);
}

/// @brief Builds a left-handed affine world-to-view `Matrix3x4D` (inverse of `matrixLookTo`).
[[nodiscard]] inline Matrix3x4D GP_SIMD_CALL
    viewLookTo(Vector4DArg position, Vector4DArg direction, Vector4DArg up) noexcept
{
    GP_ASSERT(vectorIsFinite3(position), "Look position must be finite.");
    GP_ASSERT(
        !vectorAllEqual3(direction, vectorZeroD()) && vectorIsFinite3(direction),
        "Look direction must be non-zero and finite."
    );
    GP_ASSERT(
        !vectorAllEqual3(up, vectorZeroD()) && vectorIsFinite3(up), "Look up direction must be non-zero and finite."
    );

    Vector4D forwardAxis = vectorNormalize3(direction);
    Vector4D rightAxis = vectorNormalize3(vectorCross3(up, forwardAxis));
    Vector4D upAxis = vectorCross3(forwardAxis, rightAxis);

    const Vector4D negPos = vectorNeg(position);
    const Vector4D posAxis = vectorSet(
        vectorDot3AsScalar(rightAxis, negPos),
        vectorDot3AsScalar(upAxis, negPos),
        vectorDot3AsScalar(forwardAxis, negPos)
    );

    detail::matrixTranspose3x3(rightAxis, upAxis, forwardAxis, rightAxis, upAxis, forwardAxis);
    return Matrix3x4D{ rightAxis, upAxis, forwardAxis, posAxis };
}

/// @brief Builds a left-handed affine world-to-view `Matrix3x4D` looking from `position` toward `location`.
[[nodiscard]] inline Matrix3x4D GP_SIMD_CALL
    viewLookAt(Vector4DArg position, Vector4DArg location, Vector4DArg up) noexcept
{
    return viewLookTo(position, vectorSub(location, position), up);
}

/// @brief Builds a left-handed 4x4 Reverse-Z perspective projection matrix (Z+ forward, clip-space Z: `1` near, `0`
/// far).
[[nodiscard]] inline Matrix4x4D GP_SIMD_CALL projPerspective(
    const gp::Float64 viewWidth,
    const gp::Float64 viewHeight,
    const gp::Float64 nearDistance,
    const gp::Float64 farDistance
) noexcept
{
    GP_ASSERT(viewWidth > 1.0e-12, "View width must be positive.");
    GP_ASSERT(viewHeight > 1.0e-12, "View height must be positive.");
    GP_ASSERT(nearDistance > 0.0 && farDistance > 0.0, "Near and far distances must be positive.");
    GP_ASSERT((farDistance - nearDistance) > 1.0e-12, "Near and far distances cannot be equal.");

    const gp::Float64 twoNear = nearDistance + nearDistance;
    const gp::Float64 scaledNear = nearDistance / (nearDistance - farDistance);

    return Matrix4x4D{ vectorSet(twoNear / viewWidth, 0.0, 0.0, 0.0),
                       vectorSet(0.0, twoNear / viewHeight, 0.0, 0.0),
                       vectorSet(0.0, 0.0, scaledNear, 1.0),
                       vectorSet(0.0, 0.0, -scaledNear * farDistance, 0.0) };
}

/// @brief Builds a left-handed 4x4 Reverse-Z perspective projection matrix from vertical FoV (radians) and aspect ratio
/// (clip-space Z: `1` near, `0` far).
[[nodiscard]] inline Matrix4x4D GP_SIMD_CALL projPerspectiveFov(
    const gp::Float64 fovAngleY,
    const gp::Float64 aspectRatio,
    const gp::Float64 nearDistance,
    const gp::Float64 farDistance
) noexcept
{
    GP_ASSERT(fovAngleY > 2.0e-12, "FoV must be positive.");
    GP_ASSERT(aspectRatio > 1.0e-12, "Aspect ratio must be positive.");
    GP_ASSERT(nearDistance > 0.0 && farDistance > 0.0, "Near and far distances must be positive.");
    GP_ASSERT((farDistance - nearDistance) > 1.0e-12, "Near and far distances cannot be equal.");

    gp::Float64 sinFov = 0.0;
    gp::Float64 cosFov = 0.0;
    scalarSinCos(fovAngleY * 0.5, sinFov, cosFov);

    const gp::Float64 scaledHeight = cosFov / sinFov;
    const gp::Float64 scaledWidth = scaledHeight / aspectRatio;
    const gp::Float64 scaledNear = nearDistance / (nearDistance - farDistance);

    return Matrix4x4D{ vectorSet(scaledWidth, 0.0, 0.0, 0.0),
                       vectorSet(0.0, scaledHeight, 0.0, 0.0),
                       vectorSet(0.0, 0.0, scaledNear, 1.0),
                       vectorSet(0.0, 0.0, -scaledNear * farDistance, 0.0) };
}

/// @brief Builds a left-handed 4x4 Reverse-Z orthographic projection matrix (Z+ forward, clip-space Z: `1` near, `0`
/// far).
[[nodiscard]] inline Matrix4x4D GP_SIMD_CALL projOrthographic(
    const gp::Float64 viewWidth,
    const gp::Float64 viewHeight,
    const gp::Float64 nearDistance,
    const gp::Float64 farDistance
) noexcept
{
    GP_ASSERT(viewWidth > 1.0e-12, "View width must be positive.");
    GP_ASSERT(viewHeight > 1.0e-12, "View height must be positive.");
    GP_ASSERT(nearDistance > 0.0 && farDistance > 0.0, "Near and far distances must be positive.");
    GP_ASSERT((farDistance - nearDistance) > 1.0e-12, "Near and far distances cannot be equal.");

    const gp::Float64 invRange = 1.0 / (nearDistance - farDistance);
    return Matrix4x4D{ vectorSet(2.0 / viewWidth, 0.0, 0.0, 0.0),
                       vectorSet(0.0, 2.0 / viewHeight, 0.0, 0.0),
                       vectorSet(0.0, 0.0, invRange, 0.0),
                       vectorSet(0.0, 0.0, -invRange * farDistance, 1.0) };
}

}   // namespace gp::simd
