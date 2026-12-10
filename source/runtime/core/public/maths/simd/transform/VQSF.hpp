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
#include "maths/simd/transform/TransformCommon.hpp"   // IWYU pragma: keep
#include "maths/simd/vector/Vector4F.hpp"
#include "templates/NumericLimits.hpp"

namespace gp::simd
{

/// @brief Narrowing cast from `VQSD` to `VQSF`.
[[nodiscard]] GP_FORCEINLINE VQSF GP_SIMD_CALL vqsCast(VQSDArg input) noexcept
{
    return VQSF{ quatCast(input.rotation), vectorCast(input.translationAndScale) };
}

/// @brief Converts a `Matrix3x3F` rotation matrix into a `VQSF` (translation = 0, scale = 1).
[[nodiscard]] inline VQSF GP_SIMD_CALL vqsFromMatrix(Matrix3x3FArg input) noexcept
{
    return VQSF{ quatFromMatrix(input), vectorSet(0.0f, 0.0f, 0.0f, 1.0f) };
}

/// @brief Converts a `Matrix3x4F` into a `VQSF` (uniform scale extracted from basis length + determinant sign).
[[nodiscard]] inline VQSF GP_SIMD_CALL vqsFromMatrix(Matrix3x4FArg input) noexcept
{
    gp::Float32 scale = vectorLength3(input.xAxis);
    if (scale < 1.0e-8f)
    {
        return VQSF{ quatIdentityF(), vectorSetW(input.wAxis, 0.0f) };
    }

    Matrix3x3F rot = matrixRemoveScale(Matrix3x3F{ input.xAxis, input.yAxis, input.zAxis });
    if (scalarCast(matrixDeterminant(rot)) < 0.0f)
    {
        rot.xAxis = vectorNeg(rot.xAxis);
        rot.yAxis = vectorNeg(rot.yAxis);
        rot.zAxis = vectorNeg(rot.zAxis);
        scale = -scale;
    }

    return VQSF{ quatFromMatrix(rot), vectorSetW(input.wAxis, scale) };
}

/// @brief Converts a `VQSF` into an affine `Matrix3x4F`.
[[nodiscard]] inline Matrix3x4F GP_SIMD_CALL matrixFromVQS(VQSFArg input) noexcept
{
    return matrixFromQuatTranslationScale(
        input.rotation, input.translationAndScale, vectorGetW(input.translationAndScale)
    );
}

/// @brief Returns the rotation quaternion of a `VQSF`.
[[nodiscard]] GP_FORCEINLINE QuatF GP_SIMD_CALL vqsGetRotation(VQSFArg input) noexcept
{
    return input.rotation;
}

/// @brief Returns the translation vector (`[xyz]`; `[w]` holds scale) of a `VQSF`.
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL vqsGetTranslation(VQSFArg input) noexcept
{
    return input.translationAndScale;
}

/// @brief Returns the uniform scale scalar of a `VQSF`.
[[nodiscard]] GP_FORCEINLINE gp::Float32 GP_SIMD_CALL vqsGetScale(VQSFArg input) noexcept
{
    return vectorGetW(input.translationAndScale);
}

/// @brief Composes two similarity transforms: `localToWorld = vqsMul(localToObject, objectToWorld)`.
[[nodiscard]] inline VQSF GP_SIMD_CALL vqsMul(VQSFArg lhs, VQSFArg rhs) noexcept
{
    const Vector4F rhsScale = vectorDupW(rhs.translationAndScale);
    const QuatF rotation = quatMul(lhs.rotation, rhs.rotation);
    const Vector4F translation =
        vectorAdd(quatMulVector3(vectorMul(lhs.translationAndScale, rhsScale), rhs.rotation), rhs.translationAndScale);
    const Vector4F scaleW = vectorMul(lhs.translationAndScale, rhs.translationAndScale);
    return VQSF{ rotation, vectorMix<Mix4::X, Mix4::Y, Mix4::Z, Mix4::D>(translation, scaleW) };
}

/// @brief Transforms a 3D point by a `VQSF`: `worldPoint = (point * scale) * rotation + translation`.
[[nodiscard]] inline Vector4F GP_SIMD_CALL vqsMulPoint3(Vector4FArg point, VQSFArg vqs) noexcept
{
    const Vector4F scale = vectorDupW(vqs.translationAndScale);
    return vectorAdd(quatMulVector3(vectorMul(scale, point), vqs.rotation), vqs.translationAndScale);
}

/// @brief Transforms a 3D direction vector by a `VQSF` (applies scale and rotation, ignores translation).
[[nodiscard]] inline Vector4F GP_SIMD_CALL vqsMulVector3(Vector4FArg vec3, VQSFArg vqs) noexcept
{
    const Vector4F scale = vectorDupW(vqs.translationAndScale);
    return quatMulVector3(vectorMul(scale, vec3), vqs.rotation);
}

/// @brief Returns the exact inverse of a similarity `VQSF` transform (undefined if scale is zero).
[[nodiscard]] inline VQSF GP_SIMD_CALL vqsInverse(VQSFArg input) noexcept
{
    const QuatF invRot = quatConjugate(input.rotation);
    const Vector4F invScaleW = vectorReciprocal(input.translationAndScale);
    const Vector4F invScale = vectorDupW(invScaleW);
    const Vector4F invTrans = vectorNeg(quatMulVector3(vectorMul(input.translationAndScale, invScale), invRot));
    return VQSF{ invRot, vectorMix<Mix4::X, Mix4::Y, Mix4::Z, Mix4::D>(invTrans, invScaleW) };
}

/// @brief Safely inverts a `VQSF`, substituting `fallbackScale` if `|scale| <= threshold`.
[[nodiscard]] inline VQSF GP_SIMD_CALL vqsInverse(
    VQSFArg input,
    const gp::Float32 fallbackScale,
    const gp::Float32 threshold = (gp::NumericLimits<gp::Float32>::min)()
) noexcept
{
    const QuatF invRot = quatConjugate(input.rotation);
    const Mask4F isZero = vectorLessEqual(vectorAbs(input.translationAndScale), vectorSet(threshold));
    const Vector4F safeScaleW = vectorSelect(isZero, vectorSet(fallbackScale), input.translationAndScale);
    const Vector4F invScaleW = vectorReciprocal(safeScaleW);
    const Vector4F invScale = vectorDupW(invScaleW);
    const Vector4F invTrans = vectorNeg(quatMulVector3(vectorMul(input.translationAndScale, invScale), invRot));
    return VQSF{ invRot, vectorMix<Mix4::X, Mix4::Y, Mix4::Z, Mix4::D>(invTrans, invScaleW) };
}

/// @brief Normalizes the rotation quaternion of a `VQSF`.
[[nodiscard]] GP_FORCEINLINE VQSF GP_SIMD_CALL vqsNormalize(VQSFArg input) noexcept
{
    return VQSF{ quatNormalize(input.rotation), input.translationAndScale };
}

/// @brief Component-wise linear interpolation (NLERP rotation + LERP translation & scale).
[[nodiscard]] GP_FORCEINLINE VQSF GP_SIMD_CALL vqsLerp(VQSFArg start, VQSFArg end, const gp::Float32 alpha) noexcept
{
    return VQSF{ quatLerp(start.rotation, end.rotation, alpha),
                 vectorLerp(start.translationAndScale, end.translationAndScale, alpha) };
}

/// @brief Spherical-linear interpolation (SLERP rotation + LERP translation & scale).
[[nodiscard]] GP_FORCEINLINE VQSF GP_SIMD_CALL vqsSlerp(VQSFArg start, VQSFArg end, const gp::Float32 alpha) noexcept
{
    return VQSF{ quatSlerp(start.rotation, end.rotation, alpha),
                 vectorLerp(start.translationAndScale, end.translationAndScale, alpha) };
}

/// @brief Returns `true` if `lhs` and `rhs` are within `threshold` component-wise.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL
    vqsNearEqual(VQSFArg lhs, VQSFArg rhs, const gp::Float32 threshold = 1.0e-5f) noexcept
{
    return quatNearEqual(lhs.rotation, rhs.rotation, threshold) &&
           vectorAllNearEqual(lhs.translationAndScale, rhs.translationAndScale, threshold);
}

/// @brief Returns `true` if `input` is near identity within the specified tolerances.
[[nodiscard]] inline bool GP_SIMD_CALL vqsNearIdentity(
    VQSFArg input,
    const gp::Float32 thresholdAngle = 0.00284714461f,
    const gp::Float32 thresholdTranslation = 1.0e-5f,
    const gp::Float32 thresholdScale = 1.0e-5f
) noexcept
{
    return quatNearIdentity(input.rotation, thresholdAngle) &&
           vectorAllNearEqual3(input.translationAndScale, vectorZeroF(), thresholdTranslation) &&
           scalarNearEqual(vqsGetScale(input), 1.0f, thresholdScale);
}

/// @brief Returns `true` if rotation, translation, and scale are finite.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vqsIsFinite(VQSFArg input) noexcept
{
    return quatIsFinite(input.rotation) && vectorIsFinite(input.translationAndScale);
}

}   // namespace gp::simd
