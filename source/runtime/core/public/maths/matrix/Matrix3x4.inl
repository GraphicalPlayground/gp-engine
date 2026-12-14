// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "maths/base/FloatingPoint.hpp"
#include "maths/matrix/Matrix3x4.hpp"

namespace gp::math
{

template <concepts::IsFloatingPoint T>
constexpr Matrix3x4<T>::Matrix3x4(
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
    const T in23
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
{}

template <concepts::IsFloatingPoint T>
constexpr Matrix3x4<T>::Matrix3x4(const Vector4<T>& row0, const Vector4<T>& row1, const Vector4<T>& row2) noexcept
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
{}

template <concepts::IsFloatingPoint T>
constexpr Matrix3x4<T>::Matrix3x4(const Matrix3x3<T>& linear, const Vector3<T>& translation) noexcept
    : m00(linear.m00)
    , m01(linear.m01)
    , m02(linear.m02)
    , m03(translation.x)
    , m10(linear.m10)
    , m11(linear.m11)
    , m12(linear.m12)
    , m13(translation.y)
    , m20(linear.m20)
    , m21(linear.m21)
    , m22(linear.m22)
    , m23(translation.z)
{}

template <concepts::IsFloatingPoint T>
constexpr Matrix3x4<T> Matrix3x4<T>::zero() noexcept
{
    return Matrix3x4<T>{};
}

template <concepts::IsFloatingPoint T>
constexpr Matrix3x4<T> Matrix3x4<T>::identity() noexcept
{
    return Matrix3x4<T>{
        T{ 1 }, T{ 0 }, T{ 0 }, T{ 0 }, T{ 0 }, T{ 1 }, T{ 0 }, T{ 0 }, T{ 0 }, T{ 0 }, T{ 1 }, T{ 0 }
    };
}

template <concepts::IsFloatingPoint T>
constexpr Matrix3x4<T> Matrix3x4<T>::translation(const Vector3<T>& t) noexcept
{
    return translation(t.x, t.y, t.z);
}

template <concepts::IsFloatingPoint T>
constexpr Matrix3x4<T> Matrix3x4<T>::translation(const T tx, const T ty, const T tz) noexcept
{
    return Matrix3x4<T>{ T{ 1 }, T{ 0 }, T{ 0 }, tx, T{ 0 }, T{ 1 }, T{ 0 }, ty, T{ 0 }, T{ 0 }, T{ 1 }, tz };
}

template <concepts::IsFloatingPoint T>
constexpr Matrix3x4<T> Matrix3x4<T>::scale(const Vector3<T>& s) noexcept
{
    return scale(s.x, s.y, s.z);
}

template <concepts::IsFloatingPoint T>
constexpr Matrix3x4<T> Matrix3x4<T>::scale(const T sx, const T sy, const T sz) noexcept
{
    return Matrix3x4<T>{ sx, T{ 0 }, T{ 0 }, T{ 0 }, T{ 0 }, sy, T{ 0 }, T{ 0 }, T{ 0 }, T{ 0 }, sz, T{ 0 } };
}

template <concepts::IsFloatingPoint T>
Matrix3x4<T> Matrix3x4<T>::rotationX(const T radians) noexcept
{
    return Matrix3x4<T>{ Matrix3x3<T>::rotationX(radians) };
}

template <concepts::IsFloatingPoint T>
Matrix3x4<T> Matrix3x4<T>::rotationY(const T radians) noexcept
{
    return Matrix3x4<T>{ Matrix3x3<T>::rotationY(radians) };
}

template <concepts::IsFloatingPoint T>
Matrix3x4<T> Matrix3x4<T>::rotationZ(const T radians) noexcept
{
    return Matrix3x4<T>{ Matrix3x3<T>::rotationZ(radians) };
}

template <concepts::IsFloatingPoint T>
Matrix3x4<T> Matrix3x4<T>::rotationAxis(const Vector3<T>& unitAxis, const T radians) noexcept
{
    return Matrix3x4<T>{ Matrix3x3<T>::rotationAxis(unitAxis, radians) };
}

template <concepts::IsFloatingPoint T>
Matrix3x4<T> Matrix3x4<T>::trs(
    const Vector3<T>& trans, const Vector3<T>& rotAxis, const T rotRadians, const Vector3<T>& scaleVec
) noexcept
{
    const Matrix3x3<T> linear = Matrix3x3<T>::rotationAxis(rotAxis, rotRadians) * Matrix3x3<T>::scale(scaleVec);
    return Matrix3x4<T>{ linear, trans };
}

template <concepts::IsFloatingPoint T>
constexpr T* Matrix3x4<T>::data() noexcept
{
    return &m00;
}

template <concepts::IsFloatingPoint T>
constexpr const T* Matrix3x4<T>::data() const noexcept
{
    return &m00;
}

template <concepts::IsFloatingPoint T>
constexpr T& Matrix3x4<T>::operator()(const gp::USize row, const gp::USize col) noexcept
{
    GP_ASSERT(row < 3 && col < 4, "Matrix3x4 index out of bounds.");
    return data()[(row * 4) + col];
}

template <concepts::IsFloatingPoint T>
constexpr const T& Matrix3x4<T>::operator()(const gp::USize row, const gp::USize col) const noexcept
{
    GP_ASSERT(row < 3 && col < 4, "Matrix3x4 index out of bounds.");
    return data()[(row * 4) + col];
}

template <concepts::IsFloatingPoint T>
constexpr Vector4<T> Matrix3x4<T>::getRow(const gp::USize row) const noexcept
{
    GP_ASSERT(row < 3, "Matrix3x4 row index out of bounds.");
    if (row == 0)
    {
        return Vector4<T>{ m00, m01, m02, m03 };
    }
    if (row == 1)
    {
        return Vector4<T>{ m10, m11, m12, m13 };
    }
    return Vector4<T>{ m20, m21, m22, m23 };
}

template <concepts::IsFloatingPoint T>
constexpr void Matrix3x4<T>::setRow(const gp::USize row, const Vector4<T>& v) noexcept
{
    GP_ASSERT(row < 3, "Matrix3x4 row index out of bounds.");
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
    else
    {
        m20 = v.x;
        m21 = v.y;
        m22 = v.z;
        m23 = v.w;
    }
}

template <concepts::IsFloatingPoint T>
constexpr Vector3<T> Matrix3x4<T>::getColumn(const gp::USize col) const noexcept
{
    GP_ASSERT(col < 4, "Matrix3x4 column index out of bounds.");
    if (col == 0)
    {
        return Vector3<T>{ m00, m10, m20 };
    }
    if (col == 1)
    {
        return Vector3<T>{ m01, m11, m21 };
    }
    if (col == 2)
    {
        return Vector3<T>{ m02, m12, m22 };
    }
    return Vector3<T>{ m03, m13, m23 };
}

template <concepts::IsFloatingPoint T>
constexpr void Matrix3x4<T>::setColumn(const gp::USize col, const Vector3<T>& v) noexcept
{
    GP_ASSERT(col < 4, "Matrix3x4 column index out of bounds.");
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
    else if (col == 2)
    {
        m02 = v.x;
        m12 = v.y;
        m22 = v.z;
    }
    else
    {
        m03 = v.x;
        m13 = v.y;
        m23 = v.z;
    }
}

template <concepts::IsFloatingPoint T>
constexpr Matrix3x3<T> Matrix3x4<T>::toMatrix3x3() const noexcept
{
    return Matrix3x3<T>{ m00, m01, m02, m10, m11, m12, m20, m21, m22 };
}

template <concepts::IsFloatingPoint T>
constexpr Vector3<T> Matrix3x4<T>::getTranslation() const noexcept
{
    return Vector3<T>{ m03, m13, m23 };
}

template <concepts::IsFloatingPoint T>
constexpr void Matrix3x4<T>::setTranslation(const Vector3<T>& t) noexcept
{
    m03 = t.x;
    m13 = t.y;
    m23 = t.z;
}

template <concepts::IsFloatingPoint T>
Vector3<T> Matrix3x4<T>::getScale() const noexcept
{
    return toMatrix3x3().getScale();
}

template <concepts::IsFloatingPoint T>
constexpr Matrix3x4<T> Matrix3x4<T>::inversedRigid() const noexcept
{
    if !consteval
    {
        if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
        {
            using Vec = typename simd::SimdTraits<T>::Vector4;
            const Vec t = simd::vectorSet(m03, m13, m23, T{ 0 });
            const Vec c0 = simd::vectorSet(m00, m10, m20, T{ 0 });
            const Vec c1 = simd::vectorSet(m01, m11, m21, T{ 0 });
            const Vec c2 = simd::vectorSet(m02, m12, m22, T{ 0 });
            const T tx = -simd::vectorDot3(c0, t);
            const T ty = -simd::vectorDot3(c1, t);
            const T tz = -simd::vectorDot3(c2, t);
            return Matrix3x4<T>{ m00, m10, m20, tx, m01, m11, m21, ty, m02, m12, m22, tz };
        }
    }

    const Matrix3x3<T> rT = toMatrix3x3().transposed();
    const Vector3<T> invT = -(rT.transformVector(getTranslation()));
    return Matrix3x4<T>{ rT, invT };
}

template <concepts::IsFloatingPoint T>
constexpr T Matrix3x4<T>::determinant() const noexcept
{
    return toMatrix3x3().determinant();
}

template <concepts::IsFloatingPoint T>
constexpr Matrix3x4<T> Matrix3x4<T>::inversed(const Matrix3x4<T>& fallback, const T epsilon) const noexcept
{
    if !consteval
    {
        if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
        {
            return fromSimd(simd::matrixInverseAffine(toSimd(), fallback.toSimd(), epsilon));
        }
    }

    Matrix3x4<T> out{};
    if (!tryInverse(out, epsilon))
    {
        return fallback;
    }
    return out;
}

template <concepts::IsFloatingPoint T>
constexpr bool Matrix3x4<T>::tryInverse(Matrix3x4<T>& outInverse, const T epsilon) const noexcept
{
    if !consteval
    {
        if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
        {
            const typename simd::SimdTraits<T>::Matrix3x4 s = toSimd();
            const typename simd::SimdTraits<T>::Matrix3x3 lin{ s.xAxis, s.yAxis, s.zAxis };
            const typename simd::SimdTraits<T>::Matrix3x3 cof = simd::matrixCofactor(lin);
            const T det = simd::vectorDot3(lin.xAxis, cof.xAxis);
            if (simd::scalarAbs(det) <= epsilon)
            {
                return false;
            }
            const typename simd::SimdTraits<T>::Matrix3x3 adj = simd::matrixTranspose(cof);
            const typename simd::SimdTraits<T>::Vector4 invDet = simd::vectorSet(T{ 1 } / det);
            const typename simd::SimdTraits<T>::Matrix3x3 invLin{ simd::vectorMul(adj.xAxis, invDet),
                                                                  simd::vectorMul(adj.yAxis, invDet),
                                                                  simd::vectorMul(adj.zAxis, invDet) };
            const typename simd::SimdTraits<T>::Vector4 invTrans =
                simd::vectorNeg(simd::matrixMulVector3(s.wAxis, invLin));
            outInverse = fromSimd(simd::matrixSet(invLin.xAxis, invLin.yAxis, invLin.zAxis, invTrans));
            return true;
        }
    }

    Matrix3x3<T> invLin{};
    if (!toMatrix3x3().tryInverse(invLin, epsilon))
    {
        return false;
    }
    const Vector3<T> invTrans = -(invLin.transformVector(getTranslation()));
    outInverse = Matrix3x4<T>{ invLin, invTrans };
    return true;
}

template <concepts::IsFloatingPoint T>
constexpr Vector3<T> Matrix3x4<T>::transformPoint(const Vector3<T>& point) const noexcept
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
constexpr Vector3<T> Matrix3x4<T>::transformDirection(const Vector3<T>& dir) const noexcept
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
constexpr bool Matrix3x4<T>::isNearlyEqual(const Matrix3x4<T>& other, const T epsilon) const noexcept
{
    if !consteval
    {
        if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
        {
            return simd::vectorAllNearEqual(simd::vectorLoad(&m00), simd::vectorLoad(&other.m00), epsilon) &&
                   simd::vectorAllNearEqual(simd::vectorLoad(&m10), simd::vectorLoad(&other.m10), epsilon) &&
                   simd::vectorAllNearEqual(simd::vectorLoad(&m20), simd::vectorLoad(&other.m20), epsilon);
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
    return (d00 < T{ 0 } ? -d00 : d00) <= epsilon && (d01 < T{ 0 } ? -d01 : d01) <= epsilon &&
           (d02 < T{ 0 } ? -d02 : d02) <= epsilon && (d03 < T{ 0 } ? -d03 : d03) <= epsilon &&
           (d10 < T{ 0 } ? -d10 : d10) <= epsilon && (d11 < T{ 0 } ? -d11 : d11) <= epsilon &&
           (d12 < T{ 0 } ? -d12 : d12) <= epsilon && (d13 < T{ 0 } ? -d13 : d13) <= epsilon &&
           (d20 < T{ 0 } ? -d20 : d20) <= epsilon && (d21 < T{ 0 } ? -d21 : d21) <= epsilon &&
           (d22 < T{ 0 } ? -d22 : d22) <= epsilon && (d23 < T{ 0 } ? -d23 : d23) <= epsilon;
}

template <concepts::IsFloatingPoint T>
constexpr bool Matrix3x4<T>::isIdentity(const T epsilon) const noexcept
{
    return isNearlyEqual(identity(), epsilon);
}

template <concepts::IsFloatingPoint T>
bool Matrix3x4<T>::isFinite() const noexcept
{
    if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
    {
        return simd::vectorIsFinite(simd::vectorLoad(&m00)) && simd::vectorIsFinite(simd::vectorLoad(&m10)) &&
               simd::vectorIsFinite(simd::vectorLoad(&m20));
    }

    const T* const p = data();
    for (gp::USize i = 0; i < 12; ++i)
    {
        if (!gp::math::isFinite(p[i]))
        {
            return false;
        }
    }
    return true;
}

template <concepts::IsFloatingPoint T>
typename simd::SimdTraits<T>::Matrix3x4 Matrix3x4<T>::toSimd() const noexcept
    requires(std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
{
    return simd::matrixSet(
        simd::vectorSet(m00, m10, m20, T{ 0 }),
        simd::vectorSet(m01, m11, m21, T{ 0 }),
        simd::vectorSet(m02, m12, m22, T{ 0 }),
        simd::vectorSet(m03, m13, m23, T{ 0 })
    );
}

template <concepts::IsFloatingPoint T>
Matrix3x4<T> Matrix3x4<T>::fromSimd(const typename simd::SimdTraits<T>::Matrix3x4& m) noexcept
    requires(std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
{
    using Vec = typename simd::SimdTraits<T>::Vector4;
    Vec r0;
    Vec r1;
    Vec r2;
    Vec r3;
    simd::vectorTranspose4x4(m.xAxis, m.yAxis, m.zAxis, m.wAxis, r0, r1, r2, r3);
    Matrix3x4<T> out{};
    simd::vectorStore(r0, &out.m00);
    simd::vectorStore(r1, &out.m10);
    simd::vectorStore(r2, &out.m20);
    return out;
}

template <concepts::IsFloatingPoint T>
constexpr Matrix3x4<T> Matrix3x4<T>::operator+() const noexcept
{
    return *this;
}

template <concepts::IsFloatingPoint T>
constexpr Matrix3x4<T> Matrix3x4<T>::operator-() const noexcept
{
    if !consteval
    {
        if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
        {
            Matrix3x4<T> out{};
            simd::vectorStore(simd::vectorNeg(simd::vectorLoad(&m00)), &out.m00);
            simd::vectorStore(simd::vectorNeg(simd::vectorLoad(&m10)), &out.m10);
            simd::vectorStore(simd::vectorNeg(simd::vectorLoad(&m20)), &out.m20);
            return out;
        }
    }
    return Matrix3x4<T>{ -m00, -m01, -m02, -m03, -m10, -m11, -m12, -m13, -m20, -m21, -m22, -m23 };
}

template <concepts::IsFloatingPoint T>
constexpr Matrix3x4<T>& Matrix3x4<T>::operator+=(const Matrix3x4<T>& rhs) noexcept
{
    if !consteval
    {
        if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
        {
            simd::vectorStore(simd::vectorAdd(simd::vectorLoad(&m00), simd::vectorLoad(&rhs.m00)), &m00);
            simd::vectorStore(simd::vectorAdd(simd::vectorLoad(&m10), simd::vectorLoad(&rhs.m10)), &m10);
            simd::vectorStore(simd::vectorAdd(simd::vectorLoad(&m20), simd::vectorLoad(&rhs.m20)), &m20);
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
    return *this;
}

template <concepts::IsFloatingPoint T>
constexpr Matrix3x4<T>& Matrix3x4<T>::operator-=(const Matrix3x4<T>& rhs) noexcept
{
    if !consteval
    {
        if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
        {
            simd::vectorStore(simd::vectorSub(simd::vectorLoad(&m00), simd::vectorLoad(&rhs.m00)), &m00);
            simd::vectorStore(simd::vectorSub(simd::vectorLoad(&m10), simd::vectorLoad(&rhs.m10)), &m10);
            simd::vectorStore(simd::vectorSub(simd::vectorLoad(&m20), simd::vectorLoad(&rhs.m20)), &m20);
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
    return *this;
}

template <concepts::IsFloatingPoint T>
constexpr Matrix3x4<T>& Matrix3x4<T>::operator*=(const Matrix3x4<T>& rhs) noexcept
{
    *this = (*this) * rhs;
    return *this;
}

template <concepts::IsFloatingPoint T>
constexpr Matrix3x4<T>& Matrix3x4<T>::operator*=(const T scalar) noexcept
{
    if !consteval
    {
        if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
        {
            const typename simd::SimdTraits<T>::Vector4 vScalar = simd::vectorSet(scalar);
            simd::vectorStore(simd::vectorMul(simd::vectorLoad(&m00), vScalar), &m00);
            simd::vectorStore(simd::vectorMul(simd::vectorLoad(&m10), vScalar), &m10);
            simd::vectorStore(simd::vectorMul(simd::vectorLoad(&m20), vScalar), &m20);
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
    return *this;
}

template <concepts::IsFloatingPoint T>
constexpr Matrix3x4<T>& Matrix3x4<T>::operator/=(const T scalar) noexcept
{
    return (*this) *= (T{ 1 } / scalar);
}

template <concepts::IsFloatingPoint T>
constexpr Matrix3x4<T> operator+(const Matrix3x4<T>& lhs, const Matrix3x4<T>& rhs) noexcept
{
    if !consteval
    {
        if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
        {
            Matrix3x4<T> out{};
            simd::vectorStore(simd::vectorAdd(simd::vectorLoad(&lhs.m00), simd::vectorLoad(&rhs.m00)), &out.m00);
            simd::vectorStore(simd::vectorAdd(simd::vectorLoad(&lhs.m10), simd::vectorLoad(&rhs.m10)), &out.m10);
            simd::vectorStore(simd::vectorAdd(simd::vectorLoad(&lhs.m20), simd::vectorLoad(&rhs.m20)), &out.m20);
            return out;
        }
    }
    Matrix3x4<T> out = lhs;
    out += rhs;
    return out;
}

template <concepts::IsFloatingPoint T>
constexpr Matrix3x4<T> operator-(const Matrix3x4<T>& lhs, const Matrix3x4<T>& rhs) noexcept
{
    if !consteval
    {
        if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
        {
            Matrix3x4<T> out{};
            simd::vectorStore(simd::vectorSub(simd::vectorLoad(&lhs.m00), simd::vectorLoad(&rhs.m00)), &out.m00);
            simd::vectorStore(simd::vectorSub(simd::vectorLoad(&lhs.m10), simd::vectorLoad(&rhs.m10)), &out.m10);
            simd::vectorStore(simd::vectorSub(simd::vectorLoad(&lhs.m20), simd::vectorLoad(&rhs.m20)), &out.m20);
            return out;
        }
    }
    Matrix3x4<T> out = lhs;
    out -= rhs;
    return out;
}

template <concepts::IsFloatingPoint T>
constexpr Matrix3x4<T> operator*(const Matrix3x4<T>& lhs, const Matrix3x4<T>& rhs) noexcept
{
    if !consteval
    {
        if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
        {
            using Vec = typename simd::SimdTraits<T>::Vector4;
            const Vec r0 = simd::vectorLoad(&rhs.m00);
            const Vec r1 = simd::vectorLoad(&rhs.m10);
            const Vec r2 = simd::vectorLoad(&rhs.m20);

            const Vec l0 = simd::vectorLoad(&lhs.m00);
            const Vec l1 = simd::vectorLoad(&lhs.m10);
            const Vec l2 = simd::vectorLoad(&lhs.m20);

            const Vec out0 = simd::vectorAdd(
                simd::vectorMulAdd(
                    simd::vectorDupX(l0),
                    r0,
                    simd::vectorMulAdd(simd::vectorDupY(l0), r1, simd::vectorMul(simd::vectorDupZ(l0), r2))
                ),
                simd::vectorSet(T{ 0 }, T{ 0 }, T{ 0 }, lhs.m03)
            );
            const Vec out1 = simd::vectorAdd(
                simd::vectorMulAdd(
                    simd::vectorDupX(l1),
                    r0,
                    simd::vectorMulAdd(simd::vectorDupY(l1), r1, simd::vectorMul(simd::vectorDupZ(l1), r2))
                ),
                simd::vectorSet(T{ 0 }, T{ 0 }, T{ 0 }, lhs.m13)
            );
            const Vec out2 = simd::vectorAdd(
                simd::vectorMulAdd(
                    simd::vectorDupX(l2),
                    r0,
                    simd::vectorMulAdd(simd::vectorDupY(l2), r1, simd::vectorMul(simd::vectorDupZ(l2), r2))
                ),
                simd::vectorSet(T{ 0 }, T{ 0 }, T{ 0 }, lhs.m23)
            );

            Matrix3x4<T> out{};
            simd::vectorStore(out0, &out.m00);
            simd::vectorStore(out1, &out.m10);
            simd::vectorStore(out2, &out.m20);
            return out;
        }
    }

    return Matrix3x4<T>{ (lhs.m00 * rhs.m00) + (lhs.m01 * rhs.m10) + (lhs.m02 * rhs.m20),
                         (lhs.m00 * rhs.m01) + (lhs.m01 * rhs.m11) + (lhs.m02 * rhs.m21),
                         (lhs.m00 * rhs.m02) + (lhs.m01 * rhs.m12) + (lhs.m02 * rhs.m22),
                         (lhs.m00 * rhs.m03) + (lhs.m01 * rhs.m13) + (lhs.m02 * rhs.m23) + lhs.m03,

                         (lhs.m10 * rhs.m00) + (lhs.m11 * rhs.m10) + (lhs.m12 * rhs.m20),
                         (lhs.m10 * rhs.m01) + (lhs.m11 * rhs.m11) + (lhs.m12 * rhs.m21),
                         (lhs.m10 * rhs.m02) + (lhs.m11 * rhs.m12) + (lhs.m12 * rhs.m22),
                         (lhs.m10 * rhs.m03) + (lhs.m11 * rhs.m13) + (lhs.m12 * rhs.m23) + lhs.m13,

                         (lhs.m20 * rhs.m00) + (lhs.m21 * rhs.m10) + (lhs.m22 * rhs.m20),
                         (lhs.m20 * rhs.m01) + (lhs.m21 * rhs.m11) + (lhs.m22 * rhs.m21),
                         (lhs.m20 * rhs.m02) + (lhs.m21 * rhs.m12) + (lhs.m22 * rhs.m22),
                         (lhs.m20 * rhs.m03) + (lhs.m21 * rhs.m13) + (lhs.m22 * rhs.m23) + lhs.m23 };
}

template <concepts::IsFloatingPoint T>
constexpr Matrix3x4<T> operator*(const Matrix3x4<T>& lhs, const T scalar) noexcept
{
    if !consteval
    {
        if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
        {
            const typename simd::SimdTraits<T>::Vector4 vScalar = simd::vectorSet(scalar);
            Matrix3x4<T> out{};
            simd::vectorStore(simd::vectorMul(simd::vectorLoad(&lhs.m00), vScalar), &out.m00);
            simd::vectorStore(simd::vectorMul(simd::vectorLoad(&lhs.m10), vScalar), &out.m10);
            simd::vectorStore(simd::vectorMul(simd::vectorLoad(&lhs.m20), vScalar), &out.m20);
            return out;
        }
    }
    Matrix3x4<T> out = lhs;
    out *= scalar;
    return out;
}

template <concepts::IsFloatingPoint T>
constexpr Matrix3x4<T> operator*(const T scalar, const Matrix3x4<T>& rhs) noexcept
{
    return rhs * scalar;
}

template <concepts::IsFloatingPoint T>
constexpr Matrix3x4<T> operator/(const Matrix3x4<T>& lhs, const T scalar) noexcept
{
    return lhs * (T{ 1 } / scalar);
}

template <concepts::IsFloatingPoint T>
constexpr Vector3<T> operator*(const Matrix3x4<T>& lhs, const Vector4<T>& rhs) noexcept
{
    if !consteval
    {
        if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
        {
            const typename simd::SimdTraits<T>::Vector4 v = simd::vectorLoad(&rhs.x);
            return Vector3<T>{ simd::vectorDot(simd::vectorLoad(&lhs.m00), v),
                               simd::vectorDot(simd::vectorLoad(&lhs.m10), v),
                               simd::vectorDot(simd::vectorLoad(&lhs.m20), v) };
        }
    }

    return Vector3<T>{ (lhs.m00 * rhs.x) + (lhs.m01 * rhs.y) + (lhs.m02 * rhs.z) + (lhs.m03 * rhs.w),
                       (lhs.m10 * rhs.x) + (lhs.m11 * rhs.y) + (lhs.m12 * rhs.z) + (lhs.m13 * rhs.w),
                       (lhs.m20 * rhs.x) + (lhs.m21 * rhs.y) + (lhs.m22 * rhs.z) + (lhs.m23 * rhs.w) };
}

}   // namespace gp::math
