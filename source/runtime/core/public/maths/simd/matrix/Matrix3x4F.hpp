// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "maths/simd/matrix/Matrix3x3F.hpp"
#include "maths/simd/matrix/MatrixCommon.hpp"
#include "maths/simd/quat/QuatF.hpp"   // IWYU pragma: keep
#include "maths/simd/SimdArg.hpp"
#include "maths/simd/SimdConfig.hpp"
#include "maths/simd/SimdTypes.hpp"
#include "maths/simd/vector/Vector4F.hpp"
#include "templates/NumericLimits.hpp"

namespace gp::simd
{

/// @brief Converts a `Matrix3x3F` rotation/scale into a `Matrix3x4F` with zero translation.
/// @param[in] rotation Rotation quaternion or matrix.
/// @return Resulting SIMD matrix.
[[nodiscard]] GP_FORCEINLINE Matrix3x4F GP_SIMD_CALL matrixFromRotation(Matrix3x3FArg rotation) noexcept
{
    return Matrix3x4F{ rotation.xAxis, rotation.yAxis, rotation.zAxis, vectorZeroF() };
}

/// @brief Builds a `Matrix3x4F` from a unit rotation quaternion and 3D translation.
/// @param[in] quat Unit rotation quaternion.
/// @param[in] translation 3D translation SIMD vector.
/// @return Resulting SIMD quaternion.
[[nodiscard]] inline Matrix3x4F GP_SIMD_CALL matrixFromQuatTranslation(QuatFArg quat, Vector4FArg translation) noexcept
{
    const Matrix3x3F rot = matrixFromQuat(quat);
    return Matrix3x4F{ rot.xAxis, rot.yAxis, rot.zAxis, translation };
}

/// @brief Builds a `Matrix3x4F` from a unit rotation quaternion, 3D translation, and uniform scale.
/// @param[in] quat Unit rotation quaternion.
/// @param[in] translation 3D translation SIMD vector.
/// @param[in] scale 3D scale SIMD vector.
/// @return Resulting SIMD quaternion.
[[nodiscard]] inline Matrix3x4F GP_SIMD_CALL
    matrixFromQuatTranslationScale(QuatFArg quat, Vector4FArg translation, const gp::Float32 scale) noexcept
{
    const Matrix3x3F rot = matrixFromQuat(quat);
    const Vector4F scaleV = vectorSet(scale);
    return Matrix3x4F{
        vectorMul(rot.xAxis, scaleV), vectorMul(rot.yAxis, scaleV), vectorMul(rot.zAxis, scaleV), translation
    };
}

/// @brief Builds a `Matrix3x4F` from a unit rotation quaternion, 3D translation, and non-uniform 3D scale.
/// @param[in] quat Unit rotation quaternion.
/// @param[in] translation 3D translation SIMD vector.
/// @param[in] scale 3D scale SIMD vector.
/// @return Resulting SIMD quaternion.
[[nodiscard]] inline Matrix3x4F GP_SIMD_CALL
    matrixFromQuatTranslationScale(QuatFArg quat, Vector4FArg translation, Vector4FArg scale) noexcept
{
    const Matrix3x3F rot = matrixFromQuat(quat);
    return Matrix3x4F{ vectorMul(rot.xAxis, vectorDupX(scale)),
                       vectorMul(rot.yAxis, vectorDupY(scale)),
                       vectorMul(rot.zAxis, vectorDupZ(scale)),
                       translation };
}

/// @brief Returns the forward basis axis (`zAxis`, default Z+).
/// @param[in] input Input SIMD matrix.
/// @return Resulting SIMD vector.
[[nodiscard]] GP_FORCEINLINE constexpr Vector4F GP_SIMD_CALL matrixGetCoordForward(Matrix3x4FArg input) noexcept
{
    return input.zAxis;
}

/// @brief Returns the up basis axis (`yAxis`, default Y+).
/// @param[in] input Input SIMD matrix.
/// @return Resulting SIMD vector.
[[nodiscard]] GP_FORCEINLINE constexpr Vector4F GP_SIMD_CALL matrixGetCoordUp(Matrix3x4FArg input) noexcept
{
    return input.yAxis;
}

/// @brief Returns the cross/right basis axis (`xAxis`, default X+).
/// @param[in] input Input SIMD matrix.
/// @return Resulting SIMD vector.
[[nodiscard]] GP_FORCEINLINE constexpr Vector4F GP_SIMD_CALL matrixGetCoordCross(Matrix3x4FArg input) noexcept
{
    return input.xAxis;
}

/// @brief Returns the translation/position axis (`wAxis`).
/// @param[in] input Input SIMD matrix.
/// @return Resulting SIMD vector.
[[nodiscard]] GP_FORCEINLINE constexpr Vector4F GP_SIMD_CALL matrixGetCoordPosition(Matrix3x4FArg input) noexcept
{
    return input.wAxis;
}

/// @brief Returns the requested axis of a `Matrix3x4F`.
/// @param[in] input Input SIMD matrix.
/// @param[in] axis Target matrix row/axis selector.
/// @return Resulting SIMD vector.
[[nodiscard]] GP_FORCEINLINE constexpr Vector4F GP_SIMD_CALL
    matrixGetAxis(Matrix3x4FArg input, const Axis4 axis) noexcept
{
    return axis == Axis4::X ? input.xAxis
                            : (axis == Axis4::Y ? input.yAxis : (axis == Axis4::Z ? input.zAxis : input.wAxis));
}

/// @brief Returns a copy of `input` with the specified axis replaced.
/// @param[in] input Input SIMD matrix.
/// @param[in] axisValue Replacement axis SIMD vector.
/// @param[in] axis Target matrix row/axis selector.
/// @return Resulting SIMD matrix.
[[nodiscard]] inline Matrix3x4F GP_SIMD_CALL
    matrixSetAxis(Matrix3x4FArg input, Vector4FArg axisValue, const Axis4 axis) noexcept
{
    switch (axis)
    {
    default:
    case Axis4::X:
        return Matrix3x4F{ axisValue, input.yAxis, input.zAxis, input.wAxis };
    case Axis4::Y:
        return Matrix3x4F{ input.xAxis, axisValue, input.zAxis, input.wAxis };
    case Axis4::Z:
        return Matrix3x4F{ input.xAxis, input.yAxis, axisValue, input.wAxis };
    case Axis4::W:
        return Matrix3x4F{ input.xAxis, input.yAxis, input.zAxis, axisValue };
    }
}

/// @brief Extracts a unit rotation `QuatF` from the upper 3x3 basis of a `Matrix3x4F`.
/// @param[in] input Input SIMD matrix.
/// @return Resulting SIMD quaternion.
[[nodiscard]] inline QuatF GP_SIMD_CALL quatFromMatrix(Matrix3x4FArg input) noexcept
{
    return detail::quatFromMatrixAxes(input.xAxis, input.yAxis, input.zAxis);
}

/// @brief Multiplies two 3x4 affine matrices: `localToWorld = matrixMul(localToObject, objectToWorld)`.
/// @param[in] lhs Left-hand SIMD operand.
/// @param[in] rhs Right-hand SIMD operand.
/// @return Resulting SIMD matrix.
[[nodiscard]] inline Matrix3x4F GP_SIMD_CALL matrixMul(Matrix3x4FArg lhs, Matrix3x4FArg rhs) noexcept
{
    Vector4F xAxis = vectorMul(vectorDupX(lhs.xAxis), rhs.xAxis);
    xAxis = vectorMulAdd(vectorDupY(lhs.xAxis), rhs.yAxis, xAxis);
    xAxis = vectorMulAdd(vectorDupZ(lhs.xAxis), rhs.zAxis, xAxis);

    Vector4F yAxis = vectorMul(vectorDupX(lhs.yAxis), rhs.xAxis);
    yAxis = vectorMulAdd(vectorDupY(lhs.yAxis), rhs.yAxis, yAxis);
    yAxis = vectorMulAdd(vectorDupZ(lhs.yAxis), rhs.zAxis, yAxis);

    Vector4F zAxis = vectorMul(vectorDupX(lhs.zAxis), rhs.xAxis);
    zAxis = vectorMulAdd(vectorDupY(lhs.zAxis), rhs.yAxis, zAxis);
    zAxis = vectorMulAdd(vectorDupZ(lhs.zAxis), rhs.zAxis, zAxis);

    Vector4F wAxis = vectorMul(vectorDupX(lhs.wAxis), rhs.xAxis);
    wAxis = vectorMulAdd(vectorDupY(lhs.wAxis), rhs.yAxis, wAxis);
    wAxis = vectorMulAdd(vectorDupZ(lhs.wAxis), rhs.zAxis, wAxis);
    wAxis = vectorAdd(rhs.wAxis, wAxis);

    return Matrix3x4F{ xAxis, yAxis, zAxis, wAxis };
}

/// @brief Alias for `matrixMul(Matrix3x4FArg, Matrix3x4FArg)`.
/// @param[in] lhs Left-hand SIMD operand.
/// @param[in] rhs Right-hand SIMD operand.
/// @return Resulting SIMD matrix.
[[nodiscard]] GP_FORCEINLINE Matrix3x4F GP_SIMD_CALL matrixMulAffine(Matrix3x4FArg lhs, Matrix3x4FArg rhs) noexcept
{
    return matrixMul(lhs, rhs);
}

/// @brief Transforms a 3D point (implicit `w = 1`) by a 3x4 affine matrix.
/// @param[in] point Input 3D point in SIMD register.
/// @param[in] mtx Input parameter `mtx`.
/// @return Resulting SIMD vector.
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL matrixMulPoint3(Vector4FArg point, Matrix3x4FArg mtx) noexcept
{
    Vector4F tmp0 = vectorMul(vectorDupX(point), mtx.xAxis);
    tmp0 = vectorMulAdd(vectorDupY(point), mtx.yAxis, tmp0);
    const Vector4F tmp1 = vectorMulAdd(vectorDupZ(point), mtx.zAxis, mtx.wAxis);
    return vectorAdd(tmp0, tmp1);
}

/// @brief Transforms a 3D direction vector (implicit `w = 0`, ignoring translation) by a 3x4 affine matrix.
/// @param[in] vec3 Input parameter `vec3`.
/// @param[in] mtx Input parameter `mtx`.
/// @return Resulting SIMD vector.
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL matrixMulVector3(Vector4FArg vec3, Matrix3x4FArg mtx) noexcept
{
    Vector4F tmp = vectorMul(vectorDupX(vec3), mtx.xAxis);
    tmp = vectorMulAdd(vectorDupY(vec3), mtx.yAxis, tmp);
    tmp = vectorMulAdd(vectorDupZ(vec3), mtx.zAxis, tmp);
    return tmp;
}

/// @brief Transposes the upper 3x3 linear portion of a `Matrix3x4F` (discarding translation).
/// @param[in] input Input SIMD matrix.
/// @return Resulting SIMD matrix.
[[nodiscard]] GP_FORCEINLINE Matrix3x3F GP_SIMD_CALL matrixTranspose(Matrix3x4FArg input) noexcept
{
    Vector4F xAxis;
    Vector4F yAxis;
    Vector4F zAxis;
    detail::matrixTranspose3x3(input.xAxis, input.yAxis, input.zAxis, xAxis, yAxis, zAxis);
    return Matrix3x3F{ xAxis, yAxis, zAxis };
}

/// @brief Computes the determinant of the upper 3x3 linear portion of a `Matrix3x4F`.
/// @param[in] input Input SIMD matrix.
/// @return Computed scalar result.
[[nodiscard]] GP_FORCEINLINE ScalarF GP_SIMD_CALL matrixDeterminant(Matrix3x4FArg input) noexcept
{
    return vectorDot3AsScalar(input.xAxis, vectorCross3(input.yAxis, input.zAxis));
}

/// @brief Inverts a 3x4 affine matrix (undefined if the upper 3x3 is singular).
/// @param[in] input Input SIMD matrix.
/// @return Resulting SIMD matrix.
[[nodiscard]] inline Matrix3x4F GP_SIMD_CALL matrixInverse(Matrix3x4FArg input) noexcept
{
    const Matrix3x3F invLin = matrixInverse(Matrix3x3F{ input.xAxis, input.yAxis, input.zAxis });
    const Vector4F invTrans = vectorNeg(matrixMulVector3(input.wAxis, invLin));
    return Matrix3x4F{ invLin.xAxis, invLin.yAxis, invLin.zAxis, invTrans };
}

/// @brief Safely inverts a 3x4 affine matrix, returning `fallback` if `|det(input)| <= threshold`.
/// @param[in] input Input SIMD matrix.
/// @param[in] fallback Fallback matrix returned if the input is singular.
/// @param[in] threshold Minimum absolute determinant or comparison tolerance.
/// @return Resulting SIMD matrix.
[[nodiscard]] inline Matrix3x4F GP_SIMD_CALL matrixInverse(
    Matrix3x4FArg input, Matrix3x4FArg fallback, const gp::Float32 threshold = (gp::NumericLimits<gp::Float32>::min)()
) noexcept
{
    const Matrix3x3F lin{ input.xAxis, input.yAxis, input.zAxis };
    const Matrix3x3F cof = matrixCofactor(lin);
    const ScalarF det = vectorDot3AsScalar(lin.xAxis, cof.xAxis);
    if (scalarCast(scalarAbs(det)) <= threshold)
    {
        return fallback;
    }

    const Vector4F invDet = vectorSet(scalarReciprocal(det));
    const Matrix3x3F adj = matrixTranspose(cof);
    const Matrix3x3F invLin{ vectorMul(adj.xAxis, invDet), vectorMul(adj.yAxis, invDet), vectorMul(adj.zAxis, invDet) };
    const Vector4F invTrans = vectorNeg(matrixMulVector3(input.wAxis, invLin));
    return Matrix3x4F{ invLin.xAxis, invLin.yAxis, invLin.zAxis, invTrans };
}

/// @brief Alias for `matrixInverse(Matrix3x4FArg)`.
/// @param[in] input Input SIMD matrix.
/// @return Resulting SIMD matrix.
[[nodiscard]] GP_FORCEINLINE Matrix3x4F GP_SIMD_CALL matrixInverseAffine(Matrix3x4FArg input) noexcept
{
    return matrixInverse(input);
}

/// @brief Alias for safe `matrixInverse(Matrix3x4FArg, Matrix3x4FArg, gp::Float32)`.
/// @param[in] input Input SIMD matrix.
/// @param[in] fallback Fallback matrix returned if the input is singular.
/// @param[in] threshold Minimum absolute determinant or comparison tolerance.
/// @return Resulting SIMD matrix.
[[nodiscard]] GP_FORCEINLINE Matrix3x4F GP_SIMD_CALL matrixInverseAffine(
    Matrix3x4FArg input, Matrix3x4FArg fallback, const gp::Float32 threshold = (gp::NumericLimits<gp::Float32>::min)()
) noexcept
{
    return matrixInverse(input, fallback, threshold);
}

/// @brief Removes non-zero 3D scale from the upper 3x3 basis while preserving translation.
/// @param[in] input Input SIMD matrix.
/// @return Resulting SIMD matrix.
[[nodiscard]] inline Matrix3x4F GP_SIMD_CALL matrixRemoveScale(Matrix3x4FArg input) noexcept
{
    return Matrix3x4F{ vectorNormalize3(input.xAxis, input.xAxis),
                       vectorNormalize3(input.yAxis, input.yAxis),
                       vectorNormalize3(input.zAxis, input.zAxis),
                       input.wAxis };
}

/// @brief Returns `true` if all 3x4 entries of `lhs` and `rhs` are within `threshold`.
/// @param[in] lhs Left-hand SIMD operand.
/// @param[in] rhs Right-hand SIMD operand.
/// @param[in] threshold Minimum absolute determinant or comparison tolerance.
/// @return `true` if the predicate holds, `false` otherwise.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL
    matrixNearEqual(Matrix3x4FArg lhs, Matrix3x4FArg rhs, const gp::Float32 threshold = 1.0e-5f) noexcept
{
    return vectorAllNearEqual3(lhs.xAxis, rhs.xAxis, threshold) &&
           vectorAllNearEqual3(lhs.yAxis, rhs.yAxis, threshold) &&
           vectorAllNearEqual3(lhs.zAxis, rhs.zAxis, threshold) && vectorAllNearEqual3(lhs.wAxis, rhs.wAxis, threshold);
}

/// @brief Returns `true` if all 3x4 entries of `input` are finite.
/// @param[in] input Input SIMD matrix.
/// @return `true` if the predicate holds, `false` otherwise.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL matrixIsFinite(Matrix3x4FArg input) noexcept
{
    return vectorIsFinite3(input.xAxis) && vectorIsFinite3(input.yAxis) && vectorIsFinite3(input.zAxis) &&
           vectorIsFinite3(input.wAxis);
}

}   // namespace gp::simd
