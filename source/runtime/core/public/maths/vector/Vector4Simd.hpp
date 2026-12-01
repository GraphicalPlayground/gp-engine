// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "concepts/Concepts.hpp"
#include "CoreMinimal.hpp"
#include "maths/base/Constants.hpp"
#include "maths/MathForward.hpp"
#include "maths/simd/vector/Vector4D.hpp"
#include "maths/simd/vector/Vector4F.hpp"
#include "maths/vector/Vector4.hpp"
#include <type_traits>

namespace gp::math
{

/// @brief An aligned, register-resident 4D SIMD vector backed directly by `gp::simd::Vector4F/D`.
/// @tparam T Floating-point scalar type (`gp::Float32` or `gp::Float64`).
/// @details Designed for hot inner loops (skinning, frustum culling, SIMD SOA/AOSOA math) where staying
///          register-resident eliminates repeated unaligned loads and stores.
template <concepts::IsFloatingPoint T>
struct alignas(alignof(typename simd::SimdTraits<T>::Vector4)) Vector4Simd
{
    static_assert(
        std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>,
        "Vector4Simd only supports gp::Float32 and gp::Float64."
    );

public:
    using SimdVector = typename simd::SimdTraits<T>::Vector4;
    using SimdVectorArg = simd::Arg<SimdVector>;

    SimdVector reg{};

public:
    /// @brief Default-constructs a zero-initialized SIMD 4D vector `(0, 0, 0, 0)`.
    Vector4Simd() noexcept
        : reg(simd::vectorSet(T{ 0 }))
    {}

    /// @brief Constructs a SIMD 4D vector from explicit `x, y, z, w` components.
    /// @param[in] inX X component.
    /// @param[in] inY Y component.
    /// @param[in] inZ Z component.
    /// @param[in] inW W component.
    Vector4Simd(const T inX, const T inY, const T inZ, const T inW) noexcept
        : reg(simd::vectorSet(inX, inY, inZ, inW))
    {}

    /// @brief Constructs a SIMD 4D vector with all four lanes set to `scalar`.
    /// @param[in] scalar Value broadcast to all lanes.
    explicit Vector4Simd(const T scalar) noexcept
        : reg(simd::vectorSet(scalar))
    {}

    /// @brief Constructs a SIMD 4D vector directly from a raw SIMD register.
    /// @param[in] inReg Source SIMD 4-lane register.
    explicit Vector4Simd(SimdVectorArg inReg) noexcept
        : reg(inReg)
    {}

    /// @brief Constructs a SIMD 4D vector from a packed `Vector4<T>`.
    /// @param[in] vec Packed 4D vector.
    explicit Vector4Simd(const Vector4<T>& vec) noexcept
        : reg(vec.toSimd())
    {}

    /// @brief Returns the zero vector `(0, 0, 0, 0)`.
    /// @return Zero-initialized `Vector4Simd<T>`.
    [[nodiscard]] static Vector4Simd<T> zero() noexcept
    {
        return Vector4Simd<T>{};
    }

    /// @brief Returns the vector `(1, 1, 1, 1)`.
    /// @return `Vector4Simd<T>` with all lanes set to `1`.
    [[nodiscard]] static Vector4Simd<T> one() noexcept
    {
        return Vector4Simd<T>{ T{ 1 } };
    }

    /// @brief Constructs a `Vector4Simd<T>` from a raw SIMD register.
    /// @param[in] inReg Source SIMD register.
    /// @return Wrapped `Vector4Simd<T>`.
    [[nodiscard]] static Vector4Simd<T> fromSimd(SimdVectorArg inReg) noexcept
    {
        return Vector4Simd<T>{ inReg };
    }

    /// @brief Returns the underlying SIMD register.
    /// @return Raw `SimdVector` register value.
    [[nodiscard]] SimdVector toSimd() const noexcept
    {
        return reg;
    }

    /// @brief Unpacks all four lanes into a tightly packed `Vector4<T>`.
    /// @return Packed `Vector4<T>`.
    [[nodiscard]] Vector4<T> toVector() const noexcept
    {
        return Vector4<T>::fromSimd(reg);
    }

    /// @brief Extracts the X component.
    /// @return Scalar X lane value.
    [[nodiscard]] T x() const noexcept
    {
        return simd::vectorGetX(reg);
    }

    /// @brief Extracts the Y component.
    /// @return Scalar Y lane value.
    [[nodiscard]] T y() const noexcept
    {
        return simd::vectorGetY(reg);
    }

