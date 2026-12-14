// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "maths/simd/matrix/MatrixCommon.hpp"
#include "maths/simd/quat/QuatF.hpp"   // IWYU pragma: keep
#include "maths/simd/SimdArg.hpp"
#include "maths/simd/SimdConfig.hpp"
#include "maths/simd/SimdTypes.hpp"
#include "maths/simd/vector/Vector4F.hpp"
#include "templates/NumericLimits.hpp"

namespace gp::simd
{

/// @brief Returns the forward basis axis (`zAxis`, default Z+).
/// @param[in] input Input SIMD matrix.
/// @return Resulting SIMD vector.
[[nodiscard]] GP_FORCEINLINE constexpr Vector4F GP_SIMD_CALL matrixGetCoordForward(Matrix3x3FArg input) noexcept
{
    return input.zAxis;
}

/// @brief Returns the up basis axis (`yAxis`, default Y+).
/// @param[in] input Input SIMD matrix.
/// @return Resulting SIMD vector.
[[nodiscard]] GP_FORCEINLINE constexpr Vector4F GP_SIMD_CALL matrixGetCoordUp(Matrix3x3FArg input) noexcept
{
    return input.yAxis;
}

/// @brief Returns the cross/right basis axis (`xAxis`, default X+).
/// @param[in] input Input SIMD matrix.
/// @return Resulting SIMD vector.
[[nodiscard]] GP_FORCEINLINE constexpr Vector4F GP_SIMD_CALL matrixGetCoordCross(Matrix3x3FArg input) noexcept
{
    return input.xAxis;
}

/// @brief Returns the requested basis axis of a `Matrix3x3F`.
/// @param[in] input Input SIMD matrix.
/// @param[in] axis Target matrix row/axis selector.
/// @return Resulting SIMD vector.
[[nodiscard]] GP_FORCEINLINE constexpr Vector4F GP_SIMD_CALL
    matrixGetAxis(Matrix3x3FArg input, const Axis3 axis) noexcept
{
    return axis == Axis3::X ? input.xAxis : (axis == Axis3::Y ? input.yAxis : input.zAxis);
}

/// @brief Returns a copy of `input` with the specified basis axis replaced.
/// @param[in] input Input SIMD matrix.
/// @param[in] axisValue Replacement axis SIMD vector.
/// @param[in] axis Target matrix row/axis selector.
/// @return Resulting SIMD matrix.
[[nodiscard]] inline Matrix3x3F GP_SIMD_CALL
    matrixSetAxis(Matrix3x3FArg input, Vector4FArg axisValue, const Axis3 axis) noexcept
{
    switch (axis)
    {
    default:
    case Axis3::X:
        return Matrix3x3F{ axisValue, input.yAxis, input.zAxis };
    case Axis3::Y:
        return Matrix3x3F{ input.xAxis, axisValue, input.zAxis };
    case Axis3::Z:
        return Matrix3x3F{ input.xAxis, input.yAxis, axisValue };
    }
}

/// @brief Converts a 3x3 rotation matrix into a unit `QuatF`.
/// @param[in] input Input SIMD matrix.
/// @return Resulting SIMD quaternion.
[[nodiscard]] inline QuatF GP_SIMD_CALL quatFromMatrix(Matrix3x3FArg input) noexcept
{
    return detail::quatFromMatrixAxes(input.xAxis, input.yAxis, input.zAxis);
}

/// @brief Multiplies two 3x3 matrices in RTM row-vector order: `localToWorld = matrixMul(localToObject,
/// objectToWorld)`.
/// @param[in] lhs Left-hand SIMD operand.
/// @param[in] rhs Right-hand SIMD operand.
/// @return Resulting SIMD matrix.
[[nodiscard]] inline Matrix3x3F GP_SIMD_CALL matrixMul(Matrix3x3FArg lhs, Matrix3x3FArg rhs) noexcept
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

    return Matrix3x3F{ xAxis, yAxis, zAxis };
}

