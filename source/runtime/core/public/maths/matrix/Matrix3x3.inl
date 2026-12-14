// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "maths/base/FloatingPoint.hpp"
#include "maths/matrix/Matrix3x3.hpp"

namespace gp::math
{

template <concepts::IsFloatingPoint T>
constexpr Matrix3x3<T>::Matrix3x3(const T diagonal) noexcept
    : m00(diagonal)
    , m01(T{ 0 })
    , m02(T{ 0 })
    , m10(T{ 0 })
    , m11(diagonal)
    , m12(T{ 0 })
    , m20(T{ 0 })
    , m21(T{ 0 })
    , m22(diagonal)
{}

template <concepts::IsFloatingPoint T>
constexpr Matrix3x3<T>::Matrix3x3(
    const T in00,
    const T in01,
    const T in02,
    const T in10,
    const T in11,
    const T in12,
    const T in20,
    const T in21,
    const T in22
) noexcept
    : m00(in00)
    , m01(in01)
    , m02(in02)
    , m10(in10)
    , m11(in11)
    , m12(in12)
    , m20(in20)
    , m21(in21)
    , m22(in22)
{}

template <concepts::IsFloatingPoint T>
constexpr Matrix3x3<T>::Matrix3x3(const Vector3<T>& row0, const Vector3<T>& row1, const Vector3<T>& row2) noexcept
    : m00(row0.x)
    , m01(row0.y)
    , m02(row0.z)
    , m10(row1.x)
    , m11(row1.y)
    , m12(row1.z)
    , m20(row2.x)
    , m21(row2.y)
    , m22(row2.z)
{}

template <concepts::IsFloatingPoint T>
constexpr Matrix3x3<T> Matrix3x3<T>::zero() noexcept
{
    return Matrix3x3<T>{};
}

template <concepts::IsFloatingPoint T>
constexpr Matrix3x3<T> Matrix3x3<T>::identity() noexcept
{
    return Matrix3x3<T>{ T{ 1 } };
}

template <concepts::IsFloatingPoint T>
constexpr Matrix3x3<T>
    Matrix3x3<T>::fromRows(const Vector3<T>& row0, const Vector3<T>& row1, const Vector3<T>& row2) noexcept
{
    return Matrix3x3<T>{ row0, row1, row2 };
}

template <concepts::IsFloatingPoint T>
constexpr Matrix3x3<T>
    Matrix3x3<T>::fromColumns(const Vector3<T>& col0, const Vector3<T>& col1, const Vector3<T>& col2) noexcept
{
    return Matrix3x3<T>{ col0.x, col1.x, col2.x, col0.y, col1.y, col2.y, col0.z, col1.z, col2.z };
}

template <concepts::IsFloatingPoint T>
constexpr Matrix3x3<T> Matrix3x3<T>::scale(const T sx, const T sy, const T sz) noexcept
{
    return Matrix3x3<T>{ sx, T{ 0 }, T{ 0 }, T{ 0 }, sy, T{ 0 }, T{ 0 }, T{ 0 }, sz };
}

template <concepts::IsFloatingPoint T>
constexpr Matrix3x3<T> Matrix3x3<T>::scale(const Vector3<T>& s) noexcept
{
    return scale(s.x, s.y, s.z);
}

template <concepts::IsFloatingPoint T>
Matrix3x3<T> Matrix3x3<T>::rotationX(const T radians) noexcept
{
    const T c = std::cos(radians);
    const T s = std::sin(radians);
    return Matrix3x3<T>{ T{ 1 }, T{ 0 }, T{ 0 }, T{ 0 }, c, -s, T{ 0 }, s, c };
}

template <concepts::IsFloatingPoint T>
Matrix3x3<T> Matrix3x3<T>::rotationY(const T radians) noexcept
{
    const T c = std::cos(radians);
    const T s = std::sin(radians);
    return Matrix3x3<T>{ c, T{ 0 }, s, T{ 0 }, T{ 1 }, T{ 0 }, -s, T{ 0 }, c };
}

template <concepts::IsFloatingPoint T>
Matrix3x3<T> Matrix3x3<T>::rotationZ(const T radians) noexcept
{
    const T c = std::cos(radians);
    const T s = std::sin(radians);
    return Matrix3x3<T>{ c, -s, T{ 0 }, s, c, T{ 0 }, T{ 0 }, T{ 0 }, T{ 1 } };
}

template <concepts::IsFloatingPoint T>
Matrix3x3<T> Matrix3x3<T>::rotationAxis(const Vector3<T>& unitAxis, const T radians) noexcept
{
    const T c = std::cos(radians);
    const T s = std::sin(radians);
    const T t = T{ 1 } - c;
    const T x = unitAxis.x;
    const T y = unitAxis.y;
    const T z = unitAxis.z;

    return Matrix3x3<T>{ (t * x * x) + c,       (t * x * y) - (s * z), (t * x * z) + (s * y),
                         (t * x * y) + (s * z), (t * y * y) + c,       (t * y * z) - (s * x),
                         (t * x * z) - (s * y), (t * y * z) + (s * x), (t * z * z) + c };
}

template <concepts::IsFloatingPoint T>
constexpr Matrix3x3<T> Matrix3x3<T>::fromQuaternion(const T x, const T y, const T z, const T w) noexcept
{
    const T x2 = x + x;
    const T y2 = y + y;
    const T z2 = z + z;
    const T xx = x * x2;
    const T xy = x * y2;
    const T xz = x * z2;
    const T yy = y * y2;
    const T yz = y * z2;
    const T zz = z * z2;
    const T wx = w * x2;
    const T wy = w * y2;
    const T wz = w * z2;

    return Matrix3x3<T>{ T{ 1 } - (yy + zz), xy - wz, xz + wy, xy + wz, T{ 1 } - (xx + zz), yz - wx, xz - wy, yz + wx,
                         T{ 1 } - (xx + yy) };
}

template <concepts::IsFloatingPoint T>
constexpr T* Matrix3x3<T>::data() noexcept
{
    return &m00;
}

template <concepts::IsFloatingPoint T>
constexpr const T* Matrix3x3<T>::data() const noexcept
{
    return &m00;
}

template <concepts::IsFloatingPoint T>
constexpr T& Matrix3x3<T>::operator()(const gp::USize row, const gp::USize col) noexcept
{
    GP_ASSERT(row < 3 && col < 3, "Matrix3x3 index out of bounds.");
    return data()[(row * 3) + col];
}

template <concepts::IsFloatingPoint T>
constexpr const T& Matrix3x3<T>::operator()(const gp::USize row, const gp::USize col) const noexcept
{
    GP_ASSERT(row < 3 && col < 3, "Matrix3x3 index out of bounds.");
    return data()[(row * 3) + col];
}

template <concepts::IsFloatingPoint T>
constexpr Vector3<T> Matrix3x3<T>::getRow(const gp::USize row) const noexcept
{
    GP_ASSERT(row < 3, "Matrix3x3 row index out of bounds.");
    if (row == 0)
    {
        return Vector3<T>{ m00, m01, m02 };
    }
    if (row == 1)
    {
        return Vector3<T>{ m10, m11, m12 };
    }
    return Vector3<T>{ m20, m21, m22 };
}

template <concepts::IsFloatingPoint T>
constexpr void Matrix3x3<T>::setRow(const gp::USize row, const Vector3<T>& v) noexcept
{
    GP_ASSERT(row < 3, "Matrix3x3 row index out of bounds.");
    if (row == 0)
    {
        m00 = v.x;
        m01 = v.y;
        m02 = v.z;
    }
    else if (row == 1)
    {
        m10 = v.x;
        m11 = v.y;
        m12 = v.z;
    }
    else
    {
        m20 = v.x;
        m21 = v.y;
        m22 = v.z;
    }
}

template <concepts::IsFloatingPoint T>
constexpr Vector3<T> Matrix3x3<T>::getColumn(const gp::USize col) const noexcept
{
    GP_ASSERT(col < 3, "Matrix3x3 column index out of bounds.");
    if (col == 0)
    {
        return Vector3<T>{ m00, m10, m20 };
    }
    if (col == 1)
    {
        return Vector3<T>{ m01, m11, m21 };
    }
    return Vector3<T>{ m02, m12, m22 };
}

template <concepts::IsFloatingPoint T>
constexpr void Matrix3x3<T>::setColumn(const gp::USize col, const Vector3<T>& v) noexcept
{
    GP_ASSERT(col < 3, "Matrix3x3 column index out of bounds.");
    if (col == 0)
    {
        m00 = v.x;
        m10 = v.y;
        m20 = v.z;
    }
    else if (col == 1)
    {
        m01 = v.x;
        m11 = v.y;
        m21 = v.z;
    }
    else
    {
        m02 = v.x;
        m12 = v.y;
        m22 = v.z;
    }
}

template <concepts::IsFloatingPoint T>
constexpr Vector3<T> Matrix3x3<T>::diagonal() const noexcept
{
    return Vector3<T>{ m00, m11, m22 };
}

template <concepts::IsFloatingPoint T>
constexpr T Matrix3x3<T>::trace() const noexcept
{
    return m00 + m11 + m22;
}

template <concepts::IsFloatingPoint T>
Vector3<T> Matrix3x3<T>::getScale() const noexcept
{
    if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
    {
        const typename simd::SimdTraits<T>::Matrix3x3 cols = simd::matrixTranspose(toSimd());
        return Vector3<T>{ simd::vectorLength3(cols.xAxis),
                           simd::vectorLength3(cols.yAxis),
                           simd::vectorLength3(cols.zAxis) };
    }
    return Vector3<T>{ getColumn(0).length(), getColumn(1).length(), getColumn(2).length() };
}

template <concepts::IsFloatingPoint T>
Matrix3x3<T> Matrix3x3<T>::removeScale() const noexcept
{
    if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
    {
        const typename simd::SimdTraits<T>::Matrix3x3 cols = simd::matrixTranspose(toSimd());
        return fromSimd(simd::matrixTranspose(simd::matrixRemoveScale(cols)));
    }
    return fromColumns(getColumn(0).getSafeNormal(), getColumn(1).getSafeNormal(), getColumn(2).getSafeNormal());
}

template <concepts::IsFloatingPoint T>
constexpr Matrix3x3<T> Matrix3x3<T>::transposed() const noexcept
{
    if !consteval
    {
        if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
        {
            return fromSimd(simd::matrixTranspose(toSimd()));
        }
    }
    return Matrix3x3<T>{ m00, m10, m20, m01, m11, m21, m02, m12, m22 };
}

template <concepts::IsFloatingPoint T>
constexpr Matrix3x3<T>& Matrix3x3<T>::transpose() noexcept
{
    *this = transposed();
    return *this;
}

template <concepts::IsFloatingPoint T>
constexpr T Matrix3x3<T>::determinant() const noexcept
{
    if !consteval
    {
        if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
        {
            return simd::scalarCast(simd::matrixDeterminant(toSimd()));
        }
    }
    return (m00 * ((m11 * m22) - (m12 * m21))) - (m01 * ((m10 * m22) - (m12 * m20))) +
           (m02 * ((m10 * m21) - (m11 * m20)));
}

template <concepts::IsFloatingPoint T>
constexpr Matrix3x3<T> Matrix3x3<T>::cofactor() const noexcept
{
    if !consteval
    {
        if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
        {
            return fromSimd(simd::matrixCofactor(toSimd()));
        }
    }
    return Matrix3x3<T>{ (m11 * m22) - (m12 * m21),    -((m10 * m22) - (m12 * m20)), (m10 * m21) - (m11 * m20),
                         -((m01 * m22) - (m02 * m21)), (m00 * m22) - (m02 * m20),    -((m00 * m21) - (m01 * m20)),
                         (m01 * m12) - (m02 * m11),    -((m00 * m12) - (m02 * m10)), (m00 * m11) - (m01 * m10) };
}

template <concepts::IsFloatingPoint T>
constexpr Matrix3x3<T> Matrix3x3<T>::adjugate() const noexcept
{
    if !consteval
    {
        if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
        {
            return fromSimd(simd::matrixAdjugate(toSimd()));
        }
    }
    return cofactor().transposed();
}

template <concepts::IsFloatingPoint T>
constexpr Matrix3x3<T> Matrix3x3<T>::inversed(const Matrix3x3<T>& fallback, const T epsilon) const noexcept
{
    if !consteval
    {
        if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
        {
            return fromSimd(simd::matrixInverse(toSimd(), fallback.toSimd(), epsilon));
        }
    }

    const Matrix3x3<T> cof = cofactor();
    const T det = (m00 * cof.m00) + (m01 * cof.m01) + (m02 * cof.m02);
    const T absDet = det < T{ 0 } ? -det : det;
    if (absDet <= epsilon)
    {
        return fallback;
    }
    return cof.transposed() * (T{ 1 } / det);
}

template <concepts::IsFloatingPoint T>
constexpr bool Matrix3x3<T>::tryInverse(Matrix3x3<T>& outInverse, const T epsilon) const noexcept
{
    if !consteval
    {
        if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
        {
            const typename simd::SimdTraits<T>::Matrix3x3 s = toSimd();
            const typename simd::SimdTraits<T>::Matrix3x3 cof = simd::matrixCofactor(s);
            const T det = simd::vectorDot3(s.xAxis, cof.xAxis);
            if (simd::scalarAbs(det) <= epsilon)
            {
                return false;
            }
            const typename simd::SimdTraits<T>::Matrix3x3 adj = simd::matrixTranspose(cof);
            const typename simd::SimdTraits<T>::Vector4 invDet = simd::vectorSet(T{ 1 } / det);
            outInverse = fromSimd(
                simd::matrixSet(
                    simd::vectorMul(adj.xAxis, invDet),
                    simd::vectorMul(adj.yAxis, invDet),
                    simd::vectorMul(adj.zAxis, invDet)
                )
            );
            return true;
        }
    }

    const Matrix3x3<T> cof = cofactor();
    const T det = (m00 * cof.m00) + (m01 * cof.m01) + (m02 * cof.m02);
    const T absDet = det < T{ 0 } ? -det : det;
    if (absDet <= epsilon)
    {
        return false;
    }
    outInverse = cof.transposed() * (T{ 1 } / det);
    return true;
}

template <concepts::IsFloatingPoint T>
constexpr Vector3<T> Matrix3x3<T>::transformVector(const Vector3<T>& v) const noexcept
{
    if !consteval
    {
        if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
        {
            const typename simd::SimdTraits<T>::Vector4 vec = simd::vectorSet(v.x, v.y, v.z, T{ 0 });
            const typename simd::SimdTraits<T>::Matrix3x3 s = toSimd();
            return Vector3<T>{ simd::vectorDot3(s.xAxis, vec),
                               simd::vectorDot3(s.yAxis, vec),
                               simd::vectorDot3(s.zAxis, vec) };
        }
    }

    return Vector3<T>{ (m00 * v.x) + (m01 * v.y) + (m02 * v.z),
                       (m10 * v.x) + (m11 * v.y) + (m12 * v.z),
                       (m20 * v.x) + (m21 * v.y) + (m22 * v.z) };
}

template <concepts::IsFloatingPoint T>
constexpr bool Matrix3x3<T>::isNearlyEqual(const Matrix3x3<T>& other, const T epsilon) const noexcept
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
    const T d10 = m10 - other.m10;
    const T d11 = m11 - other.m11;
    const T d12 = m12 - other.m12;
    const T d20 = m20 - other.m20;
    const T d21 = m21 - other.m21;
    const T d22 = m22 - other.m22;
    return (d00 < T{ 0 } ? -d00 : d00) <= epsilon && (d01 < T{ 0 } ? -d01 : d01) <= epsilon &&
           (d02 < T{ 0 } ? -d02 : d02) <= epsilon && (d10 < T{ 0 } ? -d10 : d10) <= epsilon &&
           (d11 < T{ 0 } ? -d11 : d11) <= epsilon && (d12 < T{ 0 } ? -d12 : d12) <= epsilon &&
           (d20 < T{ 0 } ? -d20 : d20) <= epsilon && (d21 < T{ 0 } ? -d21 : d21) <= epsilon &&
           (d22 < T{ 0 } ? -d22 : d22) <= epsilon;
}