    /// @brief Extracts the Z component.
    /// @return Scalar Z lane value.
    [[nodiscard]] T z() const noexcept
    {
        return simd::vectorGetZ(reg);
    }

    /// @brief Extracts the W component.
    /// @return Scalar W lane value.
    [[nodiscard]] T w() const noexcept
    {
        return simd::vectorGetW(reg);
    }

    /// @brief Computes the 4D dot product with `other`.
    /// @param[in] other Second 4D SIMD vector.
    /// @return Scalar dot product `x * other.x + y * other.y + z * other.z + w * other.w`.
    [[nodiscard]] T dot(const Vector4Simd<T>& other) const noexcept
    {
        return simd::vectorDot(reg, other.reg);
    }

    /// @brief Computes the 3D cross product of the `xyz` lanes (`w = 0`).
    /// @param[in] other Second 4D SIMD vector.
    /// @return 3D cross product with `w = 0`.
    [[nodiscard]] Vector4Simd<T> cross3(const Vector4Simd<T>& other) const noexcept
    {
        return Vector4Simd<T>{ simd::vectorSetW(simd::vectorCross3(reg, other.reg), T{ 0 }) };
    }

    /// @brief Computes the squared 4D Euclidean length.
    /// @return Scalar `x^2 + y^2 + z^2 + w^2`.
    [[nodiscard]] T lengthSquared() const noexcept
    {
        return simd::vectorLengthSquared(reg);
    }

    /// @brief Computes the 4D Euclidean length.
    /// @return Scalar `sqrt(x^2 + y^2 + z^2 + w^2)`.
    [[nodiscard]] T length() const noexcept
    {
        return simd::vectorLength(reg);
    }

    /// @brief Returns a safely normalized unit 4D vector, or `fallback` if length is near zero.
    /// @param[in] fallback Vector returned when length is below `tolerance`.
    /// @param[in] tolerance Minimum length threshold.
    /// @return Unit-length `Vector4Simd<T>`, or `fallback`.
    [[nodiscard]] Vector4Simd<T> safeNormalized(
        const Vector4Simd<T>& fallback = zero(), const T tolerance = Constants<T>::smallNumber
    ) const noexcept
    {
        return Vector4Simd<T>{ simd::vectorNormalize(reg, fallback.reg, tolerance) };
    }

    /// @brief Checks whether this 4D vector has unit length within `threshold`.
    /// @param[in] threshold Maximum allowed deviation of `lengthSquared()` from `1`.
    /// @return `true` if normalized within `threshold`.
    [[nodiscard]] bool isNormalized(const T threshold = Constants<T>::delta) const noexcept
    {
        return simd::vectorIsNormalized(reg, threshold);
    }

    /// @brief Returns the component-wise absolute value.
    /// @return `Vector4Simd<T>` with `(|x|, |y|, |z|, |w|)`.
    [[nodiscard]] Vector4Simd<T> abs() const noexcept
    {
        return Vector4Simd<T>{ simd::vectorAbs(reg) };
    }

    /// @brief Returns the component-wise reciprocal `(1/x, 1/y, 1/z, 1/w)`.
    /// @return Component-wise reciprocal vector.
    [[nodiscard]] Vector4Simd<T> reciprocal() const noexcept
    {
        return Vector4Simd<T>{ simd::vectorReciprocal(reg) };
    }

    /// @brief Returns the component-wise minimum of `a` and `b`.
    /// @param[in] a First vector.
    /// @param[in] b Second vector.
    /// @return Component-wise minimum vector.
    [[nodiscard]] static Vector4Simd<T> min(const Vector4Simd<T>& a, const Vector4Simd<T>& b) noexcept
    {
        return Vector4Simd<T>{ simd::vectorMin(a.reg, b.reg) };
    }

    /// @brief Returns the component-wise maximum of `a` and `b`.
    /// @param[in] a First vector.
    /// @param[in] b Second vector.
    /// @return Component-wise maximum vector.
    [[nodiscard]] static Vector4Simd<T> max(const Vector4Simd<T>& a, const Vector4Simd<T>& b) noexcept
    {
        return Vector4Simd<T>{ simd::vectorMax(a.reg, b.reg) };
    }

