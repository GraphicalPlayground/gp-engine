// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "maths/simd/matrix/MatrixCommon.hpp"
#include "maths/simd/scalar/ScalarF.hpp"
#include "maths/simd/SimdArg.hpp"
#include "maths/simd/SimdConfig.hpp"
#include "maths/simd/SimdTypes.hpp"
#include "maths/simd/vector/Vector4F.hpp"

namespace gp::simd
{

/// @brief Builds a left-handed affine camera-to-world `Matrix3x4F` (X+ right, Y+ up, Z+ forward).
/// @param[in] position Camera world position.
/// @param[in] direction Forward look direction (need not be normalized).
/// @param[in] up Reference up vector (need not be normalized).
/// @return Camera-to-world `Matrix3x4F`.
[[nodiscard]] inline Matrix3x4F GP_SIMD_CALL
    matrixLookTo(Vector4FArg position, Vector4FArg direction, Vector4FArg up) noexcept
{
    GP_ASSERT(vectorIsFinite3(position), "Look position must be finite.");
    GP_ASSERT(
        !vectorAllEqual3(direction, vectorZeroF()) && vectorIsFinite3(direction),
        "Look direction must be non-zero and finite."
    );
    GP_ASSERT(
        !vectorAllEqual3(up, vectorZeroF()) && vectorIsFinite3(up), "Look up direction must be non-zero and finite."
    );

    const Vector4F forwardAxis = vectorNormalize3(direction);
    const Vector4F rightAxis = vectorNormalize3(vectorCross3(up, forwardAxis));
    const Vector4F upAxis = vectorCross3(forwardAxis, rightAxis);
    return Matrix3x4F{ rightAxis, upAxis, forwardAxis, position };
}

/// @brief Builds a left-handed affine camera-to-world `Matrix3x4F` looking from `position` toward `location`.
[[nodiscard]] inline Matrix3x4F GP_SIMD_CALL
    matrixLookAt(Vector4FArg position, Vector4FArg location, Vector4FArg up) noexcept
{
    return matrixLookTo(position, vectorSub(location, position), up);
}

/// @brief Builds a left-handed affine world-to-view `Matrix3x4F` (inverse of `matrixLookTo`).
[[nodiscard]] inline Matrix3x4F GP_SIMD_CALL
    viewLookTo(Vector4FArg position, Vector4FArg direction, Vector4FArg up) noexcept
{
    GP_ASSERT(vectorIsFinite3(position), "Look position must be finite.");
    GP_ASSERT(
        !vectorAllEqual3(direction, vectorZeroF()) && vectorIsFinite3(direction),
        "Look direction must be non-zero and finite."
    );
    GP_ASSERT(
        !vectorAllEqual3(up, vectorZeroF()) && vectorIsFinite3(up), "Look up direction must be non-zero and finite."
    );

    Vector4F forwardAxis = vectorNormalize3(direction);
    Vector4F rightAxis = vectorNormalize3(vectorCross3(up, forwardAxis));
    Vector4F upAxis = vectorCross3(forwardAxis, rightAxis);

    const Vector4F negPos = vectorNeg(position);
    const Vector4F posAxis = vectorSet(
        vectorDot3AsScalar(rightAxis, negPos),
        vectorDot3AsScalar(upAxis, negPos),
        vectorDot3AsScalar(forwardAxis, negPos)
    );

    detail::matrixTranspose3x3(rightAxis, upAxis, forwardAxis, rightAxis, upAxis, forwardAxis);
    return Matrix3x4F{ rightAxis, upAxis, forwardAxis, posAxis };
}

/// @brief Builds a left-handed affine world-to-view `Matrix3x4F` looking from `position` toward `location`.
[[nodiscard]] inline Matrix3x4F GP_SIMD_CALL
    viewLookAt(Vector4FArg position, Vector4FArg location, Vector4FArg up) noexcept
{
    return viewLookTo(position, vectorSub(location, position), up);
}

/// @brief Builds a left-handed 4x4 Reverse-Z perspective projection matrix (Z+ forward, clip-space Z: `1` near, `0`
/// far).
[[nodiscard]] inline Matrix4x4F GP_SIMD_CALL projPerspective(
    const gp::Float32 viewWidth,
    const gp::Float32 viewHeight,
    const gp::Float32 nearDistance,
    const gp::Float32 farDistance
) noexcept
{
    GP_ASSERT(viewWidth > 1.0e-8f, "View width must be positive.");
    GP_ASSERT(viewHeight > 1.0e-8f, "View height must be positive.");
    GP_ASSERT(nearDistance > 0.0f && farDistance > 0.0f, "Near and far distances must be positive.");
    GP_ASSERT((farDistance - nearDistance) > 1.0e-8f, "Near and far distances cannot be equal.");

    const gp::Float32 twoNear = nearDistance + nearDistance;
    const gp::Float32 scaledNear = nearDistance / (nearDistance - farDistance);

    return Matrix4x4F{ vectorSet(twoNear / viewWidth, 0.0f, 0.0f, 0.0f),
                       vectorSet(0.0f, twoNear / viewHeight, 0.0f, 0.0f),
                       vectorSet(0.0f, 0.0f, scaledNear, 1.0f),
                       vectorSet(0.0f, 0.0f, -scaledNear * farDistance, 0.0f) };
}

/// @brief Builds a left-handed 4x4 Reverse-Z perspective projection matrix from vertical FoV (radians) and aspect ratio
/// (clip-space Z: `1` near, `0` far).
[[nodiscard]] inline Matrix4x4F GP_SIMD_CALL projPerspectiveFov(
    const gp::Float32 fovAngleY,
    const gp::Float32 aspectRatio,
    const gp::Float32 nearDistance,
    const gp::Float32 farDistance
) noexcept
{
    GP_ASSERT(fovAngleY > 2.0e-8f, "FoV must be positive.");
    GP_ASSERT(aspectRatio > 1.0e-8f, "Aspect ratio must be positive.");
    GP_ASSERT(nearDistance > 0.0f && farDistance > 0.0f, "Near and far distances must be positive.");
    GP_ASSERT((farDistance - nearDistance) > 1.0e-8f, "Near and far distances cannot be equal.");

    gp::Float32 sinFov = 0.0f;
    gp::Float32 cosFov = 0.0f;
    scalarSinCos(fovAngleY * 0.5f, sinFov, cosFov);

    const gp::Float32 scaledHeight = cosFov / sinFov;
    const gp::Float32 scaledWidth = scaledHeight / aspectRatio;
    const gp::Float32 scaledNear = nearDistance / (nearDistance - farDistance);

    return Matrix4x4F{ vectorSet(scaledWidth, 0.0f, 0.0f, 0.0f),
                       vectorSet(0.0f, scaledHeight, 0.0f, 0.0f),
                       vectorSet(0.0f, 0.0f, scaledNear, 1.0f),
                       vectorSet(0.0f, 0.0f, -scaledNear * farDistance, 0.0f) };
}

/// @brief Builds a left-handed 4x4 Reverse-Z orthographic projection matrix (Z+ forward, clip-space Z: `1` near, `0`
/// far).
[[nodiscard]] inline Matrix4x4F GP_SIMD_CALL projOrthographic(
    const gp::Float32 viewWidth,
    const gp::Float32 viewHeight,
    const gp::Float32 nearDistance,
    const gp::Float32 farDistance
) noexcept
{
    GP_ASSERT(viewWidth > 1.0e-8f, "View width must be positive.");
    GP_ASSERT(viewHeight > 1.0e-8f, "View height must be positive.");
    GP_ASSERT(nearDistance > 0.0f && farDistance > 0.0f, "Near and far distances must be positive.");
    GP_ASSERT((farDistance - nearDistance) > 1.0e-8f, "Near and far distances cannot be equal.");

    const gp::Float32 invRange = 1.0f / (nearDistance - farDistance);
    return Matrix4x4F{ vectorSet(2.0f / viewWidth, 0.0f, 0.0f, 0.0f),
                       vectorSet(0.0f, 2.0f / viewHeight, 0.0f, 0.0f),
                       vectorSet(0.0f, 0.0f, invRange, 0.0f),
                       vectorSet(0.0f, 0.0f, -invRange * farDistance, 1.0f) };
}

}   // namespace gp::simd