template <concepts::IsFloatingPoint T>
constexpr bool Matrix3x3<T>::isIdentity(const T epsilon) const noexcept
{
    return isNearlyEqual(identity(), epsilon);
}

template <concepts::IsFloatingPoint T>
bool Matrix3x3<T>::isFinite() const noexcept
{
    if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
    {
        return simd::matrixIsFinite(toSimd());
    }
    const T* const p = data();
    for (gp::USize i = 0; i < 9; ++i)
    {
        if (!gp::math::isFinite(p[i]))
        {
            return false;
        }
    }
    return true;
}

template <concepts::IsFloatingPoint T>
typename simd::SimdTraits<T>::Matrix3x3 Matrix3x3<T>::toSimd() const noexcept
    requires(std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
{
    return simd::matrixSet(
        simd::vectorSet(m00, m01, m02, T{ 0 }),
        simd::vectorSet(m10, m11, m12, T{ 0 }),
        simd::vectorSet(m20, m21, m22, T{ 0 })
    );
}

template <concepts::IsFloatingPoint T>
Matrix3x3<T> Matrix3x3<T>::fromSimd(const typename simd::SimdTraits<T>::Matrix3x3& m) noexcept
    requires(std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
{
    Matrix3x3<T> out{};
    simd::vectorStore3(m.xAxis, &out.m00);
    simd::vectorStore3(m.yAxis, &out.m10);
    simd::vectorStore3(m.zAxis, &out.m20);
    return out;
}

template <concepts::IsFloatingPoint T>
constexpr Matrix3x3<T> Matrix3x3<T>::operator+() const noexcept
{
    return *this;
}

template <concepts::IsFloatingPoint T>
constexpr Matrix3x3<T> Matrix3x3<T>::operator-() const noexcept
{
    if !consteval
    {
        if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
        {
            const typename simd::SimdTraits<T>::Matrix3x3 s = toSimd();
            return fromSimd(
                simd::matrixSet(simd::vectorNeg(s.xAxis), simd::vectorNeg(s.yAxis), simd::vectorNeg(s.zAxis))
            );
        }
    }
    return Matrix3x3<T>{ -m00, -m01, -m02, -m10, -m11, -m12, -m20, -m21, -m22 };
}

template <concepts::IsFloatingPoint T>
constexpr Matrix3x3<T>& Matrix3x3<T>::operator+=(const Matrix3x3<T>& rhs) noexcept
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
    m10 += rhs.m10;
    m11 += rhs.m11;
    m12 += rhs.m12;
    m20 += rhs.m20;
    m21 += rhs.m21;
    m22 += rhs.m22;
    return *this;
}

template <concepts::IsFloatingPoint T>
constexpr Matrix3x3<T>& Matrix3x3<T>::operator-=(const Matrix3x3<T>& rhs) noexcept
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
    m10 -= rhs.m10;
    m11 -= rhs.m11;
    m12 -= rhs.m12;
    m20 -= rhs.m20;
    m21 -= rhs.m21;
    m22 -= rhs.m22;
    return *this;
}

