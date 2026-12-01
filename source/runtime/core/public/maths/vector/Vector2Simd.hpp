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
#include "maths/vector/Vector2.hpp"
#include <type_traits>

namespace gp::math
{

/// @brief An aligned, register-resident 2D SIMD vector backed directly by `gp::simd::Vector4F/D`.
/// @tparam T Floating-point scalar type (`gp::Float32` or `gp::Float64`).
/// @details Eliminates repeated load/store overhead in tight simulation, physics, and 2D culling loops.
///          Unused `z` and `w` lanes are zero-initialized on construction.
template <concepts::IsFloatingPoint T>
struct alignas(alignof(typename simd::SimdTraits<T>::Vector4)) Vector2Simd
{
    static_assert(
        std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>,
        "Vector2Simd only supports gp::Float32 and gp::Float64."
    );

public:
    using SimdVector = typename simd::SimdTraits<T>::Vector4;
    using SimdVectorArg = simd::Arg<SimdVector>;

    SimdVector reg{};

public:
    /// @brief Default-constructs a zero-initialized SIMD 2D vector `(0, 0)`.
    Vector2Simd() noexcept
        : reg(simd::vectorSet(T{ 0 }))
    {}

    /// @brief Constructs a SIMD 2D vector from explicit `x` and `y` components (`z = w = 0`).
    /// @param[in] inX X component.
    /// @param[in] inY Y component.
    Vector2Simd(const T inX, const T inY) noexcept
        : reg(simd::vectorSet(inX, inY, T{ 0 }, T{ 0 }))
    {}

    /// @brief Constructs a SIMD 2D vector with both `x` and `y` set to `scalar` (`z = w = 0`).
    /// @param[in] scalar Value assigned to `x` and `y`.
    explicit Vector2Simd(const T scalar) noexcept
        : reg(simd::vectorSet(scalar, scalar, T{ 0 }, T{ 0 }))
    {}

    /// @brief Constructs a SIMD 2D vector directly from a raw SIMD register.
    /// @param[in] inReg Source SIMD 4-lane register.
    explicit Vector2Simd(SimdVectorArg inReg) noexcept
        : reg(inReg)
    {}

    /// @brief Constructs a SIMD 2D vector from a packed `Vector2<T>`.
    /// @param[in] vec Packed 2D vector.
    explicit Vector2Simd(const Vector2<T>& vec) noexcept
        : reg(vec.toSimd())
    {}

    /// @brief Returns the zero vector `(0, 0)`.
    /// @return Zero-initialized `Vector2Simd<T>`.
    [[nodiscard]] static Vector2Simd<T> zero() noexcept
    {
        return Vector2Simd<T>{};
    }

    /// @brief Returns the unit vector `(1, 1)`.
    /// @return `Vector2Simd<T>` with `x = y = 1`.
    [[nodiscard]] static Vector2Simd<T> one() noexcept
    {
        return Vector2Simd<T>{ T{ 1 }, T{ 1 } };
    }

    /// @brief Constructs a `Vector2Simd<T>` from a raw SIMD register.
    /// @param[in] inReg Source SIMD register.
    /// @return Wrapped `Vector2Simd<T>`.
    [[nodiscard]] static Vector2Simd<T> fromSimd(SimdVectorArg inReg) noexcept
    {
        return Vector2Simd<T>{ inReg };
    }

    /// @brief Returns the underlying SIMD register.
    /// @return Raw `SimdVector` register value.
    [[nodiscard]] SimdVector toSimd() const noexcept
    {
        return reg;
    }

