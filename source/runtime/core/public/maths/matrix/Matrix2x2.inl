// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "maths/base/FloatingPoint.hpp"
#include "maths/matrix/Matrix2x2.hpp"

namespace gp::math
{

template <concepts::IsFloatingPoint T>
constexpr Matrix2x2<T>::Matrix2x2(const T diagonal) noexcept
    : m00(diagonal)
    , m01(T{ 0 })
    , m10(T{ 0 })
    , m11(diagonal)
{}

template <concepts::IsFloatingPoint T>
constexpr Matrix2x2<T>::Matrix2x2(const T in00, const T in01, const T in10, const T in11) noexcept
    : m00(in00)
    , m01(in01)
    , m10(in10)
    , m11(in11)
{}

template <concepts::IsFloatingPoint T>
constexpr Matrix2x2<T>::Matrix2x2(const Vector2<T>& row0, const Vector2<T>& row1) noexcept
    : m00(row0.x)
    , m01(row0.y)
    , m10(row1.x)
    , m11(row1.y)
{}

template <concepts::IsFloatingPoint T>
constexpr Matrix2x2<T> Matrix2x2<T>::zero() noexcept
{
    return Matrix2x2<T>{ T{ 0 }, T{ 0 }, T{ 0 }, T{ 0 } };
}

template <concepts::IsFloatingPoint T>
constexpr Matrix2x2<T> Matrix2x2<T>::identity() noexcept
{
    return Matrix2x2<T>{ T{ 1 }, T{ 0 }, T{ 0 }, T{ 1 } };
}

template <concepts::IsFloatingPoint T>
constexpr Matrix2x2<T> Matrix2x2<T>::fromRows(const Vector2<T>& row0, const Vector2<T>& row1) noexcept
{
    return Matrix2x2<T>{ row0.x, row0.y, row1.x, row1.y };
}

template <concepts::IsFloatingPoint T>
constexpr Matrix2x2<T> Matrix2x2<T>::fromColumns(const Vector2<T>& col0, const Vector2<T>& col1) noexcept
{
    return Matrix2x2<T>{ col0.x, col1.x, col0.y, col1.y };
}

template <concepts::IsFloatingPoint T>
Matrix2x2<T> Matrix2x2<T>::rotation(const T radians) noexcept
{
    const T c = std::cos(radians);
    const T s = std::sin(radians);
    return Matrix2x2<T>{ c, -s, s, c };
}

template <concepts::IsFloatingPoint T>
constexpr Matrix2x2<T> Matrix2x2<T>::scale(const T sx, const T sy) noexcept
{
    return Matrix2x2<T>{ sx, T{ 0 }, T{ 0 }, sy };
}

template <concepts::IsFloatingPoint T>
constexpr Matrix2x2<T> Matrix2x2<T>::scale(const Vector2<T>& s) noexcept
{
    return Matrix2x2<T>{ s.x, T{ 0 }, T{ 0 }, s.y };
}

template <concepts::IsFloatingPoint T>
constexpr Matrix2x2<T> Matrix2x2<T>::shear(const T shx, const T shy) noexcept
{
    return Matrix2x2<T>{ T{ 1 }, shx, shy, T{ 1 } };
}

template <concepts::IsFloatingPoint T>
constexpr T* Matrix2x2<T>::data() noexcept
{
    return &m00;
}

template <concepts::IsFloatingPoint T>
constexpr const T* Matrix2x2<T>::data() const noexcept
{
    return &m00;
}

template <concepts::IsFloatingPoint T>
constexpr T& Matrix2x2<T>::operator()(const gp::USize row, const gp::USize col) noexcept
{
    GP_ASSERT(row < 2 && col < 2, "Matrix2x2 index out of bounds.");
    return data()[(row * 2) + col];
}

template <concepts::IsFloatingPoint T>
constexpr const T& Matrix2x2<T>::operator()(const gp::USize row, const gp::USize col) const noexcept
{
    GP_ASSERT(row < 2 && col < 2, "Matrix2x2 index out of bounds.");
    return data()[(row * 2) + col];
}

template <concepts::IsFloatingPoint T>
constexpr Vector2<T> Matrix2x2<T>::getRow(const gp::USize row) const noexcept
{
    GP_ASSERT(row < 2, "Matrix2x2 row index out of bounds.");
    return row == 0 ? Vector2<T>{ m00, m01 } : Vector2<T>{ m10, m11 };
}

template <concepts::IsFloatingPoint T>
constexpr void Matrix2x2<T>::setRow(const gp::USize row, const Vector2<T>& v) noexcept
{
    GP_ASSERT(row < 2, "Matrix2x2 row index out of bounds.");
    if (row == 0)
    {
        m00 = v.x;
        m01 = v.y;
    }
    else
    {
        m10 = v.x;
        m11 = v.y;
    }
}

template <concepts::IsFloatingPoint T>
constexpr Vector2<T> Matrix2x2<T>::getColumn(const gp::USize col) const noexcept
{
    GP_ASSERT(col < 2, "Matrix2x2 column index out of bounds.");
    return col == 0 ? Vector2<T>{ m00, m10 } : Vector2<T>{ m01, m11 };
}

template <concepts::IsFloatingPoint T>
constexpr void Matrix2x2<T>::setColumn(const gp::USize col, const Vector2<T>& v) noexcept
{
    GP_ASSERT(col < 2, "Matrix2x2 column index out of bounds.");
    if (col == 0)
    {
        m00 = v.x;
        m10 = v.y;
    }
    else
    {
        m01 = v.x;
        m11 = v.y;
    }
}

template <concepts::IsFloatingPoint T>
constexpr Vector2<T> Matrix2x2<T>::diagonal() const noexcept
{
    return Vector2<T>{ m00, m11 };
}

template <concepts::IsFloatingPoint T>
constexpr T Matrix2x2<T>::trace() const noexcept
{
    return m00 + m11;
}

template <concepts::IsFloatingPoint T>
constexpr Matrix2x2<T> Matrix2x2<T>::transposed() const noexcept
{
    if !consteval
    {
        if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
        {
            return fromSimd(simd::matrix2x2Transpose(toSimd()));
        }
    }
    return Matrix2x2<T>{ m00, m10, m01, m11 };
}

template <concepts::IsFloatingPoint T>
constexpr Matrix2x2<T>& Matrix2x2<T>::transpose() noexcept
{
    *this = transposed();
    return *this;
}

template <concepts::IsFloatingPoint T>
constexpr T Matrix2x2<T>::determinant() const noexcept
{
    if !consteval
    {
        if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
        {
            return simd::scalarCast(simd::matrix2x2Determinant(toSimd()));
        }
    }
    return (m00 * m11) - (m01 * m10);
}

template <concepts::IsFloatingPoint T>
constexpr Matrix2x2<T> Matrix2x2<T>::adjugate() const noexcept
{
    if !consteval
    {
        if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
        {
            return fromSimd(simd::matrix2x2Adjugate(toSimd()));
        }
    }
    return Matrix2x2<T>{ m11, -m01, -m10, m00 };
}

template <concepts::IsFloatingPoint T>
constexpr Matrix2x2<T> Matrix2x2<T>::inversed(const Matrix2x2<T>& fallback, const T epsilon) const noexcept
{
    if !consteval
    {
        if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
        {
            return fromSimd(simd::matrix2x2Inverse(toSimd(), fallback.toSimd(), epsilon));
        }
    }

    const T det = determinant();
    const T absDet = det < T{ 0 } ? -det : det;
    if (absDet <= epsilon)
    {
        return fallback;
    }

    const T invDet = T{ 1 } / det;
    return Matrix2x2<T>{ m11 * invDet, -m01 * invDet, -m10 * invDet, m00 * invDet };
}

template <concepts::IsFloatingPoint T>
constexpr bool Matrix2x2<T>::tryInverse(Matrix2x2<T>& outInverse, const T epsilon) const noexcept
{
    if !consteval
    {
        if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
        {
            const typename simd::SimdTraits<T>::Matrix2x2 s = toSimd();
            const T det = simd::scalarCast(simd::matrix2x2Determinant(s));
            if (simd::scalarAbs(det) <= epsilon)
            {
                return false;
            }
            const typename simd::SimdTraits<T>::Matrix2x2 adj = simd::matrix2x2Adjugate(s);
            const typename simd::SimdTraits<T>::Vector4 invDet = simd::vectorSet(T{ 1 } / det);
            outInverse = fromSimd(typename simd::SimdTraits<T>::Matrix2x2{ simd::vectorMul(adj.xy, invDet) });
            return true;
        }
    }

    const T det = determinant();
    const T absDet = det < T{ 0 } ? -det : det;
    if (absDet <= epsilon)
    {
        return false;
    }

    const T invDet = T{ 1 } / det;
    outInverse = Matrix2x2<T>{ m11 * invDet, -m01 * invDet, -m10 * invDet, m00 * invDet };
    return true;
}

template <concepts::IsFloatingPoint T>
constexpr Vector2<T> Matrix2x2<T>::transformVector(const Vector2<T>& v) const noexcept
{
    if !consteval
    {
        if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
        {
            const typename simd::SimdTraits<T>::Vector4 vec = simd::vectorSet(v.x, v.y, T{ 0 }, T{ 0 });
            const typename simd::SimdTraits<T>::Vector4 res =
                simd::matrix2x2MulVector2(vec, simd::matrix2x2Transpose(toSimd()));
            return Vector2<T>{ simd::vectorGetX(res), simd::vectorGetY(res) };
        }
    }

    return Vector2<T>{ (m00 * v.x) + (m01 * v.y), (m10 * v.x) + (m11 * v.y) };
}

template <concepts::IsFloatingPoint T>
constexpr bool Matrix2x2<T>::isNearlyEqual(const Matrix2x2<T>& other, const T epsilon) const noexcept
{
    if !consteval
    {
        if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
        {
            return simd::matrix2x2NearEqual(toSimd(), other.toSimd(), epsilon);
        }
    }

    const T d00 = m00 - other.m00;
    const T d01 = m01 - other.m01;
    const T d10 = m10 - other.m10;
    const T d11 = m11 - other.m11;
    return (d00 < T{ 0 } ? -d00 : d00) <= epsilon && (d01 < T{ 0 } ? -d01 : d01) <= epsilon &&
           (d10 < T{ 0 } ? -d10 : d10) <= epsilon && (d11 < T{ 0 } ? -d11 : d11) <= epsilon;
}

template <concepts::IsFloatingPoint T>
constexpr bool Matrix2x2<T>::isIdentity(const T epsilon) const noexcept
{
    return isNearlyEqual(identity(), epsilon);
}

template <concepts::IsFloatingPoint T>
bool Matrix2x2<T>::isFinite() const noexcept
{
    if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
    {
        return simd::matrix2x2IsFinite(toSimd());
    }
    return gp::math::isFinite(m00) && gp::math::isFinite(m01) && gp::math::isFinite(m10) && gp::math::isFinite(m11);
}

template <concepts::IsFloatingPoint T>
typename simd::SimdTraits<T>::Matrix2x2 Matrix2x2<T>::toSimd() const noexcept
    requires(std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
{
    return simd::matrix2x2Load(&m00);
}

template <concepts::IsFloatingPoint T>
Matrix2x2<T> Matrix2x2<T>::fromSimd(const typename simd::SimdTraits<T>::Matrix2x2& m) noexcept
    requires(std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
{
    Matrix2x2<T> out{};
    simd::matrix2x2Store(m, &out.m00);
    return out;
}

template <concepts::IsFloatingPoint T>
constexpr Matrix2x2<T> Matrix2x2<T>::operator+() const noexcept
{
    return *this;
}

template <concepts::IsFloatingPoint T>
constexpr Matrix2x2<T> Matrix2x2<T>::operator-() const noexcept
{
    if !consteval
    {
        if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
        {
            return fromSimd(simd::matrix2x2Set(simd::vectorNeg(toSimd().xy)));
        }
    }
    return Matrix2x2<T>{ -m00, -m01, -m10, -m11 };
}

template <concepts::IsFloatingPoint T>
constexpr Matrix2x2<T>& Matrix2x2<T>::operator+=(const Matrix2x2<T>& rhs) noexcept
{
    *this = (*this) + rhs;
    return *this;
}

template <concepts::IsFloatingPoint T>
constexpr Matrix2x2<T>& Matrix2x2<T>::operator-=(const Matrix2x2<T>& rhs) noexcept
{
    *this = (*this) - rhs;
    return *this;
}

template <concepts::IsFloatingPoint T>
constexpr Matrix2x2<T>& Matrix2x2<T>::operator*=(const Matrix2x2<T>& rhs) noexcept
{
    *this = (*this) * rhs;
    return *this;
}

template <concepts::IsFloatingPoint T>
constexpr Matrix2x2<T>& Matrix2x2<T>::operator*=(const T scalar) noexcept
{
    *this = (*this) * scalar;
    return *this;
}

template <concepts::IsFloatingPoint T>
constexpr Matrix2x2<T>& Matrix2x2<T>::operator/=(const T scalar) noexcept
{
    *this = (*this) * (T{ 1 } / scalar);
    return *this;
}

template <concepts::IsFloatingPoint T>
constexpr Matrix2x2<T> operator+(const Matrix2x2<T>& lhs, const Matrix2x2<T>& rhs) noexcept
{
    if !consteval
    {
        if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
        {
            return Matrix2x2<T>::fromSimd(simd::matrix2x2Set(simd::vectorAdd(lhs.toSimd().xy, rhs.toSimd().xy)));
        }
    }
    return Matrix2x2<T>{ lhs.m00 + rhs.m00, lhs.m01 + rhs.m01, lhs.m10 + rhs.m10, lhs.m11 + rhs.m11 };
}

template <concepts::IsFloatingPoint T>
constexpr Matrix2x2<T> operator-(const Matrix2x2<T>& lhs, const Matrix2x2<T>& rhs) noexcept
{
    if !consteval
    {
        if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
        {
            return Matrix2x2<T>::fromSimd(simd::matrix2x2Set(simd::vectorSub(lhs.toSimd().xy, rhs.toSimd().xy)));
        }
    }
    return Matrix2x2<T>{ lhs.m00 - rhs.m00, lhs.m01 - rhs.m01, lhs.m10 - rhs.m10, lhs.m11 - rhs.m11 };
}

template <concepts::IsFloatingPoint T>
constexpr Matrix2x2<T> operator*(const Matrix2x2<T>& lhs, const Matrix2x2<T>& rhs) noexcept
{
    if !consteval
    {
        if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
        {
            return Matrix2x2<T>::fromSimd(simd::matrix2x2Mul(lhs.toSimd(), rhs.toSimd()));
        }
    }

    return Matrix2x2<T>{ (lhs.m00 * rhs.m00) + (lhs.m01 * rhs.m10),
                         (lhs.m00 * rhs.m01) + (lhs.m01 * rhs.m11),
                         (lhs.m10 * rhs.m00) + (lhs.m11 * rhs.m10),
                         (lhs.m10 * rhs.m01) + (lhs.m11 * rhs.m11) };
}

template <concepts::IsFloatingPoint T>
constexpr Matrix2x2<T> operator*(const Matrix2x2<T>& lhs, const T scalar) noexcept
{
    if !consteval
    {
        if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
        {
            return Matrix2x2<T>::fromSimd(simd::matrix2x2Set(simd::vectorMul(lhs.toSimd().xy, scalar)));
        }
    }
    return Matrix2x2<T>{ lhs.m00 * scalar, lhs.m01 * scalar, lhs.m10 * scalar, lhs.m11 * scalar };
}

template <concepts::IsFloatingPoint T>
constexpr Matrix2x2<T> operator*(const T scalar, const Matrix2x2<T>& rhs) noexcept
{
    return rhs * scalar;
}

template <concepts::IsFloatingPoint T>
constexpr Matrix2x2<T> operator/(const Matrix2x2<T>& lhs, const T scalar) noexcept
{
    const T inv = T{ 1 } / scalar;
    return lhs * inv;
}

template <concepts::IsFloatingPoint T>
constexpr Vector2<T> operator*(const Matrix2x2<T>& lhs, const Vector2<T>& rhs) noexcept
{
    return lhs.transformVector(rhs);
}

}   // namespace gp::math