template <concepts::IsFloatingPoint T>
constexpr Matrix3x3<T>& Matrix3x3<T>::operator*=(const Matrix3x3<T>& rhs) noexcept
{
    *this = (*this) * rhs;
    return *this;
}

template <concepts::IsFloatingPoint T>
constexpr Matrix3x3<T>& Matrix3x3<T>::operator*=(const T scalar) noexcept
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
    m10 *= scalar;
    m11 *= scalar;
    m12 *= scalar;
    m20 *= scalar;
    m21 *= scalar;
    m22 *= scalar;
    return *this;
}

template <concepts::IsFloatingPoint T>
constexpr Matrix3x3<T>& Matrix3x3<T>::operator/=(const T scalar) noexcept
{
    return (*this) *= (T{ 1 } / scalar);
}

template <concepts::IsFloatingPoint T>
constexpr Matrix3x3<T> operator+(const Matrix3x3<T>& lhs, const Matrix3x3<T>& rhs) noexcept
{
    if !consteval
    {
        if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
        {
            const typename simd::SimdTraits<T>::Matrix3x3 a = lhs.toSimd();
            const typename simd::SimdTraits<T>::Matrix3x3 b = rhs.toSimd();
            return Matrix3x3<T>::fromSimd(
                simd::matrixSet(
                    simd::vectorAdd(a.xAxis, b.xAxis),
                    simd::vectorAdd(a.yAxis, b.yAxis),
                    simd::vectorAdd(a.zAxis, b.zAxis)
                )
            );
        }
    }
    Matrix3x3<T> out = lhs;
    out += rhs;
    return out;
}

