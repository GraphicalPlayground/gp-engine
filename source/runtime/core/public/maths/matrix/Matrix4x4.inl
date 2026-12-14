// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "maths/base/FloatingPoint.hpp"
#include "maths/matrix/Matrix4x4.hpp"

namespace gp::math
{

template <concepts::IsFloatingPoint T>
constexpr Matrix4x4<T>::Matrix4x4(const T diagonal) noexcept
    : m00(diagonal)
    , m01(T{ 0 })
    , m02(T{ 0 })
    , m03(T{ 0 })
    , m10(T{ 0 })
    , m11(diagonal)
    , m12(T{ 0 })
    , m13(T{ 0 })
    , m20(T{ 0 })
    , m21(T{ 0 })
    , m22(diagonal)
    , m23(T{ 0 })
    , m30(T{ 0 })
    , m31(T{ 0 })
    , m32(T{ 0 })
    , m33(diagonal)
{}

template <concepts::IsFloatingPoint T>
constexpr Matrix4x4<T>::Matrix4x4(
    const T in00,
    const T in01,
    const T in02,
    const T in03,
    const T in10,
    const T in11,
    const T in12,
    const T in13,
    const T in20,
    const T in21,
    const T in22,
    const T in23,
    const T in30,
    const T in31,
    const T in32,
    const T in33
) noexcept
    : m00(in00)
    , m01(in01)
    , m02(in02)
    , m03(in03)
    , m10(in10)
    , m11(in11)
    , m12(in12)
    , m13(in13)
    , m20(in20)
    , m21(in21)
    , m22(in22)
    , m23(in23)
    , m30(in30)
    , m31(in31)
    , m32(in32)
    , m33(in33)
{}

template <concepts::IsFloatingPoint T>
constexpr Matrix4x4<T>::Matrix4x4(
    const Vector4<T>& row0, const Vector4<T>& row1, const Vector4<T>& row2, const Vector4<T>& row3
) noexcept
    : m00(row0.x)
    , m01(row0.y)
    , m02(row0.z)
    , m03(row0.w)
    , m10(row1.x)
    , m11(row1.y)
    , m12(row1.z)
    , m13(row1.w)
    , m20(row2.x)
    , m21(row2.y)
    , m22(row2.z)
    , m23(row2.w)
    , m30(row3.x)
    , m31(row3.y)
    , m32(row3.z)
    , m33(row3.w)
{}

template <concepts::IsFloatingPoint T>
constexpr Matrix4x4<T>::Matrix4x4(const Matrix3x3<T>& linear, const Vector3<T>& trans) noexcept
    : m00(linear.m00)
    , m01(linear.m01)
    , m02(linear.m02)
    , m03(trans.x)
    , m10(linear.m10)
    , m11(linear.m11)
    , m12(linear.m12)
    , m13(trans.y)
    , m20(linear.m20)
    , m21(linear.m21)
    , m22(linear.m22)
    , m23(trans.z)
    , m30(T{ 0 })
    , m31(T{ 0 })
    , m32(T{ 0 })
    , m33(T{ 1 })
{}

template <concepts::IsFloatingPoint T>
constexpr Matrix4x4<T>::Matrix4x4(const Matrix3x4<T>& affine) noexcept
    : m00(affine.m00)
    , m01(affine.m01)
    , m02(affine.m02)
    , m03(affine.m03)
    , m10(affine.m10)
    , m11(affine.m11)
    , m12(affine.m12)
    , m13(affine.m13)
    , m20(affine.m20)
    , m21(affine.m21)
    , m22(affine.m22)
    , m23(affine.m23)
    , m30(T{ 0 })
    , m31(T{ 0 })
    , m32(T{ 0 })
    , m33(T{ 1 })
{}

template <concepts::IsFloatingPoint T>
constexpr Matrix4x4<T> Matrix4x4<T>::zero() noexcept
{
    return Matrix4x4<T>{};
}

template <concepts::IsFloatingPoint T>
constexpr Matrix4x4<T> Matrix4x4<T>::identity() noexcept
{
    return Matrix4x4<T>{ T{ 1 } };
}

template <concepts::IsFloatingPoint T>
constexpr Matrix4x4<T> Matrix4x4<T>::fromRows(
    const Vector4<T>& row0, const Vector4<T>& row1, const Vector4<T>& row2, const Vector4<T>& row3
) noexcept
{
    return Matrix4x4<T>{ row0, row1, row2, row3 };
}

template <concepts::IsFloatingPoint T>
constexpr Matrix4x4<T> Matrix4x4<T>::fromColumns(
    const Vector4<T>& col0, const Vector4<T>& col1, const Vector4<T>& col2, const Vector4<T>& col3
) noexcept
{
    return Matrix4x4<T>{ col0.x, col1.x, col2.x, col3.x, col0.y, col1.y, col2.y, col3.y,
                         col0.z, col1.z, col2.z, col3.z, col0.w, col1.w, col2.w, col3.w };
}

template <concepts::IsFloatingPoint T>
constexpr Matrix4x4<T> Matrix4x4<T>::translation(const Vector3<T>& t) noexcept
{
    return translation(t.x, t.y, t.z);
}

template <concepts::IsFloatingPoint T>
constexpr Matrix4x4<T> Matrix4x4<T>::translation(const T tx, const T ty, const T tz) noexcept
{
    return Matrix4x4<T>{ T{ 1 }, T{ 0 }, T{ 0 }, tx, T{ 0 }, T{ 1 }, T{ 0 }, ty,
                         T{ 0 }, T{ 0 }, T{ 1 }, tz, T{ 0 }, T{ 0 }, T{ 0 }, T{ 1 } };
}

template <concepts::IsFloatingPoint T>
constexpr Matrix4x4<T> Matrix4x4<T>::scale(const Vector3<T>& s) noexcept
{
    return scale(s.x, s.y, s.z);
}

template <concepts::IsFloatingPoint T>
constexpr Matrix4x4<T> Matrix4x4<T>::scale(const T sx, const T sy, const T sz) noexcept
{
    return Matrix4x4<T>{ sx,     T{ 0 }, T{ 0 }, T{ 0 }, T{ 0 }, sy,     T{ 0 }, T{ 0 },
                         T{ 0 }, T{ 0 }, sz,     T{ 0 }, T{ 0 }, T{ 0 }, T{ 0 }, T{ 1 } };
}

template <concepts::IsFloatingPoint T>
Matrix4x4<T> Matrix4x4<T>::rotationX(const T radians) noexcept
{
    return Matrix4x4<T>{ Matrix3x3<T>::rotationX(radians) };
}

template <concepts::IsFloatingPoint T>
Matrix4x4<T> Matrix4x4<T>::rotationY(const T radians) noexcept
{
    return Matrix4x4<T>{ Matrix3x3<T>::rotationY(radians) };
}

template <concepts::IsFloatingPoint T>
Matrix4x4<T> Matrix4x4<T>::rotationZ(const T radians) noexcept
{
    return Matrix4x4<T>{ Matrix3x3<T>::rotationZ(radians) };
}

template <concepts::IsFloatingPoint T>
Matrix4x4<T> Matrix4x4<T>::rotationAxis(const Vector3<T>& unitAxis, const T radians) noexcept
{
    return Matrix4x4<T>{ Matrix3x3<T>::rotationAxis(unitAxis, radians) };
}

template <concepts::IsFloatingPoint T>
constexpr Matrix4x4<T> Matrix4x4<T>::fromQuaternion(const T x, const T y, const T z, const T w) noexcept
{
    return Matrix4x4<T>{ Matrix3x3<T>::fromQuaternion(x, y, z, w) };
}

template <concepts::IsFloatingPoint T>
Matrix4x4<T> Matrix4x4<T>::trs(
    const Vector3<T>& trans, const Vector3<T>& rotAxis, const T rotRadians, const Vector3<T>& scaleVec
) noexcept
{
    const Matrix3x3<T> linear = Matrix3x3<T>::rotationAxis(rotAxis, rotRadians) * Matrix3x3<T>::scale(scaleVec);
    return Matrix4x4<T>{ linear, trans };
}

template <concepts::IsFloatingPoint T>
Matrix4x4<T> Matrix4x4<T>::lookAtLH(const Vector3<T>& eye, const Vector3<T>& target, const Vector3<T>& up) noexcept
{
    const Vector3<T> zAxis = (target - eye).getSafeNormal();
    const Vector3<T> xAxis = Vector3<T>::cross(up, zAxis).getSafeNormal();
    const Vector3<T> yAxis = Vector3<T>::cross(zAxis, xAxis);

    return Matrix4x4<T>{ xAxis.x, xAxis.y, xAxis.z, -Vector3<T>::dot(xAxis, eye),
                         yAxis.x, yAxis.y, yAxis.z, -Vector3<T>::dot(yAxis, eye),
                         zAxis.x, zAxis.y, zAxis.z, -Vector3<T>::dot(zAxis, eye),
                         T{ 0 },  T{ 0 },  T{ 0 },  T{ 1 } };
}

template <concepts::IsFloatingPoint T>
Matrix4x4<T> Matrix4x4<T>::lookAtRH(const Vector3<T>& eye, const Vector3<T>& target, const Vector3<T>& up) noexcept
{
    const Vector3<T> zAxis = (eye - target).getSafeNormal();
    const Vector3<T> xAxis = Vector3<T>::cross(up, zAxis).getSafeNormal();
    const Vector3<T> yAxis = Vector3<T>::cross(zAxis, xAxis);

    return Matrix4x4<T>{ xAxis.x, xAxis.y, xAxis.z, -Vector3<T>::dot(xAxis, eye),
                         yAxis.x, yAxis.y, yAxis.z, -Vector3<T>::dot(yAxis, eye),
                         zAxis.x, zAxis.y, zAxis.z, -Vector3<T>::dot(zAxis, eye),
                         T{ 0 },  T{ 0 },  T{ 0 },  T{ 1 } };
}

template <concepts::IsFloatingPoint T>
Matrix4x4<T> Matrix4x4<T>::perspectiveLH(const T fovYRadians, const T aspectRatio, const T nearZ, const T farZ) noexcept
{
    const T yScale = T{ 1 } / std::tan(fovYRadians * T{ 0.5 });
    const T xScale = yScale / aspectRatio;
    const T zScale = farZ / (farZ - nearZ);

    return Matrix4x4<T>{ xScale, T{ 0 }, T{ 0 }, T{ 0 },          T{ 0 }, yScale, T{ 0 }, T{ 0 },
                         T{ 0 }, T{ 0 }, zScale, -zScale * nearZ, T{ 0 }, T{ 0 }, T{ 1 }, T{ 0 } };
}

template <concepts::IsFloatingPoint T>
Matrix4x4<T> Matrix4x4<T>::perspectiveRH(const T fovYRadians, const T aspectRatio, const T nearZ, const T farZ) noexcept
{
    const T yScale = T{ 1 } / std::tan(fovYRadians * T{ 0.5 });
    const T xScale = yScale / aspectRatio;
    const T zScale = farZ / (nearZ - farZ);

    return Matrix4x4<T>{ xScale, T{ 0 }, T{ 0 }, T{ 0 },         T{ 0 }, yScale, T{ 0 },  T{ 0 },
                         T{ 0 }, T{ 0 }, zScale, zScale * nearZ, T{ 0 }, T{ 0 }, T{ -1 }, T{ 0 } };
}

template <concepts::IsFloatingPoint T>
Matrix4x4<T>
    Matrix4x4<T>::perspectiveReverseZLH(const T fovYRadians, const T aspectRatio, const T nearZ, const T farZ) noexcept
{
    const T yScale = T{ 1 } / std::tan(fovYRadians * T{ 0.5 });
    const T xScale = yScale / aspectRatio;
    const T zScale = nearZ / (nearZ - farZ);

    return Matrix4x4<T>{ xScale, T{ 0 }, T{ 0 }, T{ 0 },         T{ 0 }, yScale, T{ 0 }, T{ 0 },
                         T{ 0 }, T{ 0 }, zScale, -zScale * farZ, T{ 0 }, T{ 0 }, T{ 1 }, T{ 0 } };
}

template <concepts::IsFloatingPoint T>
Matrix4x4<T>
    Matrix4x4<T>::perspectiveReverseZRH(const T fovYRadians, const T aspectRatio, const T nearZ, const T farZ) noexcept
{
    const T yScale = T{ 1 } / std::tan(fovYRadians * T{ 0.5 });
    const T xScale = yScale / aspectRatio;
    const T zScale = nearZ / (farZ - nearZ);

    return Matrix4x4<T>{ xScale, T{ 0 }, T{ 0 }, T{ 0 },        T{ 0 }, yScale, T{ 0 },  T{ 0 },
                         T{ 0 }, T{ 0 }, zScale, zScale * farZ, T{ 0 }, T{ 0 }, T{ -1 }, T{ 0 } };
}

template <concepts::IsFloatingPoint T>
Matrix4x4<T>
    Matrix4x4<T>::perspectiveInfiniteReverseZLH(const T fovYRadians, const T aspectRatio, const T nearZ) noexcept
{
    const T yScale = T{ 1 } / std::tan(fovYRadians * T{ 0.5 });
    const T xScale = yScale / aspectRatio;

    return Matrix4x4<T>{ xScale, T{ 0 }, T{ 0 }, T{ 0 }, T{ 0 }, yScale, T{ 0 }, T{ 0 },
                         T{ 0 }, T{ 0 }, T{ 0 }, nearZ,  T{ 0 }, T{ 0 }, T{ 1 }, T{ 0 } };
}

template <concepts::IsFloatingPoint T>
Matrix4x4<T>
    Matrix4x4<T>::perspectiveInfiniteReverseZRH(const T fovYRadians, const T aspectRatio, const T nearZ) noexcept
{
    const T yScale = T{ 1 } / std::tan(fovYRadians * T{ 0.5 });
    const T xScale = yScale / aspectRatio;

    return Matrix4x4<T>{ xScale, T{ 0 }, T{ 0 }, T{ 0 }, T{ 0 }, yScale, T{ 0 },  T{ 0 },
                         T{ 0 }, T{ 0 }, T{ 0 }, nearZ,  T{ 0 }, T{ 0 }, T{ -1 }, T{ 0 } };
}

template <concepts::IsFloatingPoint T>
constexpr Matrix4x4<T> Matrix4x4<T>::orthographicLH(const T width, const T height, const T nearZ, const T farZ) noexcept
{
    const T invRange = T{ 1 } / (farZ - nearZ);
    return Matrix4x4<T>{ T{ 2 } / width, T{ 0 }, T{ 0 }, T{ 0 }, T{ 0 },   T{ 2 } / height,
                         T{ 0 },         T{ 0 }, T{ 0 }, T{ 0 }, invRange, -invRange * nearZ,
                         T{ 0 },         T{ 0 }, T{ 0 }, T{ 1 } };
}

template <concepts::IsFloatingPoint T>
constexpr Matrix4x4<T> Matrix4x4<T>::orthographicRH(const T width, const T height, const T nearZ, const T farZ) noexcept
{
    const T invRange = T{ 1 } / (nearZ - farZ);
    return Matrix4x4<T>{ T{ 2 } / width, T{ 0 }, T{ 0 },   T{ 0 },           T{ 0 }, T{ 2 } / height, T{ 0 }, T{ 0 },
                         T{ 0 },         T{ 0 }, invRange, invRange * nearZ, T{ 0 }, T{ 0 },          T{ 0 }, T{ 1 } };
}

template <concepts::IsFloatingPoint T>
constexpr Matrix4x4<T>
    Matrix4x4<T>::orthographicReverseZLH(const T width, const T height, const T nearZ, const T farZ) noexcept
{
    const T halfWidth = width * T{ 0.5 };
    const T halfHeight = height * T{ 0.5 };
    return orthographicOffCenterReverseZLH(-halfWidth, halfWidth, -halfHeight, halfHeight, nearZ, farZ);
}

template <concepts::IsFloatingPoint T>
constexpr Matrix4x4<T>
    Matrix4x4<T>::orthographicReverseZRH(const T width, const T height, const T nearZ, const T farZ) noexcept
{
    const T halfWidth = width * T{ 0.5 };
    const T halfHeight = height * T{ 0.5 };
    return orthographicOffCenterReverseZRH(-halfWidth, halfWidth, -halfHeight, halfHeight, nearZ, farZ);
}

template <concepts::IsFloatingPoint T>
constexpr Matrix4x4<T> Matrix4x4<T>::orthographicOffCenterReverseZLH(
    const T left, const T right, const T bottom, const T top, const T nearZ, const T farZ
) noexcept
{
    const T invWidth = T{ 1 } / (right - left);
    const T invHeight = T{ 1 } / (top - bottom);
    const T invDepth = T{ 1 } / (nearZ - farZ);
    return Matrix4x4<T>{ T{ 2 } * invWidth,
                         T{ 0 },
                         T{ 0 },
                         -(right + left) * invWidth,
                         T{ 0 },
                         T{ 2 } * invHeight,
                         T{ 0 },
                         -(top + bottom) * invHeight,
                         T{ 0 },
                         T{ 0 },
                         invDepth,
                         -farZ * invDepth,
                         T{ 0 },
                         T{ 0 },
                         T{ 0 },
                         T{ 1 } };
}

template <concepts::IsFloatingPoint T>
constexpr Matrix4x4<T> Matrix4x4<T>::orthographicOffCenterReverseZRH(
    const T left, const T right, const T bottom, const T top, const T nearZ, const T farZ
) noexcept
{
    const T invWidth = T{ 1 } / (right - left);
    const T invHeight = T{ 1 } / (top - bottom);
    const T invDepth = T{ 1 } / (nearZ - farZ);
    return Matrix4x4<T>{ T{ 2 } * invWidth,
                         T{ 0 },
                         T{ 0 },
                         -(right + left) * invWidth,
                         T{ 0 },
                         T{ 2 } * invHeight,
                         T{ 0 },
                         -(top + bottom) * invHeight,
                         T{ 0 },
                         T{ 0 },
                         -invDepth,
                         -farZ * invDepth,
                         T{ 0 },
                         T{ 0 },
                         T{ 0 },
                         T{ 1 } };
}

template <concepts::IsFloatingPoint T>
constexpr T* Matrix4x4<T>::data() noexcept
{
    return &m00;
}

template <concepts::IsFloatingPoint T>
constexpr const T* Matrix4x4<T>::data() const noexcept
{
    return &m00;
}

template <concepts::IsFloatingPoint T>
constexpr T& Matrix4x4<T>::operator()(const gp::USize row, const gp::USize col) noexcept
{
    GP_ASSERT(row < 4 && col < 4, "Matrix4x4 index out of bounds.");
    return data()[(row * 4) + col];
}

template <concepts::IsFloatingPoint T>
constexpr const T& Matrix4x4<T>::operator()(const gp::USize row, const gp::USize col) const noexcept
{
    GP_ASSERT(row < 4 && col < 4, "Matrix4x4 index out of bounds.");
    return data()[(row * 4) + col];
}

template <concepts::IsFloatingPoint T>
constexpr Vector4<T> Matrix4x4<T>::getRow(const gp::USize row) const noexcept
{
    GP_ASSERT(row < 4, "Matrix4x4 row index out of bounds.");
    if (row == 0)
    {
        return Vector4<T>{ m00, m01, m02, m03 };
    }
    if (row == 1)
    {
        return Vector4<T>{ m10, m11, m12, m13 };
    }
    if (row == 2)
    {
        return Vector4<T>{ m20, m21, m22, m23 };
    }
    return Vector4<T>{ m30, m31, m32, m33 };
}

template <concepts::IsFloatingPoint T>
constexpr void Matrix4x4<T>::setRow(const gp::USize row, const Vector4<T>& v) noexcept
{
    GP_ASSERT(row < 4, "Matrix4x4 row index out of bounds.");
    if (row == 0)
    {
        m00 = v.x;
        m01 = v.y;
        m02 = v.z;
        m03 = v.w;
    }
    else if (row == 1)
    {
        m10 = v.x;
        m11 = v.y;
        m12 = v.z;
        m13 = v.w;
    }
    else if (row == 2)
    {
        m20 = v.x;
        m21 = v.y;
        m22 = v.z;
        m23 = v.w;
    }
    else
    {
        m30 = v.x;
        m31 = v.y;
        m32 = v.z;
        m33 = v.w;
    }
}

template <concepts::IsFloatingPoint T>
constexpr Vector4<T> Matrix4x4<T>::getColumn(const gp::USize col) const noexcept
{
    GP_ASSERT(col < 4, "Matrix4x4 column index out of bounds.");
    if (col == 0)
    {
        return Vector4<T>{ m00, m10, m20, m30 };
    }
    if (col == 1)
    {
        return Vector4<T>{ m01, m11, m21, m31 };
    }
    if (col == 2)
    {
        return Vector4<T>{ m02, m12, m22, m32 };
    }
    return Vector4<T>{ m03, m13, m23, m33 };
}

template <concepts::IsFloatingPoint T>
constexpr void Matrix4x4<T>::setColumn(const gp::USize col, const Vector4<T>& v) noexcept
{
    GP_ASSERT(col < 4, "Matrix4x4 column index out of bounds.");
    if (col == 0)
    {
        m00 = v.x;
        m10 = v.y;
        m20 = v.z;
        m30 = v.w;
    }
    else if (col == 1)
    {
        m01 = v.x;
        m11 = v.y;
        m21 = v.z;
        m31 = v.w;
    }
    else if (col == 2)
    {
        m02 = v.x;
        m12 = v.y;
        m22 = v.z;
        m32 = v.w;
    }
    else
    {
        m03 = v.x;
        m13 = v.y;
        m23 = v.z;
        m33 = v.w;
    }
}

template <concepts::IsFloatingPoint T>
constexpr Vector4<T> Matrix4x4<T>::diagonal() const noexcept
{
    return Vector4<T>{ m00, m11, m22, m33 };
}

template <concepts::IsFloatingPoint T>
constexpr T Matrix4x4<T>::trace() const noexcept
{
    return m00 + m11 + m22 + m33;
}

template <concepts::IsFloatingPoint T>
constexpr Matrix3x3<T> Matrix4x4<T>::toMatrix3x3() const noexcept
{
    return Matrix3x3<T>{ m00, m01, m02, m10, m11, m12, m20, m21, m22 };
}

template <concepts::IsFloatingPoint T>
constexpr Matrix3x4<T> Matrix4x4<T>::toMatrix3x4() const noexcept
{
    return Matrix3x4<T>{ m00, m01, m02, m03, m10, m11, m12, m13, m20, m21, m22, m23 };
}

template <concepts::IsFloatingPoint T>
constexpr Vector3<T> Matrix4x4<T>::getTranslation() const noexcept
{
    return Vector3<T>{ m03, m13, m23 };
}

template <concepts::IsFloatingPoint T>
constexpr void Matrix4x4<T>::setTranslation(const Vector3<T>& t) noexcept
{
    m03 = t.x;
    m13 = t.y;
    m23 = t.z;
}

template <concepts::IsFloatingPoint T>
Vector3<T> Matrix4x4<T>::getScale() const noexcept
{
    return toMatrix3x3().getScale();
}

template <concepts::IsFloatingPoint T>
constexpr Matrix4x4<T> Matrix4x4<T>::inversedAffine(const Matrix4x4<T>& fallback, const T epsilon) const noexcept
{
    Matrix3x4<T> inv34{};
    if (!toMatrix3x4().tryInverse(inv34, epsilon))
    {
        return fallback;
    }
    return Matrix4x4<T>{ inv34 };
}

template <concepts::IsFloatingPoint T>
constexpr Matrix4x4<T> Matrix4x4<T>::inversedRigid() const noexcept
{
    return Matrix4x4<T>{ toMatrix3x4().inversedRigid() };
}

template <concepts::IsFloatingPoint T>
constexpr Matrix4x4<T> Matrix4x4<T>::transposed() const noexcept
{
    if !consteval
    {
        if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
        {
            return fromSimd(simd::matrixTranspose(toSimd()));
        }
    }
    return Matrix4x4<T>{ m00, m10, m20, m30, m01, m11, m21, m31, m02, m12, m22, m32, m03, m13, m23, m33 };
}

template <concepts::IsFloatingPoint T>
constexpr Matrix4x4<T>& Matrix4x4<T>::transpose() noexcept
{
    *this = transposed();
    return *this;
}

template <concepts::IsFloatingPoint T>
constexpr T Matrix4x4<T>::determinant() const noexcept
{
    if !consteval
    {
        if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
        {
            return simd::scalarCast(simd::matrixDeterminant(toSimd()));
        }
    }

    const T s0 = (m00 * m11) - (m10 * m01);
    const T s1 = (m00 * m12) - (m10 * m02);
    const T s2 = (m00 * m13) - (m10 * m03);
    const T s3 = (m01 * m12) - (m11 * m02);
    const T s4 = (m01 * m13) - (m11 * m03);
    const T s5 = (m02 * m13) - (m12 * m03);

    const T c5 = (m22 * m33) - (m32 * m23);
    const T c4 = (m21 * m33) - (m31 * m23);
    const T c3 = (m21 * m32) - (m31 * m22);
    const T c2 = (m20 * m33) - (m30 * m23);
    const T c1 = (m20 * m32) - (m30 * m22);
    const T c0 = (m20 * m31) - (m30 * m21);

    return (s0 * c5) - (s1 * c4) + (s2 * c3) + (s3 * c2) - (s4 * c1) + (s5 * c0);
}

template <concepts::IsFloatingPoint T>
constexpr Matrix4x4<T> Matrix4x4<T>::adjugate() const noexcept
{
    if !consteval
    {
        if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
        {
            return fromSimd(simd::matrixAdjugate(toSimd()));
        }
    }

    const T s0 = (m00 * m11) - (m10 * m01);
    const T s1 = (m00 * m12) - (m10 * m02);
    const T s2 = (m00 * m13) - (m10 * m03);
    const T s3 = (m01 * m12) - (m11 * m02);
    const T s4 = (m01 * m13) - (m11 * m03);
    const T s5 = (m02 * m13) - (m12 * m03);

    const T c5 = (m22 * m33) - (m32 * m23);
    const T c4 = (m21 * m33) - (m31 * m23);
    const T c3 = (m21 * m32) - (m31 * m22);
    const T c2 = (m20 * m33) - (m30 * m23);
    const T c1 = (m20 * m32) - (m30 * m22);
    const T c0 = (m20 * m31) - (m30 * m21);

    return Matrix4x4<T>{ (m11 * c5) - (m12 * c4) + (m13 * c3),  (-m01 * c5) + (m02 * c4) - (m03 * c3),
                         (m31 * s5) - (m32 * s4) + (m33 * s3),  (-m21 * s5) + (m22 * s4) - (m23 * s3),

                         (-m10 * c5) + (m12 * c2) - (m13 * c1), (m00 * c5) - (m02 * c2) + (m03 * c1),
                         (-m30 * s5) + (m32 * s2) - (m33 * s1), (m20 * s5) - (m22 * s2) + (m23 * s1),

                         (m10 * c4) - (m11 * c2) + (m13 * c0),  (-m00 * c4) + (m01 * c2) - (m03 * c0),
                         (m30 * s4) - (m31 * s2) + (m33 * s0),  (-m20 * s4) + (m21 * s2) - (m23 * s0),

                         (-m10 * c3) + (m11 * c1) - (m12 * c0), (m00 * c3) - (m01 * c1) + (m02 * c0),
                         (-m30 * s3) + (m31 * s1) - (m32 * s0), (m20 * s3) - (m21 * s1) + (m22 * s0) };
}

template <concepts::IsFloatingPoint T>
constexpr Matrix4x4<T> Matrix4x4<T>::inversed(const Matrix4x4<T>& fallback, const T epsilon) const noexcept
{
    if !consteval
    {
        if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
        {
            return fromSimd(simd::matrixInverse(toSimd(), fallback.toSimd(), epsilon));
        }
    }

    Matrix4x4<T> out{};
    if (!tryInverse(out, epsilon))
    {
        return fallback;
    }
    return out;
}

template <concepts::IsFloatingPoint T>
constexpr bool Matrix4x4<T>::tryInverse(Matrix4x4<T>& outInverse, const T epsilon) const noexcept
{
    if !consteval
    {
        if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
        {
            const typename simd::SimdTraits<T>::Matrix4x4 s = toSimd();
            const typename simd::SimdTraits<T>::Matrix4x4 adj = simd::matrixAdjugate(s);
            const typename simd::SimdTraits<T>::Vector4 adjCol0 = simd::vectorSet(
                simd::vectorGetX(adj.xAxis),
                simd::vectorGetX(adj.yAxis),
                simd::vectorGetX(adj.zAxis),
                simd::vectorGetX(adj.wAxis)
            );
            const T det = simd::vectorDot(s.xAxis, adjCol0);
            if (simd::scalarAbs(det) <= epsilon)
            {
                return false;
            }
            const typename simd::SimdTraits<T>::Vector4 invDet = simd::vectorSet(T{ 1 } / det);
            outInverse = fromSimd(
                simd::matrixSet(
                    simd::vectorMul(adj.xAxis, invDet),
                    simd::vectorMul(adj.yAxis, invDet),
                    simd::vectorMul(adj.zAxis, invDet),
                    simd::vectorMul(adj.wAxis, invDet)
                )
            );
            return true;
        }
    }

    const Matrix4x4<T> adj = adjugate();
    const T det = (m00 * adj.m00) + (m01 * adj.m10) + (m02 * adj.m20) + (m03 * adj.m30);
    const T absDet = det < T{ 0 } ? -det : det;
    if (absDet <= epsilon)
    {
        return false;
    }

    outInverse = adj * (T{ 1 } / det);
    return true;
}

template <concepts::IsFloatingPoint T>
constexpr Vector4<T> Matrix4x4<T>::transformVector(const Vector4<T>& v) const noexcept
{
    if !consteval
    {
        if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
        {
            const typename simd::SimdTraits<T>::Vector4 vec = simd::vectorLoad(&v.x);
            const typename simd::SimdTraits<T>::Matrix4x4 s = toSimd();
            return Vector4<T>{ simd::vectorDot(s.xAxis, vec),
                               simd::vectorDot(s.yAxis, vec),
                               simd::vectorDot(s.zAxis, vec),
                               simd::vectorDot(s.wAxis, vec) };
        }
    }

    return Vector4<T>{ (m00 * v.x) + (m01 * v.y) + (m02 * v.z) + (m03 * v.w),
                       (m10 * v.x) + (m11 * v.y) + (m12 * v.z) + (m13 * v.w),
                       (m20 * v.x) + (m21 * v.y) + (m22 * v.z) + (m23 * v.w),
                       (m30 * v.x) + (m31 * v.y) + (m32 * v.z) + (m33 * v.w) };
}

template <concepts::IsFloatingPoint T>
constexpr Vector3<T> Matrix4x4<T>::transformPoint(const Vector3<T>& point) const noexcept
{
    if !consteval
    {
        if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
        {
            const typename simd::SimdTraits<T>::Vector4 p = simd::vectorSet(point.x, point.y, point.z, T{ 1 });
            return Vector3<T>{ simd::vectorDot(simd::vectorLoad(&m00), p),
                               simd::vectorDot(simd::vectorLoad(&m10), p),
                               simd::vectorDot(simd::vectorLoad(&m20), p) };
        }
    }

    return Vector3<T>{ (m00 * point.x) + (m01 * point.y) + (m02 * point.z) + m03,
                       (m10 * point.x) + (m11 * point.y) + (m12 * point.z) + m13,
                       (m20 * point.x) + (m21 * point.y) + (m22 * point.z) + m23 };
}

template <concepts::IsFloatingPoint T>
constexpr Vector3<T> Matrix4x4<T>::projectPoint(const Vector3<T>& point) const noexcept
{
    if !consteval
    {
        if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
        {
            const typename simd::SimdTraits<T>::Vector4 p = simd::vectorSet(point.x, point.y, point.z, T{ 1 });
            const typename simd::SimdTraits<T>::Matrix4x4 s = toSimd();
            const typename simd::SimdTraits<T>::Vector4 clip = simd::vectorSet(
                simd::vectorDot(s.xAxis, p),
                simd::vectorDot(s.yAxis, p),
                simd::vectorDot(s.zAxis, p),
                simd::vectorDot(s.wAxis, p)
            );
            const typename simd::SimdTraits<T>::Vector4 invW = simd::vectorSet(T{ 1 } / simd::vectorGetW(clip));
            const typename simd::SimdTraits<T>::Vector4 ndc = simd::vectorMul(clip, invW);
            Vector3<T> out{};
            simd::vectorStore3(ndc, &out.x);
            return out;
        }
    }
    const Vector4<T> clip = transformVector(Vector4<T>{ point.x, point.y, point.z, T{ 1 } });
    const T invW = T{ 1 } / clip.w;
    return Vector3<T>{ clip.x * invW, clip.y * invW, clip.z * invW };
}

template <concepts::IsFloatingPoint T>
constexpr Vector3<T> Matrix4x4<T>::transformDirection(const Vector3<T>& dir) const noexcept
{
    if !consteval
    {
        if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
        {
            const typename simd::SimdTraits<T>::Vector4 d = simd::vectorSet(dir.x, dir.y, dir.z, T{ 0 });
            return Vector3<T>{ simd::vectorDot3(simd::vectorLoad(&m00), d),
                               simd::vectorDot3(simd::vectorLoad(&m10), d),
                               simd::vectorDot3(simd::vectorLoad(&m20), d) };
        }
    }

    return Vector3<T>{ (m00 * dir.x) + (m01 * dir.y) + (m02 * dir.z),
                       (m10 * dir.x) + (m11 * dir.y) + (m12 * dir.z),
                       (m20 * dir.x) + (m21 * dir.y) + (m22 * dir.z) };
}

template <concepts::IsFloatingPoint T>
constexpr bool Matrix4x4<T>::isNearlyEqual(const Matrix4x4<T>& other, const T epsilon) const noexcept
{
    if !consteval
    {
        if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
        {
            return simd::matrixNearEqual(toSimd(), other.toSimd(), epsilon);
        }
    }

    const T d00 = m00 - other.m00;
    const T d01 = m01 - other.m01;
    const T d02 = m02 - other.m02;
    const T d03 = m03 - other.m03;
    const T d10 = m10 - other.m10;
    const T d11 = m11 - other.m11;
    const T d12 = m12 - other.m12;
    const T d13 = m13 - other.m13;
    const T d20 = m20 - other.m20;
    const T d21 = m21 - other.m21;
    const T d22 = m22 - other.m22;
    const T d23 = m23 - other.m23;
    const T d30 = m30 - other.m30;
    const T d31 = m31 - other.m31;
    const T d32 = m32 - other.m32;
    const T d33 = m33 - other.m33;
    return (d00 < T{ 0 } ? -d00 : d00) <= epsilon && (d01 < T{ 0 } ? -d01 : d01) <= epsilon &&
           (d02 < T{ 0 } ? -d02 : d02) <= epsilon && (d03 < T{ 0 } ? -d03 : d03) <= epsilon &&
           (d10 < T{ 0 } ? -d10 : d10) <= epsilon && (d11 < T{ 0 } ? -d11 : d11) <= epsilon &&
           (d12 < T{ 0 } ? -d12 : d12) <= epsilon && (d13 < T{ 0 } ? -d13 : d13) <= epsilon &&
           (d20 < T{ 0 } ? -d20 : d20) <= epsilon && (d21 < T{ 0 } ? -d21 : d21) <= epsilon &&
           (d22 < T{ 0 } ? -d22 : d22) <= epsilon && (d23 < T{ 0 } ? -d23 : d23) <= epsilon &&
           (d30 < T{ 0 } ? -d30 : d30) <= epsilon && (d31 < T{ 0 } ? -d31 : d31) <= epsilon &&
           (d32 < T{ 0 } ? -d32 : d32) <= epsilon && (d33 < T{ 0 } ? -d33 : d33) <= epsilon;
}

template <concepts::IsFloatingPoint T>
constexpr bool Matrix4x4<T>::isIdentity(const T epsilon) const noexcept
{
    return isNearlyEqual(identity(), epsilon);
}

template <concepts::IsFloatingPoint T>
bool Matrix4x4<T>::isFinite() const noexcept
{
    if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
    {
        return simd::matrixIsFinite(toSimd());
    }

    const T* const p = data();
    for (gp::USize i = 0; i < 16; ++i)
    {
        if (!gp::math::isFinite(p[i]))
        {
            return false;
        }
    }
    return true;
}

template <concepts::IsFloatingPoint T>
typename simd::SimdTraits<T>::Matrix4x4 Matrix4x4<T>::toSimd() const noexcept
    requires(std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
{
    return simd::matrixSet(
        simd::vectorLoad(&m00), simd::vectorLoad(&m10), simd::vectorLoad(&m20), simd::vectorLoad(&m30)
    );
}

template <concepts::IsFloatingPoint T>
Matrix4x4<T> Matrix4x4<T>::fromSimd(const typename simd::SimdTraits<T>::Matrix4x4& m) noexcept
    requires(std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
{
    Matrix4x4<T> out{};
    simd::vectorStore(m.xAxis, &out.m00);
    simd::vectorStore(m.yAxis, &out.m10);
    simd::vectorStore(m.zAxis, &out.m20);
    simd::vectorStore(m.wAxis, &out.m30);
    return out;
}

template <concepts::IsFloatingPoint T>
constexpr Matrix4x4<T> Matrix4x4<T>::operator+() const noexcept
{
    return *this;
}

template <concepts::IsFloatingPoint T>
constexpr Matrix4x4<T> Matrix4x4<T>::operator-() const noexcept
{
    if !consteval
    {
        if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
        {
            const typename simd::SimdTraits<T>::Matrix4x4 s = toSimd();
            return fromSimd(
                simd::matrixSet(
                    simd::vectorNeg(s.xAxis),
                    simd::vectorNeg(s.yAxis),
                    simd::vectorNeg(s.zAxis),
                    simd::vectorNeg(s.wAxis)
                )
            );
        }
    }
    return Matrix4x4<T>{
        -m00, -m01, -m02, -m03, -m10, -m11, -m12, -m13, -m20, -m21, -m22, -m23, -m30, -m31, -m32, -m33
    };
}

template <concepts::IsFloatingPoint T>
constexpr Matrix4x4<T>& Matrix4x4<T>::operator+=(const Matrix4x4<T>& rhs) noexcept
{
    if !consteval
    {
        if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
        {
            *this = (*this) + rhs;
            return *this;
        }
    }
    m00 += rhs.m00;
    m01 += rhs.m01;
    m02 += rhs.m02;
    m03 += rhs.m03;
    m10 += rhs.m10;
    m11 += rhs.m11;
    m12 += rhs.m12;
    m13 += rhs.m13;
    m20 += rhs.m20;
    m21 += rhs.m21;
    m22 += rhs.m22;
    m23 += rhs.m23;
    m30 += rhs.m30;
    m31 += rhs.m31;
    m32 += rhs.m32;
    m33 += rhs.m33;
    return *this;
}

template <concepts::IsFloatingPoint T>
constexpr Matrix4x4<T>& Matrix4x4<T>::operator-=(const Matrix4x4<T>& rhs) noexcept
{
    if !consteval
    {
        if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
        {
            *this = (*this) - rhs;
            return *this;
        }
    }
    m00 -= rhs.m00;
    m01 -= rhs.m01;
    m02 -= rhs.m02;
    m03 -= rhs.m03;
    m10 -= rhs.m10;
    m11 -= rhs.m11;
    m12 -= rhs.m12;
    m13 -= rhs.m13;
    m20 -= rhs.m20;
    m21 -= rhs.m21;
    m22 -= rhs.m22;
    m23 -= rhs.m23;
    m30 -= rhs.m30;
    m31 -= rhs.m31;
    m32 -= rhs.m32;
    m33 -= rhs.m33;
    return *this;
}

template <concepts::IsFloatingPoint T>
constexpr Matrix4x4<T>& Matrix4x4<T>::operator*=(const Matrix4x4<T>& rhs) noexcept
{
    *this = (*this) * rhs;
    return *this;
}

template <concepts::IsFloatingPoint T>
constexpr Matrix4x4<T>& Matrix4x4<T>::operator*=(const T scalar) noexcept
{
    if !consteval
    {
        if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
        {
            *this = (*this) * scalar;
            return *this;
        }
    }
    m00 *= scalar;
    m01 *= scalar;
    m02 *= scalar;
    m03 *= scalar;
    m10 *= scalar;
    m11 *= scalar;
    m12 *= scalar;
    m13 *= scalar;
    m20 *= scalar;
    m21 *= scalar;
    m22 *= scalar;
    m23 *= scalar;
    m30 *= scalar;
    m31 *= scalar;
    m32 *= scalar;
    m33 *= scalar;
    return *this;
}

template <concepts::IsFloatingPoint T>
constexpr Matrix4x4<T>& Matrix4x4<T>::operator/=(const T scalar) noexcept
{
    return (*this) *= (T{ 1 } / scalar);
}

template <concepts::IsFloatingPoint T>
constexpr Matrix4x4<T> operator+(const Matrix4x4<T>& lhs, const Matrix4x4<T>& rhs) noexcept
{
    if !consteval
    {
        if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
        {
            const typename simd::SimdTraits<T>::Matrix4x4 a = lhs.toSimd();
            const typename simd::SimdTraits<T>::Matrix4x4 b = rhs.toSimd();
            return Matrix4x4<T>::fromSimd(
                simd::matrixSet(
                    simd::vectorAdd(a.xAxis, b.xAxis),
                    simd::vectorAdd(a.yAxis, b.yAxis),
                    simd::vectorAdd(a.zAxis, b.zAxis),
                    simd::vectorAdd(a.wAxis, b.wAxis)
                )
            );
        }
    }
    Matrix4x4<T> out = lhs;
    out += rhs;
    return out;
}

template <concepts::IsFloatingPoint T>
constexpr Matrix4x4<T> operator-(const Matrix4x4<T>& lhs, const Matrix4x4<T>& rhs) noexcept
{
    if !consteval
    {
        if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
        {
            const typename simd::SimdTraits<T>::Matrix4x4 a = lhs.toSimd();
            const typename simd::SimdTraits<T>::Matrix4x4 b = rhs.toSimd();
            return Matrix4x4<T>::fromSimd(
                simd::matrixSet(
                    simd::vectorSub(a.xAxis, b.xAxis),
                    simd::vectorSub(a.yAxis, b.yAxis),
                    simd::vectorSub(a.zAxis, b.zAxis),
                    simd::vectorSub(a.wAxis, b.wAxis)
                )
            );
        }
    }
    Matrix4x4<T> out = lhs;
    out -= rhs;
    return out;
}

template <concepts::IsFloatingPoint T>
constexpr Matrix4x4<T> operator*(const Matrix4x4<T>& lhs, const Matrix4x4<T>& rhs) noexcept
{
    if !consteval
    {
        if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
        {
            return Matrix4x4<T>::fromSimd(simd::matrixMul(lhs.toSimd(), rhs.toSimd()));
        }
    }

    return Matrix4x4<T>{ (lhs.m00 * rhs.m00) + (lhs.m01 * rhs.m10) + (lhs.m02 * rhs.m20) + (lhs.m03 * rhs.m30),
                         (lhs.m00 * rhs.m01) + (lhs.m01 * rhs.m11) + (lhs.m02 * rhs.m21) + (lhs.m03 * rhs.m31),
                         (lhs.m00 * rhs.m02) + (lhs.m01 * rhs.m12) + (lhs.m02 * rhs.m22) + (lhs.m03 * rhs.m32),
                         (lhs.m00 * rhs.m03) + (lhs.m01 * rhs.m13) + (lhs.m02 * rhs.m23) + (lhs.m03 * rhs.m33),

                         (lhs.m10 * rhs.m00) + (lhs.m11 * rhs.m10) + (lhs.m12 * rhs.m20) + (lhs.m13 * rhs.m30),
                         (lhs.m10 * rhs.m01) + (lhs.m11 * rhs.m11) + (lhs.m12 * rhs.m21) + (lhs.m13 * rhs.m31),
                         (lhs.m10 * rhs.m02) + (lhs.m11 * rhs.m12) + (lhs.m12 * rhs.m22) + (lhs.m13 * rhs.m32),
                         (lhs.m10 * rhs.m03) + (lhs.m11 * rhs.m13) + (lhs.m12 * rhs.m23) + (lhs.m13 * rhs.m33),

                         (lhs.m20 * rhs.m00) + (lhs.m21 * rhs.m10) + (lhs.m22 * rhs.m20) + (lhs.m23 * rhs.m30),
                         (lhs.m20 * rhs.m01) + (lhs.m21 * rhs.m11) + (lhs.m22 * rhs.m21) + (lhs.m23 * rhs.m31),
                         (lhs.m20 * rhs.m02) + (lhs.m21 * rhs.m12) + (lhs.m22 * rhs.m22) + (lhs.m23 * rhs.m32),
                         (lhs.m20 * rhs.m03) + (lhs.m21 * rhs.m13) + (lhs.m22 * rhs.m23) + (lhs.m23 * rhs.m33),

                         (lhs.m30 * rhs.m00) + (lhs.m31 * rhs.m10) + (lhs.m32 * rhs.m20) + (lhs.m33 * rhs.m30),
                         (lhs.m30 * rhs.m01) + (lhs.m31 * rhs.m11) + (lhs.m32 * rhs.m21) + (lhs.m33 * rhs.m31),
                         (lhs.m30 * rhs.m02) + (lhs.m31 * rhs.m12) + (lhs.m32 * rhs.m22) + (lhs.m33 * rhs.m32),
                         (lhs.m30 * rhs.m03) + (lhs.m31 * rhs.m13) + (lhs.m32 * rhs.m23) + (lhs.m33 * rhs.m33) };
}

template <concepts::IsFloatingPoint T>
constexpr Matrix4x4<T> operator*(const Matrix4x4<T>& lhs, const T scalar) noexcept
{
    if !consteval
    {
        if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
        {
            const typename simd::SimdTraits<T>::Matrix4x4 s = lhs.toSimd();
            const typename simd::SimdTraits<T>::Vector4 vScalar = simd::vectorSet(scalar);
            return Matrix4x4<T>::fromSimd(
                simd::matrixSet(
                    simd::vectorMul(s.xAxis, vScalar),
                    simd::vectorMul(s.yAxis, vScalar),
                    simd::vectorMul(s.zAxis, vScalar),
                    simd::vectorMul(s.wAxis, vScalar)
                )
            );
        }
    }
    Matrix4x4<T> out = lhs;
    out *= scalar;
    return out;
}

template <concepts::IsFloatingPoint T>
constexpr Matrix4x4<T> operator*(const T scalar, const Matrix4x4<T>& rhs) noexcept
{
    return rhs * scalar;
}

template <concepts::IsFloatingPoint T>
constexpr Matrix4x4<T> operator/(const Matrix4x4<T>& lhs, const T scalar) noexcept
{
    return lhs * (T{ 1 } / scalar);
}

template <concepts::IsFloatingPoint T>
constexpr Vector4<T> operator*(const Matrix4x4<T>& lhs, const Vector4<T>& rhs) noexcept
{
    return lhs.transformVector(rhs);
}

}   // namespace gp::math