    /// @brief Clamps `value` component-wise to `[minVec, maxVec]`.
    /// @param[in] value Vector to clamp.
    /// @param[in] minVec Lower bound vector.
    /// @param[in] maxVec Upper bound vector.
    /// @return Clamped `Vector4Simd<T>`.
    [[nodiscard]] static Vector4Simd<T>
        clamp(const Vector4Simd<T>& value, const Vector4Simd<T>& minVec, const Vector4Simd<T>& maxVec) noexcept
    {
        return Vector4Simd<T>{ simd::vectorClamp(value.reg, minVec.reg, maxVec.reg) };
    }

    /// @brief Linearly interpolates between `start` and `end` by scalar `alpha`.
    /// @param[in] start Start vector (`alpha = 0`).
    /// @param[in] end End vector (`alpha = 1`).
    /// @param[in] alpha Interpolation factor.
    /// @return Interpolated `Vector4Simd<T>`.
    [[nodiscard]] static Vector4Simd<T>
        lerp(const Vector4Simd<T>& start, const Vector4Simd<T>& end, const T alpha) noexcept
    {
        return Vector4Simd<T>{ simd::vectorLerp(start.reg, end.reg, alpha) };
    }

    /// @brief Fused multiply-add `(a * b) + c`.
    /// @param[in] a First multiplicand.
    /// @param[in] b Second multiplicand.
    /// @param[in] c Addend.
    /// @return Result of `(a * b) + c`.
    [[nodiscard]] static Vector4Simd<T>
        mulAdd(const Vector4Simd<T>& a, const Vector4Simd<T>& b, const Vector4Simd<T>& c) noexcept
    {
        return Vector4Simd<T>{ simd::vectorMulAdd(a.reg, b.reg, c.reg) };
    }

    /// @brief Checks if all four lanes are within `epsilon` of `other`.
    /// @param[in] other Vector to compare against.
    /// @param[in] epsilon Maximum allowed absolute difference per lane.
    /// @return `true` if all four lanes are within `epsilon`.
    [[nodiscard]] bool isNearlyEqual(const Vector4Simd<T>& other, const T epsilon = Constants<T>::delta) const noexcept
    {
        return simd::vectorAllNearEqual(reg, other.reg, epsilon);
    }

    /// @brief Checks if all four lanes are finite (not NaN or infinity).
    /// @return `true` if all four lanes are finite.
    [[nodiscard]] bool isFinite() const noexcept
    {
        return simd::vectorIsFinite(reg);
    }

    /// @brief Unary plus operator.
    /// @return Copy of this vector.
    [[nodiscard]] Vector4Simd<T> operator+() const noexcept
    {
        return *this;
    }

    /// @brief Unary negation operator.
    /// @return Negated `Vector4Simd<T>`.
    [[nodiscard]] Vector4Simd<T> operator-() const noexcept
    {
        return Vector4Simd<T>{ simd::vectorNeg(reg) };
    }

    /// @brief Component-wise in-place addition.
    /// @param[in] rhs Vector to add.
    /// @return Reference to `*this`.
    Vector4Simd<T>& operator+=(const Vector4Simd<T>& rhs) noexcept
    {
        reg = simd::vectorAdd(reg, rhs.reg);
        return *this;
    }

    /// @brief Component-wise in-place subtraction.
    /// @param[in] rhs Vector to subtract.
    /// @return Reference to `*this`.
    Vector4Simd<T>& operator-=(const Vector4Simd<T>& rhs) noexcept
    {
        reg = simd::vectorSub(reg, rhs.reg);
        return *this;
    }

    /// @brief Component-wise in-place multiplication.
    /// @param[in] rhs Vector to multiply by.
    /// @return Reference to `*this`.
    Vector4Simd<T>& operator*=(const Vector4Simd<T>& rhs) noexcept
    {
        reg = simd::vectorMul(reg, rhs.reg);
        return *this;
    }

    /// @brief Component-wise in-place division.
    /// @param[in] rhs Non-zero divisor vector.
    /// @return Reference to `*this`.
    Vector4Simd<T>& operator/=(const Vector4Simd<T>& rhs) noexcept
    {
        reg = simd::vectorDiv(reg, rhs.reg);
        return *this;
    }

    /// @brief Component-wise in-place scalar multiplication.
    /// @param[in] scalar Scalar multiplier.
    /// @return Reference to `*this`.
    Vector4Simd<T>& operator*=(const T scalar) noexcept
    {
        reg = simd::vectorMul(reg, simd::vectorSet(scalar));
        return *this;
    }

