// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "maths/simd/matrix/Matrix3x3D.hpp"
#include "maths/simd/matrix/Matrix3x4D.hpp"
#include "maths/simd/quat/QuatD.hpp"
#include "maths/simd/SimdArg.hpp"
#include "maths/simd/SimdConfig.hpp"
#include "maths/simd/SimdTypes.hpp"
#include "maths/simd/transform/TransformCommon.hpp"
#include "maths/simd/vector/Vector4D.hpp"

namespace gp::simd
{

/// @brief Widening cast from `VQF` to `VQD`.
[[nodiscard]] GP_FORCEINLINE VQD GP_SIMD_CALL vqCast(VQFArg input) noexcept
{
    return VQD{ quatCast(input.rotation), vectorCast(input.translation) };
}

/// @brief Converts a `Matrix3x3D` rotation matrix into a `VQD` with zero translation.
[[nodiscard]] inline VQD GP_SIMD_CALL vqFromMatrix(Matrix3x3DArg input) noexcept
{
    return VQD{ quatFromMatrix(input), vectorZeroD() };
}

/// @brief Converts a `Matrix3x4D` into a `VQD` (scale is stripped from the basis axes).
[[nodiscard]] inline VQD GP_SIMD_CALL vqFromMatrix(Matrix3x4DArg input) noexcept
{
    const Matrix3x3D rot = matrixRemoveScale(Matrix3x3D{ input.xAxis, input.yAxis, input.zAxis });
    return VQD{ quatFromMatrix(rot), input.wAxis };
}

/// @brief Converts a `VQD` into an affine `Matrix3x4D`.
[[nodiscard]] inline Matrix3x4D GP_SIMD_CALL matrixFromVQ(VQDArg input) noexcept
{
    return matrixFromQuatTranslation(input.rotation, input.translation);
}

/// @brief Composes two rigid transforms: `localToWorld = vqMul(localToObject, objectToWorld)`.
[[nodiscard]] inline VQD GP_SIMD_CALL vqMul(VQDArg lhs, VQDArg rhs) noexcept
{
    const QuatD rotation = quatMul(lhs.rotation, rhs.rotation);
    const Vector4D translation = vectorAdd(quatMulVector3(lhs.translation, rhs.rotation), rhs.translation);
    return vqSet(rotation, translation);
}

/// @brief Transforms a 3D point by a `VQD`: `worldPoint = point * rotation + translation`.
[[nodiscard]] inline Vector4D GP_SIMD_CALL vqMulPoint3(Vector4DArg point, VQDArg vq) noexcept
{
    return vectorAdd(quatMulVector3(point, vq.rotation), vq.translation);
}

/// @brief Transforms a 3D direction vector by a `VQD` (ignores translation).
[[nodiscard]] inline Vector4D GP_SIMD_CALL vqMulVector3(Vector4DArg vec3, VQDArg vq) noexcept
{
    return quatMulVector3(vec3, vq.rotation);
}

/// @brief Returns the exact inverse of a rigid `VQD` transform.
[[nodiscard]] inline VQD GP_SIMD_CALL vqInverse(VQDArg input) noexcept
{
    const QuatD invRot = quatConjugate(input.rotation);
    const Vector4D invTrans = vectorNeg(quatMulVector3(input.translation, invRot));
    return vqSet(invRot, invTrans);
}

/// @brief Normalizes the rotation quaternion of a `VQD`.
[[nodiscard]] GP_FORCEINLINE VQD GP_SIMD_CALL vqNormalize(VQDArg input) noexcept
{
    return vqSet(quatNormalize(input.rotation), input.translation);
}

/// @brief Component-wise linear interpolation (NLERP rotation + LERP translation).
[[nodiscard]] GP_FORCEINLINE VQD GP_SIMD_CALL vqLerp(VQDArg start, VQDArg end, const gp::Float64 alpha) noexcept
{
    return vqSet(quatLerp(start.rotation, end.rotation, alpha), vectorLerp(start.translation, end.translation, alpha));
}

/// @brief Spherical-linear interpolation (SLERP rotation + LERP translation).
[[nodiscard]] GP_FORCEINLINE VQD GP_SIMD_CALL vqSlerp(VQDArg start, VQDArg end, const gp::Float64 alpha) noexcept
{
    return vqSet(quatSlerp(start.rotation, end.rotation, alpha), vectorLerp(start.translation, end.translation, alpha));
}

/// @brief Returns `true` if `lhs` and `rhs` are within `threshold` component-wise.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL
    vqNearEqual(VQDArg lhs, VQDArg rhs, const gp::Float64 threshold = 1.0e-5) noexcept
{
    return quatNearEqual(lhs.rotation, rhs.rotation, threshold) &&
           vectorAllNearEqual3(lhs.translation, rhs.translation, threshold);
}

/// @brief Returns `true` if `input` is near identity within the specified tolerances.
[[nodiscard]] inline bool GP_SIMD_CALL vqNearIdentity(
    VQDArg input, const gp::Float64 thresholdAngle = 2.82729655e-7, const gp::Float64 thresholdTranslation = 1.0e-5
) noexcept
{
    return quatNearIdentity(input.rotation, thresholdAngle) &&
           vectorAllNearEqual3(input.translation, vectorZeroD(), thresholdTranslation);
}

/// @brief Returns `true` if rotation and translation are finite.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vqIsFinite(VQDArg input) noexcept
{
    return quatIsFinite(input.rotation) && vectorIsFinite3(input.translation);
}

}   // namespace gp::simd