    /// @brief Unpacks the `x` and `y` lanes into a tightly packed `Vector2<T>`.
    /// @return Packed `Vector2<T>`.
    [[nodiscard]] Vector2<T> toVector() const noexcept
    {
        return Vector2<T>::fromSimd(reg);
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

    /// @brief Computes the 2D dot product with `other`.
    /// @param[in] other Second 2D SIMD vector.
    /// @return Scalar dot product `x * other.x + y * other.y`.
    [[nodiscard]] T dot(const Vector2Simd<T>& other) const noexcept
    {
        const SimdVector prod = simd::vectorMul(reg, other.reg);
        return simd::vectorGetX(prod) + simd::vectorGetY(prod);
    }

    /// @brief Computes the 2D scalar cross product (`x * other.y - y * other.x`).
    /// @param[in] other Second 2D SIMD vector.
    /// @return Scalar 2D cross product.
    [[nodiscard]] T cross(const Vector2Simd<T>& other) const noexcept
    {
        return (x() * other.y()) - (y() * other.x());
    }

    /// @brief Computes the squared Euclidean length in 2D.
    /// @return Scalar `x^2 + y^2`.
    [[nodiscard]] T lengthSquared() const noexcept
    {
        return dot(*this);
    }

    /// @brief Computes the Euclidean length in 2D.
    /// @return Scalar `sqrt(x^2 + y^2)`.
    [[nodiscard]] T length() const noexcept
    {
        return simd::scalarSqrt(lengthSquared());
    }

    /// @brief Returns a safely normalized unit 2D vector, or `fallback` if length squared is within `tolerance^2`.
    /// @param[in] fallback Vector returned when length is near zero.
    /// @param[in] tolerance Minimum length threshold.
    /// @return Unit-length `Vector2Simd<T>`, or `fallback`.
    [[nodiscard]] Vector2Simd<T> safeNormalized(
        const Vector2Simd<T>& fallback = zero(), const T tolerance = Constants<T>::smallNumber
    ) const noexcept
    {
        const T lenSq = lengthSquared();
        if (lenSq <= tolerance * tolerance)
        {
            return fallback;
        }
        const SimdVector invLen = simd::vectorSet(simd::scalarSqrtReciprocal(lenSq));
        return Vector2Simd<T>{ simd::vectorMul(reg, invLen) };
    }

    /// @brief Returns the component-wise absolute value.
    /// @return `Vector2Simd<T>` with `(|x|, |y|)`.
    [[nodiscard]] Vector2Simd<T> abs() const noexcept
    {
        return Vector2Simd<T>{ simd::vectorAbs(reg) };
    }

    /// @brief Returns the component-wise minimum of `a` and `b`.
    /// @param[in] a First vector.
    /// @param[in] b Second vector.
    /// @return Component-wise minimum vector.
    [[nodiscard]] static Vector2Simd<T> min(const Vector2Simd<T>& a, const Vector2Simd<T>& b) noexcept
    {
        return Vector2Simd<T>{ simd::vectorMin(a.reg, b.reg) };
    }

    /// @brief Returns the component-wise maximum of `a` and `b`.
    /// @param[in] a First vector.
    /// @param[in] b Second vector.
    /// @return Component-wise maximum vector.
    [[nodiscard]] static Vector2Simd<T> max(const Vector2Simd<T>& a, const Vector2Simd<T>& b) noexcept
    {
        return Vector2Simd<T>{ simd::vectorMax(a.reg, b.reg) };
    }

    /// @brief Clamps `value` component-wise to `[minVec, maxVec]`.
    /// @param[in] value Vector to clamp.
    /// @param[in] minVec Lower bound vector.
    /// @param[in] maxVec Upper bound vector.
    /// @return Clamped `Vector2Simd<T>`.
    [[nodiscard]] static Vector2Simd<T>
        clamp(const Vector2Simd<T>& value, const Vector2Simd<T>& minVec, const Vector2Simd<T>& maxVec) noexcept
    {
        return Vector2Simd<T>{ simd::vectorClamp(value.reg, minVec.reg, maxVec.reg) };
    }

    /// @brief Linearly interpolates between `start` and `end` by scalar `alpha`.
    /// @param[in] start Start vector (`alpha = 0`).
    /// @param[in] end End vector (`alpha = 1`).
    /// @param[in] alpha Interpolation factor.
    /// @return Interpolated `Vector2Simd<T>`.
    [[nodiscard]] static Vector2Simd<T>
        lerp(const Vector2Simd<T>& start, const Vector2Simd<T>& end, const T alpha) noexcept
    {
        return Vector2Simd<T>{ simd::vectorLerp(start.reg, end.reg, alpha) };
    }

    /// @brief Fused multiply-add `(a * b) + c`.
    /// @param[in] a First multiplicand.
    /// @param[in] b Second multiplicand.
    /// @param[in] c Addend.
    /// @return Result of `(a * b) + c`.
    [[nodiscard]] static Vector2Simd<T>
        mulAdd(const Vector2Simd<T>& a, const Vector2Simd<T>& b, const Vector2Simd<T>& c) noexcept
    {
        return Vector2Simd<T>{ simd::vectorMulAdd(a.reg, b.reg, c.reg) };
    }

    /// @brief Checks if `x` and `y` are within `epsilon` of `other`.
    /// @param[in] other Vector to compare against.
    /// @param[in] epsilon Maximum allowed absolute difference per lane.
    /// @return `true` if both lanes are within `epsilon`.
    [[nodiscard]] bool isNearlyEqual(const Vector2Simd<T>& other, const T epsilon = Constants<T>::delta) const noexcept
    {
        return simd::vectorAllNearEqual2(reg, other.reg, epsilon);
    }

    /// @brief Checks if `x` and `y` are finite (not NaN or infinity).
    /// @return `true` if both lanes are finite.
    [[nodiscard]] bool isFinite() const noexcept
    {
        return simd::vectorIsFinite2(reg);
    }

    /// @brief Unary plus operator.
    /// @return Copy of this vector.
    [[nodiscard]] Vector2Simd<T> operator+() const noexcept
    {
        return *this;
    }

    /// @brief Unary negation operator.
    /// @return Negated `Vector2Simd<T>`.
    [[nodiscard]] Vector2Simd<T> operator-() const noexcept
    {
        return Vector2Simd<T>{ simd::vectorNeg(reg) };
    }

    /// @brief Component-wise in-place addition.
    /// @param[in] rhs Vector to add.
    /// @return Reference to `*this`.
    Vector2Simd<T>& operator+=(const Vector2Simd<T>& rhs) noexcept
    {
        reg = simd::vectorAdd(reg, rhs.reg);
        return *this;
    }

    /// @brief Component-wise in-place subtraction.
    /// @param[in] rhs Vector to subtract.
    /// @return Reference to `*this`.
    Vector2Simd<T>& operator-=(const Vector2Simd<T>& rhs) noexcept
    {
        reg = simd::vectorSub(reg, rhs.reg);
        return *this;
    }

    /// @brief Component-wise in-place multiplication.
    /// @param[in] rhs Vector to multiply by.
    /// @return Reference to `*this`.
    Vector2Simd<T>& operator*=(const Vector2Simd<T>& rhs) noexcept
    {
        reg = simd::vectorMul(reg, rhs.reg);
        return *this;
    }

    /// @brief Component-wise in-place scalar multiplication.
    /// @param[in] scalar Scalar multiplier.
    /// @return Reference to `*this`.
    Vector2Simd<T>& operator*=(const T scalar) noexcept
    {
        reg = simd::vectorMul(reg, simd::vectorSet(scalar));
        return *this;
    }

    /// @brief Component-wise in-place scalar division.
    /// @param[in] scalar Non-zero scalar divisor.
    /// @return Reference to `*this`.
    Vector2Simd<T>& operator/=(const T scalar) noexcept
    {
        reg = simd::vectorMul(reg, simd::vectorSet(T{ 1 } / scalar));
        return *this;
    }
};

/// @brief Component-wise addition of two `Vector2Simd<T>`.
/// @tparam T Floating-point scalar type.
/// @param[in] lhs Left-hand vector.
/// @param[in] rhs Right-hand vector.
/// @return Component-wise sum.
template <concepts::IsFloatingPoint T>
[[nodiscard]] inline Vector2Simd<T> operator+(const Vector2Simd<T>& lhs, const Vector2Simd<T>& rhs) noexcept
{
    return Vector2Simd<T>{ simd::vectorAdd(lhs.reg, rhs.reg) };
}

/// @brief Component-wise subtraction of two `Vector2Simd<T>`.
/// @tparam T Floating-point scalar type.
/// @param[in] lhs Left-hand vector.
/// @param[in] rhs Right-hand vector.
/// @return Component-wise difference.
template <concepts::IsFloatingPoint T>
[[nodiscard]] inline Vector2Simd<T> operator-(const Vector2Simd<T>& lhs, const Vector2Simd<T>& rhs) noexcept
{
    return Vector2Simd<T>{ simd::vectorSub(lhs.reg, rhs.reg) };
}

/// @brief Component-wise multiplication of two `Vector2Simd<T>`.
/// @tparam T Floating-point scalar type.
/// @param[in] lhs Left-hand vector.
/// @param[in] rhs Right-hand vector.
/// @return Component-wise product.
template <concepts::IsFloatingPoint T>
[[nodiscard]] inline Vector2Simd<T> operator*(const Vector2Simd<T>& lhs, const Vector2Simd<T>& rhs) noexcept
{
    return Vector2Simd<T>{ simd::vectorMul(lhs.reg, rhs.reg) };
}

/// @brief Component-wise multiplication of `Vector2Simd<T>` by scalar.
/// @tparam T Floating-point scalar type.
/// @param[in] lhs Vector to scale.
/// @param[in] scalar Scalar multiplier.
/// @return Scaled vector.
template <concepts::IsFloatingPoint T>
[[nodiscard]] inline Vector2Simd<T> operator*(const Vector2Simd<T>& lhs, const T scalar) noexcept
{
    return Vector2Simd<T>{ simd::vectorMul(lhs.reg, simd::vectorSet(scalar)) };
}

/// @brief Component-wise multiplication of scalar by `Vector2Simd<T>`.
/// @tparam T Floating-point scalar type.
/// @param[in] scalar Scalar multiplier.
/// @param[in] rhs Vector to scale.
/// @return Scaled vector.
template <concepts::IsFloatingPoint T>
[[nodiscard]] inline Vector2Simd<T> operator*(const T scalar, const Vector2Simd<T>& rhs) noexcept
{
    return rhs * scalar;
}

/// @brief Component-wise division of `Vector2Simd<T>` by scalar.
/// @tparam T Floating-point scalar type.
/// @param[in] lhs Vector to divide.
/// @param[in] scalar Non-zero scalar divisor.
/// @return Divided vector.
template <concepts::IsFloatingPoint T>
[[nodiscard]] inline Vector2Simd<T> operator/(const Vector2Simd<T>& lhs, const T scalar) noexcept
{
    return lhs * (T{ 1 } / scalar);
}

using Vector2SimdF = Vector2Simd<gp::Float32>;
using Vector2SimdD = Vector2Simd<gp::Float64>;

static_assert(alignof(Vector2SimdF) >= 16, "Vector2SimdF must be at least 16-byte aligned.");
static_assert(alignof(Vector2SimdD) >= 16, "Vector2SimdD must be at least 16-byte aligned.");

}   // namespace gp::math
