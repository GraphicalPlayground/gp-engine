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
#include "templates/NumericLimits.hpp"

namespace gp::simd
{

/// @brief Narrowing cast from `VQVD` to `VQVF`.
[[nodiscard]] GP_FORCEINLINE VQVF GP_SIMD_CALL vqvCast(VQVDArg input) noexcept
{
    return VQVF{ quatCast(input.rotation), vectorCast(input.translation), vectorCast(input.scale) };
}

/// @brief Converts a `Matrix3x3F` pure rotation into a `VQVF` (translation = 0, scale = [1, 1, 1]).
[[nodiscard]] inline VQVF GP_SIMD_CALL vqvFromMatrix(Matrix3x3FArg input) noexcept
{
    return VQVF{ quatFromMatrix(input), vectorZeroF(), vectorSet(1.0f) };
}

/// @brief Converts a `Matrix3x4F` into a `VQVF` (extracting translation, scale, and rotation).
[[nodiscard]] inline VQVF GP_SIMD_CALL vqvFromMatrix(Matrix3x4FArg input) noexcept
{
    const gp::Float32 sx = vectorLength3(input.xAxis);
    const gp::Float32 sy = vectorLength3(input.yAxis);
    const gp::Float32 sz = vectorLength3(input.zAxis);
    Vector4F scale = vectorSet(sx, sy, sz, 0.0f);

    if (sx < 1.0e-8f && sy < 1.0e-8f && sz < 1.0e-8f)
    {
        return VQVF{ quatIdentityF(), input.wAxis, scale };
    }

    Matrix3x3F rot = matrixRemoveScale(Matrix3x3F{ input.xAxis, input.yAxis, input.zAxis });
    if (scalarCast(matrixDeterminant(rot)) < 0.0f)
    {
        rot.xAxis = vectorNeg(rot.xAxis);
        scale = vectorSetX(scale, -sx);
    }

    return VQVF{ quatFromMatrix(rot), input.wAxis, scale };
}

/// @brief Converts a `VQVF` into an affine `Matrix3x4F`.
[[nodiscard]] inline Matrix3x4F GP_SIMD_CALL matrixFromVQV(VQVFArg input) noexcept
{
    return matrixFromQuatTranslationScale(input.rotation, input.translation, input.scale);
}

/// @brief Composes two TRS transforms: `localToWorld = vqvMul(localToObject, objectToWorld)`.
/// @warning Discards shear when non-uniform scale is rotated; prefer `VQMF` or `Matrix3x4F` for exactness.
[[nodiscard]] inline VQVF GP_SIMD_CALL vqvMul(VQVFArg lhs, VQVFArg rhs) noexcept
{
    const Vector4F scale = vectorMul(lhs.scale, rhs.scale);
    const Vector4F minScale = vectorMin(lhs.scale, rhs.scale);
    if (vectorAnyLessThan3(minScale, vectorZeroF()))
    {
        const Matrix3x4F resMtx = matrixMul(matrixFromVQV(lhs), matrixFromVQV(rhs));
        const VQVF decomp = vqvFromMatrix(resMtx);
        return vqvSet(decomp.rotation, resMtx.wAxis, decomp.scale);
    }

    const QuatF rotation = quatMul(lhs.rotation, rhs.rotation);
    const Vector4F translation =
        vectorAdd(quatMulVector3(vectorMul(lhs.translation, rhs.scale), rhs.rotation), rhs.translation);
    return vqvSet(rotation, translation, scale);
}

/// @brief Transforms a 3D point by a `VQVF`: `worldPoint = (point * scale) * rotation + translation`.
[[nodiscard]] inline Vector4F GP_SIMD_CALL vqvMulPoint3(Vector4FArg point, VQVFArg vqv) noexcept
{
    return vectorAdd(quatMulVector3(vectorMul(vqv.scale, point), vqv.rotation), vqv.translation);
}

/// @brief Transforms a 3D direction vector by a `VQVF` (applies scale and rotation, ignores translation).
[[nodiscard]] inline Vector4F GP_SIMD_CALL vqvMulVector3(Vector4FArg vec3, VQVFArg vqv) noexcept
{
    return quatMulVector3(vectorMul(vqv.scale, vec3), vqv.rotation);
}

/// @brief Transforms a 3D point by the exact inverse of a `VQVF`: `((point - translation) * q*) / scale`.
[[nodiscard]] inline Vector4F GP_SIMD_CALL vqvInverseMulPoint3(Vector4FArg point, VQVFArg vqv) noexcept
{
    return vectorDiv(quatMulVector3(vectorSub(point, vqv.translation), quatConjugate(vqv.rotation)), vqv.scale);
}

/// @brief Safely transforms a 3D point by the inverse of a `VQVF`, substituting `fallbackScale` for near-zero lanes.
[[nodiscard]] inline Vector4F GP_SIMD_CALL vqvInverseMulPoint3(
    Vector4FArg point,
    VQVFArg vqv,
    Vector4FArg fallbackScale,
    const gp::Float32 threshold = (gp::NumericLimits<gp::Float32>::min)()
) noexcept
{
    const Mask4F isZero = vectorLessEqual(vectorAbs(vqv.scale), vectorSet(threshold));
    const Vector4F safeScale = vectorSelect(isZero, fallbackScale, vqv.scale);
    return vectorDiv(quatMulVector3(vectorSub(point, vqv.translation), quatConjugate(vqv.rotation)), safeScale);
}

/// @brief Normalizes the rotation quaternion of a `VQVF`.
[[nodiscard]] GP_FORCEINLINE VQVF GP_SIMD_CALL vqvNormalize(VQVFArg input) noexcept
{
    return vqvSet(quatNormalize(input.rotation), input.translation, input.scale);
}

/// @brief Component-wise linear interpolation (NLERP rotation + LERP translation & scale).
[[nodiscard]] GP_FORCEINLINE VQVF GP_SIMD_CALL vqvLerp(VQVFArg start, VQVFArg end, const gp::Float32 alpha) noexcept
{
    return vqvSet(
        quatLerp(start.rotation, end.rotation, alpha),
        vectorLerp(start.translation, end.translation, alpha),
        vectorLerp(start.scale, end.scale, alpha)
    );
}

/// @brief Spherical-linear interpolation (SLERP rotation + LERP translation & scale).
[[nodiscard]] GP_FORCEINLINE VQVF GP_SIMD_CALL vqvSlerp(VQVFArg start, VQVFArg end, const gp::Float32 alpha) noexcept
{
    return vqvSet(
        quatSlerp(start.rotation, end.rotation, alpha),
        vectorLerp(start.translation, end.translation, alpha),
        vectorLerp(start.scale, end.scale, alpha)
    );
}

/// @brief Returns `true` if `lhs` and `rhs` are within `threshold` component-wise.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL
    vqvNearEqual(VQVFArg lhs, VQVFArg rhs, const gp::Float32 threshold = 1.0e-5f) noexcept
{
    return quatNearEqual(lhs.rotation, rhs.rotation, threshold) &&
           vectorAllNearEqual3(lhs.translation, rhs.translation, threshold) &&
           vectorAllNearEqual3(lhs.scale, rhs.scale, threshold);
}

/// @brief Returns `true` if `input` is near identity within the specified tolerances.
[[nodiscard]] inline bool GP_SIMD_CALL vqvNearIdentity(
    VQVFArg input,
    const gp::Float32 thresholdAngle = 0.00284714461f,
    const gp::Float32 thresholdTranslation = 1.0e-5f,
    const gp::Float32 thresholdScale = 1.0e-5f
) noexcept
{
    return quatNearIdentity(input.rotation, thresholdAngle) &&
           vectorAllNearEqual3(input.translation, vectorZeroF(), thresholdTranslation) &&
           vectorAllNearEqual3(input.scale, vectorSet(1.0f), thresholdScale);
}

/// @brief Returns `true` if rotation, translation, and scale are finite.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vqvIsFinite(VQVFArg input) noexcept
{
    return quatIsFinite(input.rotation) && vectorIsFinite3(input.translation) && vectorIsFinite3(input.scale);
}

}   // namespace gp::simd