    /// @brief Component-wise in-place scalar division.
    /// @param[in] scalar Non-zero scalar divisor.
    /// @return Reference to `*this`.
    Vector4Simd<T>& operator/=(const T scalar) noexcept
    {
        reg = simd::vectorMul(reg, simd::vectorSet(T{ 1 } / scalar));
        return *this;
    }
};

/// @brief Component-wise addition of two `Vector4Simd<T>`.
/// @tparam T Floating-point scalar type.
/// @param[in] lhs Left-hand vector.
/// @param[in] rhs Right-hand vector.
/// @return Component-wise sum.
template <concepts::IsFloatingPoint T>
[[nodiscard]] inline Vector4Simd<T> operator+(const Vector4Simd<T>& lhs, const Vector4Simd<T>& rhs) noexcept
{
    return Vector4Simd<T>{ simd::vectorAdd(lhs.reg, rhs.reg) };
}

/// @brief Component-wise subtraction of two `Vector4Simd<T>`.
/// @tparam T Floating-point scalar type.
/// @param[in] lhs Left-hand vector.
/// @param[in] rhs Right-hand vector.
/// @return Component-wise difference.
template <concepts::IsFloatingPoint T>
[[nodiscard]] inline Vector4Simd<T> operator-(const Vector4Simd<T>& lhs, const Vector4Simd<T>& rhs) noexcept
{
    return Vector4Simd<T>{ simd::vectorSub(lhs.reg, rhs.reg) };
}

/// @brief Component-wise multiplication of two `Vector4Simd<T>`.
/// @tparam T Floating-point scalar type.
/// @param[in] lhs Left-hand vector.
/// @param[in] rhs Right-hand vector.
/// @return Component-wise product.
template <concepts::IsFloatingPoint T>
[[nodiscard]] inline Vector4Simd<T> operator*(const Vector4Simd<T>& lhs, const Vector4Simd<T>& rhs) noexcept
{
    return Vector4Simd<T>{ simd::vectorMul(lhs.reg, rhs.reg) };
}

/// @brief Component-wise division of two `Vector4Simd<T>`.
/// @tparam T Floating-point scalar type.
/// @param[in] lhs Dividend vector.
/// @param[in] rhs Non-zero divisor vector.
/// @return Component-wise quotient.
template <concepts::IsFloatingPoint T>
[[nodiscard]] inline Vector4Simd<T> operator/(const Vector4Simd<T>& lhs, const Vector4Simd<T>& rhs) noexcept
{
    return Vector4Simd<T>{ simd::vectorDiv(lhs.reg, rhs.reg) };
}

/// @brief Component-wise multiplication of `Vector4Simd<T>` by scalar.
/// @tparam T Floating-point scalar type.
/// @param[in] lhs Vector to scale.
/// @param[in] scalar Scalar multiplier.
/// @return Scaled vector.
template <concepts::IsFloatingPoint T>
[[nodiscard]] inline Vector4Simd<T> operator*(const Vector4Simd<T>& lhs, const T scalar) noexcept
{
    return Vector4Simd<T>{ simd::vectorMul(lhs.reg, simd::vectorSet(scalar)) };
}

/// @brief Component-wise multiplication of scalar by `Vector4Simd<T>`.
/// @tparam T Floating-point scalar type.
/// @param[in] scalar Scalar multiplier.
/// @param[in] rhs Vector to scale.
/// @return Scaled vector.
template <concepts::IsFloatingPoint T>
[[nodiscard]] inline Vector4Simd<T> operator*(const T scalar, const Vector4Simd<T>& rhs) noexcept
{
    return rhs * scalar;
}

/// @brief Component-wise division of `Vector4Simd<T>` by scalar.
/// @tparam T Floating-point scalar type.
/// @param[in] lhs Vector to divide.
/// @param[in] scalar Non-zero scalar divisor.
/// @return Divided vector.
template <concepts::IsFloatingPoint T>
[[nodiscard]] inline Vector4Simd<T> operator/(const Vector4Simd<T>& lhs, const T scalar) noexcept
{
    return lhs * (T{ 1 } / scalar);
}

using Vector4SimdF = Vector4Simd<gp::Float32>;
using Vector4SimdD = Vector4Simd<gp::Float64>;

static_assert(alignof(Vector4SimdF) >= 16, "Vector4SimdF must be at least 16-byte aligned.");
static_assert(alignof(Vector4SimdD) >= 16, "Vector4SimdD must be at least 16-byte aligned.");

}   // namespace gp::math