template <concepts::IsFloatingPoint T>
constexpr Matrix3x3<T> operator-(const Matrix3x3<T>& lhs, const Matrix3x3<T>& rhs) noexcept
{
    if !consteval
    {
        if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
        {
            const typename simd::SimdTraits<T>::Matrix3x3 a = lhs.toSimd();
            const typename simd::SimdTraits<T>::Matrix3x3 b = rhs.toSimd();
            return Matrix3x3<T>::fromSimd(
                simd::matrixSet(
                    simd::vectorSub(a.xAxis, b.xAxis),
                    simd::vectorSub(a.yAxis, b.yAxis),
                    simd::vectorSub(a.zAxis, b.zAxis)
                )
            );
        }
    }
    Matrix3x3<T> out = lhs;
    out -= rhs;
    return out;
}

template <concepts::IsFloatingPoint T>
constexpr Matrix3x3<T> operator*(const Matrix3x3<T>& lhs, const Matrix3x3<T>& rhs) noexcept
{
    if !consteval
    {
        if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
        {
            return Matrix3x3<T>::fromSimd(simd::matrixMul(lhs.toSimd(), rhs.toSimd()));
        }
    }

    return Matrix3x3<T>{ (lhs.m00 * rhs.m00) + (lhs.m01 * rhs.m10) + (lhs.m02 * rhs.m20),
                         (lhs.m00 * rhs.m01) + (lhs.m01 * rhs.m11) + (lhs.m02 * rhs.m21),
                         (lhs.m00 * rhs.m02) + (lhs.m01 * rhs.m12) + (lhs.m02 * rhs.m22),

                         (lhs.m10 * rhs.m00) + (lhs.m11 * rhs.m10) + (lhs.m12 * rhs.m20),
                         (lhs.m10 * rhs.m01) + (lhs.m11 * rhs.m11) + (lhs.m12 * rhs.m21),
                         (lhs.m10 * rhs.m02) + (lhs.m11 * rhs.m12) + (lhs.m12 * rhs.m22),

                         (lhs.m20 * rhs.m00) + (lhs.m21 * rhs.m10) + (lhs.m22 * rhs.m20),
                         (lhs.m20 * rhs.m01) + (lhs.m21 * rhs.m11) + (lhs.m22 * rhs.m21),
                         (lhs.m20 * rhs.m02) + (lhs.m21 * rhs.m12) + (lhs.m22 * rhs.m22) };
}

