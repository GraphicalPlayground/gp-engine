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
#include "templates/NumericLimits.hpp"

namespace gp::simd
{

/// @brief Widening cast from `VQVF` to `VQVD`.
[[nodiscard]] GP_FORCEINLINE VQVD GP_SIMD_CALL vqvCast(VQVFArg input) noexcept
{
    return VQVD{ quatCast(input.rotation), vectorCast(input.translation), vectorCast(input.scale) };
}

/// @brief Converts a `Matrix3x3D` pure rotation into a `VQVD` (translation = 0, scale = [1, 1, 1]).
[[nodiscard]] inline VQVD GP_SIMD_CALL vqvFromMatrix(Matrix3x3DArg input) noexcept
{
    return VQVD{ quatFromMatrix(input), vectorZeroD(), vectorSet(1.0) };
}

/// @brief Converts a `Matrix3x4D` into a `VQVD` (extracting translation, scale, and rotation).
[[nodiscard]] inline VQVD GP_SIMD_CALL vqvFromMatrix(Matrix3x4DArg input) noexcept
{
    const gp::Float64 sx = vectorLength3(input.xAxis);
    const gp::Float64 sy = vectorLength3(input.yAxis);
    const gp::Float64 sz = vectorLength3(input.zAxis);
    Vector4D scale = vectorSet(sx, sy, sz, 0.0);

    if (sx < 1.0e-12 && sy < 1.0e-12 && sz < 1.0e-12)
    {
        return VQVD{ quatIdentityD(), input.wAxis, scale };
    }

    Matrix3x3D rot = matrixRemoveScale(Matrix3x3D{ input.xAxis, input.yAxis, input.zAxis });
    if (scalarCast(matrixDeterminant(rot)) < 0.0)
    {
        rot.xAxis = vectorNeg(rot.xAxis);
        scale = vectorSetX(scale, -sx);
    }

    return VQVD{ quatFromMatrix(rot), input.wAxis, scale };
}

/// @brief Converts a `VQVD` into an affine `Matrix3x4D`.
[[nodiscard]] inline Matrix3x4D GP_SIMD_CALL matrixFromVQV(VQVDArg input) noexcept
{
    return matrixFromQuatTranslationScale(input.rotation, input.translation, input.scale);
}

/// @brief Composes two TRS transforms: `localToWorld = vqvMul(localToObject, objectToWorld)`.
/// @warning Discards shear when non-uniform scale is rotated; prefer `VQMD` or `Matrix3x4D` for exactness.
[[nodiscard]] inline VQVD GP_SIMD_CALL vqvMul(VQVDArg lhs, VQVDArg rhs) noexcept
{
    const Vector4D scale = vectorMul(lhs.scale, rhs.scale);
    const Vector4D minScale = vectorMin(lhs.scale, rhs.scale);
    if (vectorAnyLessThan3(minScale, vectorZeroD()))
    {
        const Matrix3x4D resMtx = matrixMul(matrixFromVQV(lhs), matrixFromVQV(rhs));
        const VQVD decomp = vqvFromMatrix(resMtx);
        return vqvSet(decomp.rotation, resMtx.wAxis, decomp.scale);
    }

    const QuatD rotation = quatMul(lhs.rotation, rhs.rotation);
    const Vector4D translation =
        vectorAdd(quatMulVector3(vectorMul(lhs.translation, rhs.scale), rhs.rotation), rhs.translation);
    return vqvSet(rotation, translation, scale);
}

/// @brief Transforms a 3D point by a `VQVD`: `worldPoint = (point * scale) * rotation + translation`.
[[nodiscard]] inline Vector4D GP_SIMD_CALL vqvMulPoint3(Vector4DArg point, VQVDArg vqv) noexcept
{
    return vectorAdd(quatMulVector3(vectorMul(vqv.scale, point), vqv.rotation), vqv.translation);
}

/// @brief Transforms a 3D direction vector by a `VQVD` (applies scale and rotation, ignores translation).
[[nodiscard]] inline Vector4D GP_SIMD_CALL vqvMulVector3(Vector4DArg vec3, VQVDArg vqv) noexcept
{
    return quatMulVector3(vectorMul(vqv.scale, vec3), vqv.rotation);
}

/// @brief Transforms a 3D point by the exact inverse of a `VQVD`: `((point - translation) * q*) / scale`.
[[nodiscard]] inline Vector4D GP_SIMD_CALL vqvInverseMulPoint3(Vector4DArg point, VQVDArg vqv) noexcept
{
    return vectorDiv(quatMulVector3(vectorSub(point, vqv.translation), quatConjugate(vqv.rotation)), vqv.scale);
}

/// @brief Safely transforms a 3D point by the inverse of a `VQVD`, substituting `fallbackScale` for near-zero lanes.
[[nodiscard]] inline Vector4D GP_SIMD_CALL vqvInverseMulPoint3(
    Vector4DArg point,
    VQVDArg vqv,
    Vector4DArg fallbackScale,
    const gp::Float64 threshold = (gp::NumericLimits<gp::Float64>::min)()
) noexcept
{
    const Mask4D isZero = vectorLessEqual(vectorAbs(vqv.scale), vectorSet(threshold));
    const Vector4D safeScale = vectorSelect(isZero, fallbackScale, vqv.scale);
    return vectorDiv(quatMulVector3(vectorSub(point, vqv.translation), quatConjugate(vqv.rotation)), safeScale);
}

/// @brief Normalizes the rotation quaternion of a `VQVD`.
[[nodiscard]] GP_FORCEINLINE VQVD GP_SIMD_CALL vqvNormalize(VQVDArg input) noexcept
{
    return vqvSet(quatNormalize(input.rotation), input.translation, input.scale);
}

/// @brief Component-wise linear interpolation (NLERP rotation + LERP translation & scale).
[[nodiscard]] GP_FORCEINLINE VQVD GP_SIMD_CALL vqvLerp(VQVDArg start, VQVDArg end, const gp::Float64 alpha) noexcept
{
    return vqvSet(
        quatLerp(start.rotation, end.rotation, alpha),
        vectorLerp(start.translation, end.translation, alpha),
        vectorLerp(start.scale, end.scale, alpha)
    );
}

/// @brief Spherical-linear interpolation (SLERP rotation + LERP translation & scale).
[[nodiscard]] GP_FORCEINLINE VQVD GP_SIMD_CALL vqvSlerp(VQVDArg start, VQVDArg end, const gp::Float64 alpha) noexcept
{
    return vqvSet(
        quatSlerp(start.rotation, end.rotation, alpha),
        vectorLerp(start.translation, end.translation, alpha),
        vectorLerp(start.scale, end.scale, alpha)
    );
}

/// @brief Returns `true` if `lhs` and `rhs` are within `threshold` component-wise.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL
    vqvNearEqual(VQVDArg lhs, VQVDArg rhs, const gp::Float64 threshold = 1.0e-5) noexcept
{
    return quatNearEqual(lhs.rotation, rhs.rotation, threshold) &&
           vectorAllNearEqual3(lhs.translation, rhs.translation, threshold) &&
           vectorAllNearEqual3(lhs.scale, rhs.scale, threshold);
}

/// @brief Returns `true` if `input` is near identity within the specified tolerances.
[[nodiscard]] inline bool GP_SIMD_CALL vqvNearIdentity(
    VQVDArg input,
    const gp::Float64 thresholdAngle = 2.82729655e-7,
    const gp::Float64 thresholdTranslation = 1.0e-5,
    const gp::Float64 thresholdScale = 1.0e-5
) noexcept
{
    return quatNearIdentity(input.rotation, thresholdAngle) &&
           vectorAllNearEqual3(input.translation, vectorZeroD(), thresholdTranslation) &&
           vectorAllNearEqual3(input.scale, vectorSet(1.0), thresholdScale);
}

/// @brief Returns `true` if rotation, translation, and scale are finite.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vqvIsFinite(VQVDArg input) noexcept
{
    return quatIsFinite(input.rotation) && vectorIsFinite3(input.translation) && vectorIsFinite3(input.scale);
}

}   // namespace gp::simd