/// @brief Multiplies a 3D row vector by a 3x3 matrix: `worldVec = matrixMulVector3(localVec, localToWorld)`.
/// @param[in] vec3 Input parameter `vec3`.
/// @param[in] mtx Input parameter `mtx`.
/// @return Resulting SIMD vector.
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL matrixMulVector3(Vector4FArg vec3, Matrix3x3FArg mtx) noexcept
{
    Vector4F tmp = vectorMul(vectorDupX(vec3), mtx.xAxis);
    tmp = vectorMulAdd(vectorDupY(vec3), mtx.yAxis, tmp);
    tmp = vectorMulAdd(vectorDupZ(vec3), mtx.zAxis, tmp);
    return tmp;
}

/// @brief Transposes a 3x3 matrix.
/// @param[in] input Input SIMD matrix.
/// @return Resulting SIMD matrix.
[[nodiscard]] GP_FORCEINLINE Matrix3x3F GP_SIMD_CALL matrixTranspose(Matrix3x3FArg input) noexcept
{
    Vector4F xAxis;
    Vector4F yAxis;
    Vector4F zAxis;
    detail::matrixTranspose3x3(input.xAxis, input.yAxis, input.zAxis, xAxis, yAxis, zAxis);
    return Matrix3x3F{ xAxis, yAxis, zAxis };
}

/// @brief Computes the cofactor matrix of a 3x3 matrix (useful for transforming normals under non-uniform scale).
/// @param[in] input Input SIMD matrix.
/// @return Resulting SIMD matrix.
[[nodiscard]] GP_FORCEINLINE Matrix3x3F GP_SIMD_CALL matrixCofactor(Matrix3x3FArg input) noexcept
{
    return Matrix3x3F{ vectorCross3(input.yAxis, input.zAxis),
                       vectorCross3(input.zAxis, input.xAxis),
                       vectorCross3(input.xAxis, input.yAxis) };
}

/// @brief Computes the adjugate (transpose of cofactor) of a 3x3 matrix.
/// @param[in] input Input SIMD matrix.
/// @return Resulting SIMD matrix.
[[nodiscard]] GP_FORCEINLINE Matrix3x3F GP_SIMD_CALL matrixAdjugate(Matrix3x3FArg input) noexcept
{
    return matrixTranspose(matrixCofactor(input));
}

/// @brief Computes the determinant of a 3x3 matrix via scalar triple product `xAxis . (yAxis x zAxis)`.
/// @param[in] input Input SIMD matrix.
/// @return Computed scalar result.
[[nodiscard]] GP_FORCEINLINE ScalarF GP_SIMD_CALL matrixDeterminant(Matrix3x3FArg input) noexcept
{
    return vectorDot3AsScalar(input.xAxis, vectorCross3(input.yAxis, input.zAxis));
}

/// @brief Computes the 2x2 minor determinant obtained by deleting `row` and `column` from a 3x3 matrix.
/// @param[in] input Input SIMD matrix.
/// @param[in] row Zero-based row index.
/// @param[in] column Input parameter `column`.
/// @return Computed scalar result.
[[nodiscard]] inline ScalarF GP_SIMD_CALL matrixMinor(Matrix3x3FArg input, const Axis3 row, const Axis3 column) noexcept
{
    Vector4F row0;
    Vector4F row1;
    if (row == Axis3::X)
    {
        row0 = input.yAxis;
        row1 = input.zAxis;
    }
    else if (row == Axis3::Y)
    {
        row0 = input.xAxis;
        row1 = input.zAxis;
    }
    else
    {
        row0 = input.xAxis;
        row1 = input.yAxis;
    }

    const Vector4F col0 = vectorMix<Mix4::X, Mix4::X, Mix4::Y, Mix4::Y>(row0, row0);
    const Vector4F col1 = vectorMix<Mix4::Y, Mix4::Z, Mix4::Z, Mix4::Z>(row0, row0);
    const Vector4F col2 = vectorMix<Mix4::X, Mix4::X, Mix4::Y, Mix4::Y>(row1, row1);
    const Vector4F col3 = vectorMix<Mix4::Y, Mix4::Z, Mix4::Z, Mix4::Z>(row1, row1);
    const Vector4F dets = vectorNegMulSub(col1, col2, vectorMul(col0, col3));

    if (column == Axis3::X)
    {
        return vectorGetZAsScalar(dets);
    }
    if (column == Axis3::Y)
    {
        return vectorGetYAsScalar(dets);
    }
    return vectorGetXAsScalar(dets);
}