template <concepts::IsFloatingPoint T>
constexpr Matrix3x3<T> operator*(const Matrix3x3<T>& lhs, const T scalar) noexcept
{
    if !consteval
    {
        if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
        {
            const typename simd::SimdTraits<T>::Matrix3x3 s = lhs.toSimd();
            const typename simd::SimdTraits<T>::Vector4 vScalar = simd::vectorSet(scalar);
            return Matrix3x3<T>::fromSimd(
                simd::matrixSet(
                    simd::vectorMul(s.xAxis, vScalar),
                    simd::vectorMul(s.yAxis, vScalar),
                    simd::vectorMul(s.zAxis, vScalar)
                )
            );
        }
    }
    Matrix3x3<T> out = lhs;
    out *= scalar;
    return out;
}

template <concepts::IsFloatingPoint T>
constexpr Matrix3x3<T> operator*(const T scalar, const Matrix3x3<T>& rhs) noexcept
{
    return rhs * scalar;
}

template <concepts::IsFloatingPoint T>
constexpr Matrix3x3<T> operator/(const Matrix3x3<T>& lhs, const T scalar) noexcept
{
    return lhs * (T{ 1 } / scalar);
}

template <concepts::IsFloatingPoint T>
constexpr Vector3<T> operator*(const Matrix3x3<T>& lhs, const Vector3<T>& rhs) noexcept
{
    return lhs.transformVector(rhs);
}

}   // namespace gp::math
