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
#include "maths/simd/transform/TransformCommon.hpp"   // IWYU pragma: keep
#include "maths/simd/vector/Vector4D.hpp"
#include "templates/NumericLimits.hpp"

namespace gp::simd
{

/// @brief Widening cast from `VQSF` to `VQSD`.
[[nodiscard]] GP_FORCEINLINE VQSD GP_SIMD_CALL vqsCast(VQSFArg input) noexcept
{
    return VQSD{ quatCast(input.rotation), vectorCast(input.translationAndScale) };
}

/// @brief Converts a `Matrix3x3D` rotation matrix into a `VQSD` (translation = 0, scale = 1).
[[nodiscard]] inline VQSD GP_SIMD_CALL vqsFromMatrix(Matrix3x3DArg input) noexcept
{
    return VQSD{ quatFromMatrix(input), vectorSet(0.0, 0.0, 0.0, 1.0) };
}

/// @brief Converts a `Matrix3x4D` into a `VQSD` (uniform scale extracted from basis length + determinant sign).
[[nodiscard]] inline VQSD GP_SIMD_CALL vqsFromMatrix(Matrix3x4DArg input) noexcept
{
    gp::Float64 scale = vectorLength3(input.xAxis);
    if (scale < 1.0e-12)
    {
        return VQSD{ quatIdentityD(), vectorSetW(input.wAxis, 0.0) };
    }

    Matrix3x3D rot = matrixRemoveScale(Matrix3x3D{ input.xAxis, input.yAxis, input.zAxis });
    if (scalarCast(matrixDeterminant(rot)) < 0.0)
    {
        rot.xAxis = vectorNeg(rot.xAxis);
        rot.yAxis = vectorNeg(rot.yAxis);
        rot.zAxis = vectorNeg(rot.zAxis);
        scale = -scale;
    }

    return VQSD{ quatFromMatrix(rot), vectorSetW(input.wAxis, scale) };
}

/// @brief Converts a `VQSD` into an affine `Matrix3x4D`.
[[nodiscard]] inline Matrix3x4D GP_SIMD_CALL matrixFromVQS(VQSDArg input) noexcept
{
    return matrixFromQuatTranslationScale(
        input.rotation, input.translationAndScale, vectorGetW(input.translationAndScale)
    );
}

/// @brief Returns the rotation quaternion of a `VQSD`.
[[nodiscard]] GP_FORCEINLINE QuatD GP_SIMD_CALL vqsGetRotation(VQSDArg input) noexcept
{
    return input.rotation;
}

/// @brief Returns the translation vector (`[xyz]`; `[w]` holds scale) of a `VQSD`.
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL vqsGetTranslation(VQSDArg input) noexcept
{
    return input.translationAndScale;
}

/// @brief Returns the uniform scale scalar of a `VQSD`.
[[nodiscard]] GP_FORCEINLINE gp::Float64 GP_SIMD_CALL vqsGetScale(VQSDArg input) noexcept
{
    return vectorGetW(input.translationAndScale);
}

/// @brief Composes two similarity transforms: `localToWorld = vqsMul(localToObject, objectToWorld)`.
[[nodiscard]] inline VQSD GP_SIMD_CALL vqsMul(VQSDArg lhs, VQSDArg rhs) noexcept
{
    const Vector4D rhsScale = vectorDupW(rhs.translationAndScale);
    const QuatD rotation = quatMul(lhs.rotation, rhs.rotation);
    const Vector4D translation =
        vectorAdd(quatMulVector3(vectorMul(lhs.translationAndScale, rhsScale), rhs.rotation), rhs.translationAndScale);
    const Vector4D scaleW = vectorMul(lhs.translationAndScale, rhs.translationAndScale);
    return VQSD{ rotation, vectorMix<Mix4::X, Mix4::Y, Mix4::Z, Mix4::D>(translation, scaleW) };
}

/// @brief Transforms a 3D point by a `VQSD`: `worldPoint = (point * scale) * rotation + translation`.
[[nodiscard]] inline Vector4D GP_SIMD_CALL vqsMulPoint3(Vector4DArg point, VQSDArg vqs) noexcept
{
    const Vector4D scale = vectorDupW(vqs.translationAndScale);
    return vectorAdd(quatMulVector3(vectorMul(scale, point), vqs.rotation), vqs.translationAndScale);
}

/// @brief Transforms a 3D direction vector by a `VQSD` (applies scale and rotation, ignores translation).
[[nodiscard]] inline Vector4D GP_SIMD_CALL vqsMulVector3(Vector4DArg vec3, VQSDArg vqs) noexcept
{
    const Vector4D scale = vectorDupW(vqs.translationAndScale);
    return quatMulVector3(vectorMul(scale, vec3), vqs.rotation);
}

/// @brief Returns the exact inverse of a similarity `VQSD` transform (undefined if scale is zero).
[[nodiscard]] inline VQSD GP_SIMD_CALL vqsInverse(VQSDArg input) noexcept
{
    const QuatD invRot = quatConjugate(input.rotation);
    const Vector4D invScaleW = vectorReciprocal(input.translationAndScale);
    const Vector4D invScale = vectorDupW(invScaleW);
    const Vector4D invTrans = vectorNeg(quatMulVector3(vectorMul(input.translationAndScale, invScale), invRot));
    return VQSD{ invRot, vectorMix<Mix4::X, Mix4::Y, Mix4::Z, Mix4::D>(invTrans, invScaleW) };
}

/// @brief Safely inverts a `VQSD`, substituting `fallbackScale` if `|scale| <= threshold`.
[[nodiscard]] inline VQSD GP_SIMD_CALL vqsInverse(
    VQSDArg input,
    const gp::Float64 fallbackScale,
    const gp::Float64 threshold = (gp::NumericLimits<gp::Float64>::min)()
) noexcept
{
    const QuatD invRot = quatConjugate(input.rotation);
    const Mask4D isZero = vectorLessEqual(vectorAbs(input.translationAndScale), vectorSet(threshold));
    const Vector4D safeScaleW = vectorSelect(isZero, vectorSet(fallbackScale), input.translationAndScale);
    const Vector4D invScaleW = vectorReciprocal(safeScaleW);
    const Vector4D invScale = vectorDupW(invScaleW);
    const Vector4D invTrans = vectorNeg(quatMulVector3(vectorMul(input.translationAndScale, invScale), invRot));
    return VQSD{ invRot, vectorMix<Mix4::X, Mix4::Y, Mix4::Z, Mix4::D>(invTrans, invScaleW) };
}

/// @brief Normalizes the rotation quaternion of a `VQSD`.
[[nodiscard]] GP_FORCEINLINE VQSD GP_SIMD_CALL vqsNormalize(VQSDArg input) noexcept
{
    return VQSD{ quatNormalize(input.rotation), input.translationAndScale };
}

/// @brief Component-wise linear interpolation (NLERP rotation + LERP translation & scale).
[[nodiscard]] GP_FORCEINLINE VQSD GP_SIMD_CALL vqsLerp(VQSDArg start, VQSDArg end, const gp::Float64 alpha) noexcept
{
    return VQSD{ quatLerp(start.rotation, end.rotation, alpha),
                 vectorLerp(start.translationAndScale, end.translationAndScale, alpha) };
}

/// @brief Spherical-linear interpolation (SLERP rotation + LERP translation & scale).
[[nodiscard]] GP_FORCEINLINE VQSD GP_SIMD_CALL vqsSlerp(VQSDArg start, VQSDArg end, const gp::Float64 alpha) noexcept
{
    return VQSD{ quatSlerp(start.rotation, end.rotation, alpha),
                 vectorLerp(start.translationAndScale, end.translationAndScale, alpha) };
}

/// @brief Returns `true` if `lhs` and `rhs` are within `threshold` component-wise.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL
    vqsNearEqual(VQSDArg lhs, VQSDArg rhs, const gp::Float64 threshold = 1.0e-5) noexcept
{
    return quatNearEqual(lhs.rotation, rhs.rotation, threshold) &&
           vectorAllNearEqual(lhs.translationAndScale, rhs.translationAndScale, threshold);
}

/// @brief Returns `true` if `input` is near identity within the specified tolerances.
[[nodiscard]] inline bool GP_SIMD_CALL vqsNearIdentity(
    VQSDArg input,
    const gp::Float64 thresholdAngle = 2.82729655e-7,
    const gp::Float64 thresholdTranslation = 1.0e-5,
    const gp::Float64 thresholdScale = 1.0e-5
) noexcept
{
    return quatNearIdentity(input.rotation, thresholdAngle) &&
           vectorAllNearEqual3(input.translationAndScale, vectorZeroD(), thresholdTranslation) &&
           scalarNearEqual(vqsGetScale(input), 1.0, thresholdScale);
}

/// @brief Returns `true` if rotation, translation, and scale are finite.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vqsIsFinite(VQSDArg input) noexcept
{
    return quatIsFinite(input.rotation) && vectorIsFinite(input.translationAndScale);
}

}   // namespace gp::simd
