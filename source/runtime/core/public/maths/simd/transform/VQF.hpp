// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "maths/simd/matrix/Matrix3x3F.hpp"
#include "maths/simd/matrix/Matrix3x4F.hpp"
#include "maths/simd/quat/QuatF.hpp"
#include "maths/simd/SimdArg.hpp"
#include "maths/simd/SimdConfig.hpp"
#include "maths/simd/SimdTypes.hpp"
#include "maths/simd/transform/TransformCommon.hpp"
#include "maths/simd/vector/Vector4F.hpp"

namespace gp::simd
{

/// @brief Narrowing cast from `VQD` to `VQF`.
[[nodiscard]] GP_FORCEINLINE VQF GP_SIMD_CALL vqCast(VQDArg input) noexcept
{
    return VQF{ quatCast(input.rotation), vectorCast(input.translation) };
}

/// @brief Converts a `Matrix3x3F` rotation matrix into a `VQF` with zero translation.
[[nodiscard]] inline VQF GP_SIMD_CALL vqFromMatrix(Matrix3x3FArg input) noexcept
{
    return VQF{ quatFromMatrix(input), vectorZeroF() };
}

/// @brief Converts a `Matrix3x4F` into a `VQF` (scale is stripped from the basis axes).
[[nodiscard]] inline VQF GP_SIMD_CALL vqFromMatrix(Matrix3x4FArg input) noexcept
{
    const Matrix3x3F rot = matrixRemoveScale(Matrix3x3F{ input.xAxis, input.yAxis, input.zAxis });
    return VQF{ quatFromMatrix(rot), input.wAxis };
}

/// @brief Converts a `VQF` into an affine `Matrix3x4F`.
[[nodiscard]] inline Matrix3x4F GP_SIMD_CALL matrixFromVQ(VQFArg input) noexcept
{
    return matrixFromQuatTranslation(input.rotation, input.translation);
}

/// @brief Composes two rigid transforms: `localToWorld = vqMul(localToObject, objectToWorld)`.
[[nodiscard]] inline VQF GP_SIMD_CALL vqMul(VQFArg lhs, VQFArg rhs) noexcept
{
    const QuatF rotation = quatMul(lhs.rotation, rhs.rotation);
    const Vector4F translation = vectorAdd(quatMulVector3(lhs.translation, rhs.rotation), rhs.translation);
    return vqSet(rotation, translation);
}

/// @brief Transforms a 3D point by a `VQF`: `worldPoint = point * rotation + translation`.
[[nodiscard]] inline Vector4F GP_SIMD_CALL vqMulPoint3(Vector4FArg point, VQFArg vq) noexcept
{
    return vectorAdd(quatMulVector3(point, vq.rotation), vq.translation);
}

/// @brief Transforms a 3D direction vector by a `VQF` (ignores translation).
[[nodiscard]] inline Vector4F GP_SIMD_CALL vqMulVector3(Vector4FArg vec3, VQFArg vq) noexcept
{
    return quatMulVector3(vec3, vq.rotation);
}

/// @brief Returns the exact inverse of a rigid `VQF` transform.
[[nodiscard]] inline VQF GP_SIMD_CALL vqInverse(VQFArg input) noexcept
{
    const QuatF invRot = quatConjugate(input.rotation);
    const Vector4F invTrans = vectorNeg(quatMulVector3(input.translation, invRot));
    return vqSet(invRot, invTrans);
}

/// @brief Normalizes the rotation quaternion of a `VQF`.
[[nodiscard]] GP_FORCEINLINE VQF GP_SIMD_CALL vqNormalize(VQFArg input) noexcept
{
    return vqSet(quatNormalize(input.rotation), input.translation);
}

/// @brief Component-wise linear interpolation (NLERP rotation + LERP translation).
[[nodiscard]] GP_FORCEINLINE VQF GP_SIMD_CALL vqLerp(VQFArg start, VQFArg end, const gp::Float32 alpha) noexcept
{
    return vqSet(quatLerp(start.rotation, end.rotation, alpha), vectorLerp(start.translation, end.translation, alpha));
}

/// @brief Spherical-linear interpolation (SLERP rotation + LERP translation).
[[nodiscard]] GP_FORCEINLINE VQF GP_SIMD_CALL vqSlerp(VQFArg start, VQFArg end, const gp::Float32 alpha) noexcept
{
    return vqSet(quatSlerp(start.rotation, end.rotation, alpha), vectorLerp(start.translation, end.translation, alpha));
}

/// @brief Returns `true` if `lhs` and `rhs` are within `threshold` component-wise.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL
    vqNearEqual(VQFArg lhs, VQFArg rhs, const gp::Float32 threshold = 1.0e-5f) noexcept
{
    return quatNearEqual(lhs.rotation, rhs.rotation, threshold) &&
           vectorAllNearEqual3(lhs.translation, rhs.translation, threshold);
}

/// @brief Returns `true` if `input` is near identity within the specified tolerances.
[[nodiscard]] inline bool GP_SIMD_CALL vqNearIdentity(
    VQFArg input, const gp::Float32 thresholdAngle = 0.00284714461f, const gp::Float32 thresholdTranslation = 1.0e-5f
) noexcept
{
    return quatNearIdentity(input.rotation, thresholdAngle) &&
           vectorAllNearEqual3(input.translation, vectorZeroF(), thresholdTranslation);
}

/// @brief Returns `true` if rotation and translation are finite.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vqIsFinite(VQFArg input) noexcept
{
    return quatIsFinite(input.rotation) && vectorIsFinite3(input.translation);
}

}   // namespace gp::simd
