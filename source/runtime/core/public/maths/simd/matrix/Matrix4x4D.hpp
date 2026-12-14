// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "maths/simd/matrix/Matrix3x3D.hpp"
#include "maths/simd/matrix/MatrixCommon.hpp"   // IWYU pragma: keep
#include "maths/simd/SimdArg.hpp"
#include "maths/simd/SimdConfig.hpp"
#include "maths/simd/SimdTypes.hpp"
#include "maths/simd/vector/Vector4D.hpp"
#include "templates/NumericLimits.hpp"

namespace gp::simd
{

/// @brief Returns the forward basis axis (`zAxis`, default Z+).
/// @param[in] input Input SIMD matrix.
/// @return Resulting SIMD vector.
[[nodiscard]] GP_FORCEINLINE constexpr Vector4D GP_SIMD_CALL matrixGetCoordForward(Matrix4x4DArg input) noexcept
{
    return input.zAxis;
}

/// @brief Returns the up basis axis (`yAxis`, default Y+).
/// @param[in] input Input SIMD matrix.
/// @return Resulting SIMD vector.
[[nodiscard]] GP_FORCEINLINE constexpr Vector4D GP_SIMD_CALL matrixGetCoordUp(Matrix4x4DArg input) noexcept
{
    return input.yAxis;
}

/// @brief Returns the cross/right basis axis (`xAxis`, default X+).
/// @param[in] input Input SIMD matrix.
/// @return Resulting SIMD vector.
[[nodiscard]] GP_FORCEINLINE constexpr Vector4D GP_SIMD_CALL matrixGetCoordCross(Matrix4x4DArg input) noexcept
{
    return input.xAxis;
}

/// @brief Returns the translation/position axis (`wAxis`).
/// @param[in] input Input SIMD matrix.
/// @return Resulting SIMD vector.
[[nodiscard]] GP_FORCEINLINE constexpr Vector4D GP_SIMD_CALL matrixGetCoordPosition(Matrix4x4DArg input) noexcept
{
    return input.wAxis;
}

/// @brief Returns the requested axis of a `Matrix4x4D`.
/// @param[in] input Input SIMD matrix.
/// @param[in] axis Target matrix row/axis selector.
/// @return Resulting SIMD vector.
[[nodiscard]] GP_FORCEINLINE constexpr Vector4D GP_SIMD_CALL
    matrixGetAxis(Matrix4x4DArg input, const Axis4 axis) noexcept
{
    return axis == Axis4::X ? input.xAxis
                            : (axis == Axis4::Y ? input.yAxis : (axis == Axis4::Z ? input.zAxis : input.wAxis));
}

/// @brief Returns a copy of `input` with the specified axis replaced.
/// @param[in] input Input SIMD matrix.
/// @param[in] axisValue Replacement axis SIMD vector.
/// @param[in] axis Target matrix row/axis selector.
/// @return Resulting SIMD matrix.
[[nodiscard]] inline Matrix4x4D GP_SIMD_CALL
    matrixSetAxis(Matrix4x4DArg input, Vector4DArg axisValue, const Axis4 axis) noexcept
{
    switch (axis)
    {
    default:
    case Axis4::X:
        return Matrix4x4D{ axisValue, input.yAxis, input.zAxis, input.wAxis };
    case Axis4::Y:
        return Matrix4x4D{ input.xAxis, axisValue, input.zAxis, input.wAxis };
    case Axis4::Z:
        return Matrix4x4D{ input.xAxis, input.yAxis, axisValue, input.wAxis };
    case Axis4::W:
        return Matrix4x4D{ input.xAxis, input.yAxis, input.zAxis, axisValue };
    }
}

/// @brief Multiplies two 4x4 matrices in RTM row-vector order: `localToWorld = matrixMul(localToObject,
/// objectToWorld)`.
/// @param[in] lhs Left-hand SIMD operand.
/// @param[in] rhs Right-hand SIMD operand.
/// @return Resulting SIMD matrix.
[[nodiscard]] inline Matrix4x4D GP_SIMD_CALL matrixMul(Matrix4x4DArg lhs, Matrix4x4DArg rhs) noexcept
{
    Vector4D xAxis = vectorMul(vectorDupX(lhs.xAxis), rhs.xAxis);
    xAxis = vectorMulAdd(vectorDupY(lhs.xAxis), rhs.yAxis, xAxis);
    xAxis = vectorMulAdd(vectorDupZ(lhs.xAxis), rhs.zAxis, xAxis);
    xAxis = vectorMulAdd(vectorDupW(lhs.xAxis), rhs.wAxis, xAxis);

    Vector4D yAxis = vectorMul(vectorDupX(lhs.yAxis), rhs.xAxis);
    yAxis = vectorMulAdd(vectorDupY(lhs.yAxis), rhs.yAxis, yAxis);
    yAxis = vectorMulAdd(vectorDupZ(lhs.yAxis), rhs.zAxis, yAxis);
    yAxis = vectorMulAdd(vectorDupW(lhs.yAxis), rhs.wAxis, yAxis);

    Vector4D zAxis = vectorMul(vectorDupX(lhs.zAxis), rhs.xAxis);
    zAxis = vectorMulAdd(vectorDupY(lhs.zAxis), rhs.yAxis, zAxis);
    zAxis = vectorMulAdd(vectorDupZ(lhs.zAxis), rhs.zAxis, zAxis);
    zAxis = vectorMulAdd(vectorDupW(lhs.zAxis), rhs.wAxis, zAxis);

    Vector4D wAxis = vectorMul(vectorDupX(lhs.wAxis), rhs.xAxis);
    wAxis = vectorMulAdd(vectorDupY(lhs.wAxis), rhs.yAxis, wAxis);
    wAxis = vectorMulAdd(vectorDupZ(lhs.wAxis), rhs.zAxis, wAxis);
    wAxis = vectorMulAdd(vectorDupW(lhs.wAxis), rhs.wAxis, wAxis);

    return Matrix4x4D{ xAxis, yAxis, zAxis, wAxis };
}

/// @brief Multiplies a 4D row vector by a 4x4 matrix: `out = vec4 * mtx`.
/// @param[in] vec4 Input parameter `vec4`.
/// @param[in] mtx Input parameter `mtx`.
/// @return Resulting SIMD vector.
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL matrixMulVector(Vector4DArg vec4, Matrix4x4DArg mtx) noexcept
{
    Vector4D tmp = vectorMul(vectorDupX(vec4), mtx.xAxis);
    tmp = vectorMulAdd(vectorDupY(vec4), mtx.yAxis, tmp);
    tmp = vectorMulAdd(vectorDupZ(vec4), mtx.zAxis, tmp);
    tmp = vectorMulAdd(vectorDupW(vec4), mtx.wAxis, tmp);
    return tmp;
}

/// @brief Alias for `matrixMulVector(Vector4DArg, Matrix4x4DArg)`.
/// @param[in] vec4 Input parameter `vec4`.
/// @param[in] mtx Input parameter `mtx`.
/// @return Resulting SIMD vector.
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL matrixMulVector4(Vector4DArg vec4, Matrix4x4DArg mtx) noexcept
{
    return matrixMulVector(vec4, mtx);
}

/// @brief Transforms a 3D point (implicit `w = 1`) by a 4x4 matrix.
/// @param[in] point Input 3D point in SIMD register.
/// @param[in] mtx Input parameter `mtx`.
/// @return Resulting SIMD vector.
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL matrixMulPoint3(Vector4DArg point, Matrix4x4DArg mtx) noexcept
{
    Vector4D tmp0 = vectorMul(vectorDupX(point), mtx.xAxis);
    tmp0 = vectorMulAdd(vectorDupY(point), mtx.yAxis, tmp0);
    const Vector4D tmp1 = vectorMulAdd(vectorDupZ(point), mtx.zAxis, mtx.wAxis);
    return vectorAdd(tmp0, tmp1);
}

/// @brief Transforms a 3D direction vector (implicit `w = 0`) by a 4x4 matrix.
/// @param[in] vec3 Input parameter `vec3`.
/// @param[in] mtx Input parameter `mtx`.
/// @return Resulting SIMD vector.
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL matrixMulVector3(Vector4DArg vec3, Matrix4x4DArg mtx) noexcept
{
    Vector4D tmp = vectorMul(vectorDupX(vec3), mtx.xAxis);
    tmp = vectorMulAdd(vectorDupY(vec3), mtx.yAxis, tmp);
    tmp = vectorMulAdd(vectorDupZ(vec3), mtx.zAxis, tmp);
    return tmp;
}

/// @brief Transposes a 4x4 matrix.
/// @param[in] input Input SIMD matrix.
/// @return Resulting SIMD matrix.
[[nodiscard]] GP_FORCEINLINE Matrix4x4D GP_SIMD_CALL matrixTranspose(Matrix4x4DArg input) noexcept
{
    Vector4D xAxis;
    Vector4D yAxis;
    Vector4D zAxis;
    Vector4D wAxis;
    vectorTranspose4x4(input.xAxis, input.yAxis, input.zAxis, input.wAxis, xAxis, yAxis, zAxis, wAxis);
    return Matrix4x4D{ xAxis, yAxis, zAxis, wAxis };
}

/// @brief Inverts a general 4x4 matrix (undefined if singular).
/// @param[in] input Input SIMD matrix.
/// @return Resulting SIMD matrix.
[[nodiscard]] inline Matrix4x4D GP_SIMD_CALL matrixInverse(Matrix4x4DArg input) noexcept
{
    const Matrix4x4D inputT = matrixTranspose(input);

    Vector4D v00 = vectorMix<Mix4::X, Mix4::X, Mix4::Y, Mix4::Y>(inputT.zAxis, inputT.zAxis);
    Vector4D v01 = vectorMix<Mix4::X, Mix4::X, Mix4::Y, Mix4::Y>(inputT.xAxis, inputT.xAxis);
    Vector4D v02 = vectorMix<Mix4::X, Mix4::Z, Mix4::A, Mix4::C>(inputT.zAxis, inputT.xAxis);
    Vector4D v10 = vectorMix<Mix4::Z, Mix4::W, Mix4::Z, Mix4::W>(inputT.wAxis, inputT.wAxis);
    Vector4D v11 = vectorMix<Mix4::Z, Mix4::W, Mix4::Z, Mix4::W>(inputT.yAxis, inputT.yAxis);
    Vector4D v12 = vectorMix<Mix4::Y, Mix4::W, Mix4::B, Mix4::D>(inputT.wAxis, inputT.yAxis);

    Vector4D d0 = vectorMul(v00, v10);
    Vector4D d1 = vectorMul(v01, v11);
    Vector4D d2 = vectorMul(v02, v12);

    v00 = vectorMix<Mix4::Z, Mix4::W, Mix4::Z, Mix4::W>(inputT.zAxis, inputT.zAxis);
    v01 = vectorMix<Mix4::Z, Mix4::W, Mix4::Z, Mix4::W>(inputT.xAxis, inputT.xAxis);
    v02 = vectorMix<Mix4::Y, Mix4::W, Mix4::B, Mix4::D>(inputT.zAxis, inputT.xAxis);
    v10 = vectorMix<Mix4::X, Mix4::X, Mix4::Y, Mix4::Y>(inputT.wAxis, inputT.wAxis);
    v11 = vectorMix<Mix4::X, Mix4::X, Mix4::Y, Mix4::Y>(inputT.yAxis, inputT.yAxis);
    v12 = vectorMix<Mix4::X, Mix4::Z, Mix4::A, Mix4::C>(inputT.wAxis, inputT.yAxis);

    d0 = vectorNegMulSub(v00, v10, d0);
    d1 = vectorNegMulSub(v01, v11, d1);
    d2 = vectorNegMulSub(v02, v12, d2);

    v00 = vectorMix<Mix4::Y, Mix4::Z, Mix4::X, Mix4::Y>(inputT.yAxis, inputT.yAxis);
    v01 = vectorMix<Mix4::Z, Mix4::X, Mix4::Y, Mix4::X>(inputT.xAxis, inputT.xAxis);
    v02 = vectorMix<Mix4::Y, Mix4::Z, Mix4::X, Mix4::Y>(inputT.wAxis, inputT.wAxis);
    Vector4D v03 = vectorMix<Mix4::Z, Mix4::X, Mix4::Y, Mix4::X>(inputT.zAxis, inputT.zAxis);
    v10 = vectorMix<Mix4::B, Mix4::Y, Mix4::W, Mix4::X>(d0, d2);
    v11 = vectorMix<Mix4::W, Mix4::B, Mix4::Y, Mix4::Z>(d0, d2);
    v12 = vectorMix<Mix4::D, Mix4::Y, Mix4::W, Mix4::X>(d1, d2);
    Vector4D v13 = vectorMix<Mix4::W, Mix4::D, Mix4::Y, Mix4::Z>(d1, d2);

    Vector4D c0 = vectorMul(v00, v10);
    Vector4D c2 = vectorMul(v01, v11);
    Vector4D c4 = vectorMul(v02, v12);
    Vector4D c6 = vectorMul(v03, v13);

    v00 = vectorMix<Mix4::Z, Mix4::W, Mix4::Y, Mix4::Z>(inputT.yAxis, inputT.yAxis);
    v01 = vectorMix<Mix4::W, Mix4::Z, Mix4::W, Mix4::Y>(inputT.xAxis, inputT.xAxis);
    v02 = vectorMix<Mix4::Z, Mix4::W, Mix4::Y, Mix4::Z>(inputT.wAxis, inputT.wAxis);
    v03 = vectorMix<Mix4::W, Mix4::Z, Mix4::W, Mix4::Y>(inputT.zAxis, inputT.zAxis);
    v10 = vectorMix<Mix4::W, Mix4::X, Mix4::Y, Mix4::A>(d0, d2);
    v11 = vectorMix<Mix4::Z, Mix4::Y, Mix4::A, Mix4::X>(d0, d2);
    v12 = vectorMix<Mix4::W, Mix4::X, Mix4::Y, Mix4::C>(d1, d2);
    v13 = vectorMix<Mix4::Z, Mix4::Y, Mix4::C, Mix4::X>(d1, d2);

    c0 = vectorNegMulSub(v00, v10, c0);
    c2 = vectorNegMulSub(v01, v11, c2);
    c4 = vectorNegMulSub(v02, v12, c4);
    c6 = vectorNegMulSub(v03, v13, c6);

    v00 = vectorMix<Mix4::W, Mix4::X, Mix4::W, Mix4::X>(inputT.yAxis, inputT.yAxis);
    v01 = vectorMix<Mix4::Y, Mix4::W, Mix4::X, Mix4::Z>(inputT.xAxis, inputT.xAxis);
    v02 = vectorMix<Mix4::W, Mix4::X, Mix4::W, Mix4::X>(inputT.wAxis, inputT.wAxis);
    v03 = vectorMix<Mix4::Y, Mix4::W, Mix4::X, Mix4::Z>(inputT.zAxis, inputT.zAxis);
    v10 = vectorMix<Mix4::Z, Mix4::B, Mix4::A, Mix4::Z>(d0, d2);
    v11 = vectorMix<Mix4::B, Mix4::X, Mix4::W, Mix4::A>(d0, d2);
    v12 = vectorMix<Mix4::Z, Mix4::D, Mix4::C, Mix4::Z>(d1, d2);
    v13 = vectorMix<Mix4::D, Mix4::X, Mix4::W, Mix4::C>(d1, d2);

    const Vector4D c1 = vectorNegMulSub(v00, v10, c0);
    c0 = vectorMulAdd(v00, v10, c0);
    const Vector4D c3 = vectorMulAdd(v01, v11, c2);
    c2 = vectorNegMulSub(v01, v11, c2);
    const Vector4D c5 = vectorNegMulSub(v02, v12, c4);
    c4 = vectorMulAdd(v02, v12, c4);
    const Vector4D c7 = vectorMulAdd(v03, v13, c6);
    c6 = vectorNegMulSub(v03, v13, c6);

    Vector4D xAxis = vectorMix<Mix4::X, Mix4::B, Mix4::Z, Mix4::D>(c0, c1);
    Vector4D yAxis = vectorMix<Mix4::X, Mix4::B, Mix4::Z, Mix4::D>(c2, c3);
    Vector4D zAxis = vectorMix<Mix4::X, Mix4::B, Mix4::Z, Mix4::D>(c4, c5);
    Vector4D wAxis = vectorMix<Mix4::X, Mix4::B, Mix4::Z, Mix4::D>(c6, c7);

    const ScalarD det = vectorDotAsScalar(xAxis, inputT.xAxis);
    const Vector4D invDet = vectorSet(scalarReciprocal(det));

    return Matrix4x4D{
        vectorMul(xAxis, invDet), vectorMul(yAxis, invDet), vectorMul(zAxis, invDet), vectorMul(wAxis, invDet)
    };
}

/// @brief Safely inverts a general 4x4 matrix, returning `fallback` if `|det(input)| <= threshold`.
/// @param[in] input Input SIMD matrix.
/// @param[in] fallback Fallback matrix returned if the input is singular.
/// @param[in] threshold Minimum absolute determinant or comparison tolerance.
/// @return Resulting SIMD matrix.
[[nodiscard]] inline Matrix4x4D GP_SIMD_CALL matrixInverse(
    Matrix4x4DArg input, Matrix4x4DArg fallback, const gp::Float64 threshold = (gp::NumericLimits<gp::Float64>::min)()
) noexcept
{
    const Matrix4x4D inputT = matrixTranspose(input);

    Vector4D v00 = vectorMix<Mix4::X, Mix4::X, Mix4::Y, Mix4::Y>(inputT.zAxis, inputT.zAxis);
    Vector4D v01 = vectorMix<Mix4::X, Mix4::X, Mix4::Y, Mix4::Y>(inputT.xAxis, inputT.xAxis);
    Vector4D v02 = vectorMix<Mix4::X, Mix4::Z, Mix4::A, Mix4::C>(inputT.zAxis, inputT.xAxis);
    Vector4D v10 = vectorMix<Mix4::Z, Mix4::W, Mix4::Z, Mix4::W>(inputT.wAxis, inputT.wAxis);
    Vector4D v11 = vectorMix<Mix4::Z, Mix4::W, Mix4::Z, Mix4::W>(inputT.yAxis, inputT.yAxis);
    Vector4D v12 = vectorMix<Mix4::Y, Mix4::W, Mix4::B, Mix4::D>(inputT.wAxis, inputT.yAxis);

    Vector4D d0 = vectorMul(v00, v10);
    Vector4D d1 = vectorMul(v01, v11);
    Vector4D d2 = vectorMul(v02, v12);

    v00 = vectorMix<Mix4::Z, Mix4::W, Mix4::Z, Mix4::W>(inputT.zAxis, inputT.zAxis);
    v01 = vectorMix<Mix4::Z, Mix4::W, Mix4::Z, Mix4::W>(inputT.xAxis, inputT.xAxis);
    v02 = vectorMix<Mix4::Y, Mix4::W, Mix4::B, Mix4::D>(inputT.zAxis, inputT.xAxis);
    v10 = vectorMix<Mix4::X, Mix4::X, Mix4::Y, Mix4::Y>(inputT.wAxis, inputT.wAxis);
    v11 = vectorMix<Mix4::X, Mix4::X, Mix4::Y, Mix4::Y>(inputT.yAxis, inputT.yAxis);
    v12 = vectorMix<Mix4::X, Mix4::Z, Mix4::A, Mix4::C>(inputT.wAxis, inputT.yAxis);

    d0 = vectorNegMulSub(v00, v10, d0);
    d1 = vectorNegMulSub(v01, v11, d1);
    d2 = vectorNegMulSub(v02, v12, d2);

    v00 = vectorMix<Mix4::Y, Mix4::Z, Mix4::X, Mix4::Y>(inputT.yAxis, inputT.yAxis);
    v01 = vectorMix<Mix4::Z, Mix4::X, Mix4::Y, Mix4::X>(inputT.xAxis, inputT.xAxis);
    v02 = vectorMix<Mix4::Y, Mix4::Z, Mix4::X, Mix4::Y>(inputT.wAxis, inputT.wAxis);
    Vector4D v03 = vectorMix<Mix4::Z, Mix4::X, Mix4::Y, Mix4::X>(inputT.zAxis, inputT.zAxis);
    v10 = vectorMix<Mix4::B, Mix4::Y, Mix4::W, Mix4::X>(d0, d2);
    v11 = vectorMix<Mix4::W, Mix4::B, Mix4::Y, Mix4::Z>(d0, d2);
    v12 = vectorMix<Mix4::D, Mix4::Y, Mix4::W, Mix4::X>(d1, d2);
    Vector4D v13 = vectorMix<Mix4::W, Mix4::D, Mix4::Y, Mix4::Z>(d1, d2);

    Vector4D c0 = vectorMul(v00, v10);
    Vector4D c2 = vectorMul(v01, v11);
    Vector4D c4 = vectorMul(v02, v12);
    Vector4D c6 = vectorMul(v03, v13);

    v00 = vectorMix<Mix4::Z, Mix4::W, Mix4::Y, Mix4::Z>(inputT.yAxis, inputT.yAxis);
    v01 = vectorMix<Mix4::W, Mix4::Z, Mix4::W, Mix4::Y>(inputT.xAxis, inputT.xAxis);
    v02 = vectorMix<Mix4::Z, Mix4::W, Mix4::Y, Mix4::Z>(inputT.wAxis, inputT.wAxis);
    v03 = vectorMix<Mix4::W, Mix4::Z, Mix4::W, Mix4::Y>(inputT.zAxis, inputT.zAxis);
    v10 = vectorMix<Mix4::W, Mix4::X, Mix4::Y, Mix4::A>(d0, d2);
    v11 = vectorMix<Mix4::Z, Mix4::Y, Mix4::A, Mix4::X>(d0, d2);
    v12 = vectorMix<Mix4::W, Mix4::X, Mix4::Y, Mix4::C>(d1, d2);
    v13 = vectorMix<Mix4::Z, Mix4::Y, Mix4::C, Mix4::X>(d1, d2);

    c0 = vectorNegMulSub(v00, v10, c0);
    c2 = vectorNegMulSub(v01, v11, c2);
    c4 = vectorNegMulSub(v02, v12, c4);
    c6 = vectorNegMulSub(v03, v13, c6);

    v00 = vectorMix<Mix4::W, Mix4::X, Mix4::W, Mix4::X>(inputT.yAxis, inputT.yAxis);
    v01 = vectorMix<Mix4::Y, Mix4::W, Mix4::X, Mix4::Z>(inputT.xAxis, inputT.xAxis);
    v02 = vectorMix<Mix4::W, Mix4::X, Mix4::W, Mix4::X>(inputT.wAxis, inputT.wAxis);
    v03 = vectorMix<Mix4::Y, Mix4::W, Mix4::X, Mix4::Z>(inputT.zAxis, inputT.zAxis);
    v10 = vectorMix<Mix4::Z, Mix4::B, Mix4::A, Mix4::Z>(d0, d2);
    v11 = vectorMix<Mix4::B, Mix4::X, Mix4::W, Mix4::A>(d0, d2);
    v12 = vectorMix<Mix4::Z, Mix4::D, Mix4::C, Mix4::Z>(d1, d2);
    v13 = vectorMix<Mix4::D, Mix4::X, Mix4::W, Mix4::C>(d1, d2);

    const Vector4D c1 = vectorNegMulSub(v00, v10, c0);
    c0 = vectorMulAdd(v00, v10, c0);
    const Vector4D c3 = vectorMulAdd(v01, v11, c2);
    c2 = vectorNegMulSub(v01, v11, c2);
    const Vector4D c5 = vectorNegMulSub(v02, v12, c4);
    c4 = vectorMulAdd(v02, v12, c4);
    const Vector4D c7 = vectorMulAdd(v03, v13, c6);
    c6 = vectorNegMulSub(v03, v13, c6);

    Vector4D xAxis = vectorMix<Mix4::X, Mix4::B, Mix4::Z, Mix4::D>(c0, c1);
    Vector4D yAxis = vectorMix<Mix4::X, Mix4::B, Mix4::Z, Mix4::D>(c2, c3);
    Vector4D zAxis = vectorMix<Mix4::X, Mix4::B, Mix4::Z, Mix4::D>(c4, c5);
    Vector4D wAxis = vectorMix<Mix4::X, Mix4::B, Mix4::Z, Mix4::D>(c6, c7);

    const ScalarD det = vectorDotAsScalar(xAxis, inputT.xAxis);
    if (scalarCast(scalarAbs(det)) <= threshold)
    {
        return fallback;
    }

    const Vector4D invDet = vectorSet(scalarReciprocal(det));
    return Matrix4x4D{
        vectorMul(xAxis, invDet), vectorMul(yAxis, invDet), vectorMul(zAxis, invDet), vectorMul(wAxis, invDet)
    };
}

/// @brief Computes the determinant of a general 4x4 matrix.
/// @param[in] input Input SIMD matrix.
/// @return Computed scalar result.
[[nodiscard]] inline ScalarD GP_SIMD_CALL matrixDeterminant(Matrix4x4DArg input) noexcept
{
    const Matrix4x4D inputT = matrixTranspose(input);

    Vector4D v00 = vectorMix<Mix4::X, Mix4::X, Mix4::Y, Mix4::Y>(inputT.zAxis, inputT.zAxis);
    Vector4D v02 = vectorMix<Mix4::X, Mix4::Z, Mix4::A, Mix4::C>(inputT.zAxis, inputT.xAxis);
    Vector4D v10 = vectorMix<Mix4::Z, Mix4::W, Mix4::Z, Mix4::W>(inputT.wAxis, inputT.wAxis);
    Vector4D v12 = vectorMix<Mix4::Y, Mix4::W, Mix4::B, Mix4::D>(inputT.wAxis, inputT.yAxis);

    Vector4D d0 = vectorMul(v00, v10);
    Vector4D d2 = vectorMul(v02, v12);

    v00 = vectorMix<Mix4::Z, Mix4::W, Mix4::Z, Mix4::W>(inputT.zAxis, inputT.zAxis);
    v02 = vectorMix<Mix4::Y, Mix4::W, Mix4::B, Mix4::D>(inputT.zAxis, inputT.xAxis);
    v10 = vectorMix<Mix4::X, Mix4::X, Mix4::Y, Mix4::Y>(inputT.wAxis, inputT.wAxis);
    v12 = vectorMix<Mix4::X, Mix4::Z, Mix4::A, Mix4::C>(inputT.wAxis, inputT.yAxis);

    d0 = vectorNegMulSub(v00, v10, d0);
    d2 = vectorNegMulSub(v02, v12, d2);

    v00 = vectorMix<Mix4::Y, Mix4::Z, Mix4::X, Mix4::Y>(inputT.yAxis, inputT.yAxis);
    v10 = vectorMix<Mix4::B, Mix4::Y, Mix4::W, Mix4::X>(d0, d2);
    Vector4D c0 = vectorMul(v00, v10);

    v00 = vectorMix<Mix4::Z, Mix4::W, Mix4::Y, Mix4::Z>(inputT.yAxis, inputT.yAxis);
    v10 = vectorMix<Mix4::W, Mix4::X, Mix4::Y, Mix4::A>(d0, d2);
    c0 = vectorNegMulSub(v00, v10, c0);

    v00 = vectorMix<Mix4::W, Mix4::X, Mix4::W, Mix4::X>(inputT.yAxis, inputT.yAxis);
    v10 = vectorMix<Mix4::Z, Mix4::B, Mix4::A, Mix4::Z>(d0, d2);
    const Vector4D c1 = vectorNegMulSub(v00, v10, c0);
    c0 = vectorMulAdd(v00, v10, c0);

    const Vector4D xAxis = vectorMix<Mix4::X, Mix4::B, Mix4::Z, Mix4::D>(c0, c1);
    return vectorDotAsScalar(xAxis, inputT.xAxis);
}

/// @brief Computes the 3x3 minor determinant obtained by deleting `row` and `column` from a 4x4 matrix.
/// @param[in] input Input SIMD matrix.
/// @param[in] row Zero-based row index.
/// @param[in] column Input parameter `column`.
/// @return Computed scalar result.
[[nodiscard]] inline ScalarD GP_SIMD_CALL matrixMinor(Matrix4x4DArg input, const Axis4 row, const Axis4 column) noexcept
{
    Vector4D row0;
    Vector4D row1;
    Vector4D row2;

    if (row == Axis4::X)
    {
        row0 = input.yAxis;
        row1 = input.zAxis;
        row2 = input.wAxis;
    }
    else if (row == Axis4::Y)
    {
        row0 = input.xAxis;
        row1 = input.zAxis;
        row2 = input.wAxis;
    }
    else if (row == Axis4::Z)
    {
        row0 = input.xAxis;
        row1 = input.yAxis;
        row2 = input.wAxis;
    }
    else
    {
        row0 = input.xAxis;
        row1 = input.yAxis;
        row2 = input.zAxis;
    }

    if (column == Axis4::X)
    {
        row0 = vectorMix<Mix4::Y, Mix4::Z, Mix4::W, Mix4::W>(row0, row0);
        row1 = vectorMix<Mix4::Y, Mix4::Z, Mix4::W, Mix4::W>(row1, row1);
        row2 = vectorMix<Mix4::Y, Mix4::Z, Mix4::W, Mix4::W>(row2, row2);
    }
    else if (column == Axis4::Y)
    {
        row0 = vectorMix<Mix4::X, Mix4::Z, Mix4::W, Mix4::W>(row0, row0);
        row1 = vectorMix<Mix4::X, Mix4::Z, Mix4::W, Mix4::W>(row1, row1);
        row2 = vectorMix<Mix4::X, Mix4::Z, Mix4::W, Mix4::W>(row2, row2);
    }
    else if (column == Axis4::Z)
    {
        row0 = vectorMix<Mix4::X, Mix4::Y, Mix4::W, Mix4::W>(row0, row0);
        row1 = vectorMix<Mix4::X, Mix4::Y, Mix4::W, Mix4::W>(row1, row1);
        row2 = vectorMix<Mix4::X, Mix4::Y, Mix4::W, Mix4::W>(row2, row2);
    }

    return matrixDeterminant(Matrix3x3D{ row0, row1, row2 });
}

/// @brief Computes the cofactor matrix of a 4x4 matrix.
/// @param[in] input Input SIMD matrix.
/// @return Resulting SIMD matrix.
[[nodiscard]] inline Matrix4x4D GP_SIMD_CALL matrixCofactor(Matrix4x4DArg input) noexcept
{
    const Vector4D xzSigns = vectorSet(1.0, -1.0, 1.0, -1.0);
    const Vector4D ywSigns = vectorSet(-1.0, 1.0, -1.0, 1.0);

    const Vector4D xAxis = vectorMul(
        vectorSet(
            matrixMinor(input, Axis4::X, Axis4::X),
            matrixMinor(input, Axis4::X, Axis4::Y),
            matrixMinor(input, Axis4::X, Axis4::Z),
            matrixMinor(input, Axis4::X, Axis4::W)
        ),
        xzSigns
    );
    const Vector4D yAxis = vectorMul(
        vectorSet(
            matrixMinor(input, Axis4::Y, Axis4::X),
            matrixMinor(input, Axis4::Y, Axis4::Y),
            matrixMinor(input, Axis4::Y, Axis4::Z),
            matrixMinor(input, Axis4::Y, Axis4::W)
        ),
        ywSigns
    );
    const Vector4D zAxis = vectorMul(
        vectorSet(
            matrixMinor(input, Axis4::Z, Axis4::X),
            matrixMinor(input, Axis4::Z, Axis4::Y),
            matrixMinor(input, Axis4::Z, Axis4::Z),
            matrixMinor(input, Axis4::Z, Axis4::W)
        ),
        xzSigns
    );
    const Vector4D wAxis = vectorMul(
        vectorSet(
            matrixMinor(input, Axis4::W, Axis4::X),
            matrixMinor(input, Axis4::W, Axis4::Y),
            matrixMinor(input, Axis4::W, Axis4::Z),
            matrixMinor(input, Axis4::W, Axis4::W)
        ),
        ywSigns
    );
    return Matrix4x4D{ xAxis, yAxis, zAxis, wAxis };
}

/// @brief Computes the adjugate (transpose of cofactor) of a 4x4 matrix.
/// @param[in] input Input SIMD matrix.
/// @return Resulting SIMD matrix.
[[nodiscard]] inline Matrix4x4D GP_SIMD_CALL matrixAdjugate(Matrix4x4DArg input) noexcept
{
    return matrixTranspose(matrixCofactor(input));
}

/// @brief Returns `true` if all 16 entries of `lhs` and `rhs` are within `threshold`.
/// @param[in] lhs Left-hand SIMD operand.
/// @param[in] rhs Right-hand SIMD operand.
/// @param[in] threshold Minimum absolute determinant or comparison tolerance.
/// @return `true` if the predicate holds, `false` otherwise.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL
    matrixNearEqual(Matrix4x4DArg lhs, Matrix4x4DArg rhs, const gp::Float64 threshold = 1.0e-5) noexcept
{
    return vectorAllNearEqual(lhs.xAxis, rhs.xAxis, threshold) && vectorAllNearEqual(lhs.yAxis, rhs.yAxis, threshold) &&
           vectorAllNearEqual(lhs.zAxis, rhs.zAxis, threshold) && vectorAllNearEqual(lhs.wAxis, rhs.wAxis, threshold);
}

/// @brief Returns `true` if all 16 entries of `input` are finite.
/// @param[in] input Input SIMD matrix.
/// @return `true` if the predicate holds, `false` otherwise.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL matrixIsFinite(Matrix4x4DArg input) noexcept
{
    return vectorIsFinite(input.xAxis) && vectorIsFinite(input.yAxis) && vectorIsFinite(input.zAxis) &&
           vectorIsFinite(input.wAxis);
}

}   // namespace gp::simd