/// @brief Inverts a 3x3 matrix (undefined if singular).
/// @param[in] input Input SIMD matrix.
/// @return Resulting SIMD matrix.
[[nodiscard]] inline Matrix3x3F GP_SIMD_CALL matrixInverse(Matrix3x3FArg input) noexcept
{
    const Matrix3x3F cof = matrixCofactor(input);
    const ScalarF det = vectorDot3AsScalar(input.xAxis, cof.xAxis);
    const Vector4F invDet = vectorSet(scalarReciprocal(det));
    const Matrix3x3F adj = matrixTranspose(cof);
    return Matrix3x3F{ vectorMul(adj.xAxis, invDet), vectorMul(adj.yAxis, invDet), vectorMul(adj.zAxis, invDet) };
}

/// @brief Safely inverts a 3x3 matrix, returning `fallback` if `|det(input)| <= threshold`.
/// @param[in] input Input SIMD matrix.
/// @param[in] fallback Fallback matrix returned if the input is singular.
/// @param[in] threshold Minimum absolute determinant or comparison tolerance.
/// @return Resulting SIMD matrix.
[[nodiscard]] inline Matrix3x3F GP_SIMD_CALL matrixInverse(
    Matrix3x3FArg input, Matrix3x3FArg fallback, const gp::Float32 threshold = (gp::NumericLimits<gp::Float32>::min)()
) noexcept
{
    const Matrix3x3F cof = matrixCofactor(input);
    const ScalarF det = vectorDot3AsScalar(input.xAxis, cof.xAxis);
    if (scalarCast(scalarAbs(det)) <= threshold)
    {
        return fallback;
    }

    const Vector4F invDet = vectorSet(scalarReciprocal(det));
    const Matrix3x3F adj = matrixTranspose(cof);
    return Matrix3x3F{ vectorMul(adj.xAxis, invDet), vectorMul(adj.yAxis, invDet), vectorMul(adj.zAxis, invDet) };
}

/// @brief Removes non-zero 3D scale from a 3x3 matrix by normalizing each basis axis.
/// @param[in] input Input SIMD matrix.
/// @return Resulting SIMD matrix.
[[nodiscard]] inline Matrix3x3F GP_SIMD_CALL matrixRemoveScale(Matrix3x3FArg input) noexcept
{
    return Matrix3x3F{ vectorNormalize3(input.xAxis, input.xAxis),
                       vectorNormalize3(input.yAxis, input.yAxis),
                       vectorNormalize3(input.zAxis, input.zAxis) };
}

/// @brief Returns `true` if all 3x3 entries of `lhs` and `rhs` are within `threshold`.
/// @param[in] lhs Left-hand SIMD operand.
/// @param[in] rhs Right-hand SIMD operand.
/// @param[in] threshold Minimum absolute determinant or comparison tolerance.
/// @return `true` if the predicate holds, `false` otherwise.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL
    matrixNearEqual(Matrix3x3FArg lhs, Matrix3x3FArg rhs, const gp::Float32 threshold = 1.0e-5f) noexcept
{
    return vectorAllNearEqual3(lhs.xAxis, rhs.xAxis, threshold) &&
           vectorAllNearEqual3(lhs.yAxis, rhs.yAxis, threshold) && vectorAllNearEqual3(lhs.zAxis, rhs.zAxis, threshold);
}

/// @brief Returns `true` if all 3x3 entries of `input` are finite.
/// @param[in] input Input SIMD matrix.
/// @return `true` if the predicate holds, `false` otherwise.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL matrixIsFinite(Matrix3x3FArg input) noexcept
{
    return vectorIsFinite3(input.xAxis) && vectorIsFinite3(input.yAxis) && vectorIsFinite3(input.zAxis);
}

}   // namespace gp::simd
