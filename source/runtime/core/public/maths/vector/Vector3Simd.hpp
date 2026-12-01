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
#include "maths/vector/Vector3.hpp"
#include <type_traits>

namespace gp::math
{

/// @brief An aligned, register-resident 3D SIMD vector backed directly by `gp::simd::Vector4F/D`.
/// @tparam T Floating-point scalar type (`gp::Float32` or `gp::Float64`).
/// @details Keeps `x, y, z` in a single SIMD register with zero load/store overhead across chained operations.
///          The 4th lane (`w`) defaults to `0` and is ignored by 3D geometric queries (`dot`, `cross`, `length`).
template <concepts::IsFloatingPoint T>
struct alignas(alignof(typename simd::SimdTraits<T>::Vector4)) Vector3Simd
{
    static_assert(
        std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>,
        "Vector3Simd only supports gp::Float32 and gp::Float64."
    );

public:
    using SimdVector = typename simd::SimdTraits<T>::Vector4;
    using SimdVectorArg = simd::Arg<SimdVector>;

    SimdVector reg{};

public:
    /// @brief Default-constructs a zero-initialized SIMD 3D vector `(0, 0, 0)`.
    Vector3Simd() noexcept
        : reg(simd::vectorSet(T{ 0 }))
    {}

    /// @brief Constructs a SIMD 3D vector from explicit `x, y, z` components (`w = 0`).
    /// @param[in] inX X component.
    /// @param[in] inY Y component.
    /// @param[in] inZ Z component.
    Vector3Simd(const T inX, const T inY, const T inZ) noexcept
        : reg(simd::vectorSet(inX, inY, inZ, T{ 0 }))
    {}

    /// @brief Constructs a SIMD 3D vector with `x, y, z` set to `scalar` (`w = 0`).
    /// @param[in] scalar Value assigned to `x`, `y`, and `z`.
    explicit Vector3Simd(const T scalar) noexcept
        : reg(simd::vectorSet(scalar, scalar, scalar, T{ 0 }))
    {}

    /// @brief Constructs a SIMD 3D vector directly from a raw SIMD register.
    /// @param[in] inReg Source SIMD 4-lane register.
    explicit Vector3Simd(SimdVectorArg inReg) noexcept
        : reg(inReg)
    {}

    /// @brief Constructs a SIMD 3D vector from a packed `Vector3<T>`.
    /// @param[in] vec Packed 3D vector.
    /// @param[in] inW Optional value for the 4th SIMD lane (defaults to `0`).
    explicit Vector3Simd(const Vector3<T>& vec, const T inW = T{ 0 }) noexcept
        : reg(vec.toSimd(inW))
    {}

    /// @brief Returns the zero vector `(0, 0, 0)`.
    /// @return Zero-initialized `Vector3Simd<T>`.
    [[nodiscard]] static Vector3Simd<T> zero() noexcept
    {
        return Vector3Simd<T>{};
    }

    /// @brief Returns the vector `(1, 1, 1)`.
    /// @return `Vector3Simd<T>` with `x = y = z = 1`.
    [[nodiscard]] static Vector3Simd<T> one() noexcept
    {
        return Vector3Simd<T>{ T{ 1 }, T{ 1 }, T{ 1 } };
    }

    /// @brief Constructs a `Vector3Simd<T>` from a raw SIMD register.
    /// @param[in] inReg Source SIMD register.
    /// @return Wrapped `Vector3Simd<T>`.
    [[nodiscard]] static Vector3Simd<T> fromSimd(SimdVectorArg inReg) noexcept
    {
        return Vector3Simd<T>{ inReg };
    }

    /// @brief Returns the underlying SIMD register.
    /// @return Raw `SimdVector` register value.
    [[nodiscard]] SimdVector toSimd() const noexcept
    {
        return reg;
    }

    /// @brief Unpacks the `x, y, z` lanes into a tightly packed `Vector3<T>`.
    /// @return Packed `Vector3<T>`.
    [[nodiscard]] Vector3<T> toVector() const noexcept
    {
        return Vector3<T>::fromSimd(reg);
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

    /// @brief Computes the 3D dot product with `other`.
    /// @param[in] other Second 3D SIMD vector.
    /// @return Scalar dot product `x * other.x + y * other.y + z * other.z`.
    [[nodiscard]] T dot(const Vector3Simd<T>& other) const noexcept
    {
        return simd::vectorDot3(reg, other.reg);
    }

    /// @brief Computes the 3D cross product with `other`.
    /// @param[in] other Second 3D SIMD vector.
    /// @return Cross product vector `this x other`.
    [[nodiscard]] Vector3Simd<T> cross(const Vector3Simd<T>& other) const noexcept
    {
        return Vector3Simd<T>{ simd::vectorCross3(reg, other.reg) };
    }

    /// @brief Computes the squared 3D Euclidean length.
    /// @return Scalar `x^2 + y^2 + z^2`.
    [[nodiscard]] T lengthSquared() const noexcept
    {
        return simd::vectorLengthSquared3(reg);
    }

    /// @brief Computes the 3D Euclidean length.
    /// @return Scalar `sqrt(x^2 + y^2 + z^2)`.
    [[nodiscard]] T length() const noexcept
    {
        return simd::vectorLength3(reg);
    }

    /// @brief Computes the 3D Euclidean distance to `other`.
    /// @param[in] other Target 3D SIMD vector.
    /// @return Scalar distance `|this - other|`.
    [[nodiscard]] T distanceTo(const Vector3Simd<T>& other) const noexcept
    {
        return simd::vectorDistance3(reg, other.reg);
    }

    /// @brief Returns a safely normalized unit 3D vector, or `fallback` if length is near zero.
    /// @param[in] fallback Vector returned when length is below `tolerance`.
    /// @param[in] tolerance Minimum length threshold.
    /// @return Unit-length `Vector3Simd<T>`, or `fallback`.
    [[nodiscard]] Vector3Simd<T> safeNormalized(
        const Vector3Simd<T>& fallback = zero(), const T tolerance = Constants<T>::smallNumber
    ) const noexcept
    {
        return Vector3Simd<T>{ simd::vectorNormalize3(reg, fallback.reg, tolerance) };
    }

    /// @brief Checks whether this 3D vector has unit length within `threshold`.
    /// @param[in] threshold Maximum allowed deviation of `lengthSquared()` from `1`.
    /// @return `true` if normalized within `threshold`.
    [[nodiscard]] bool isNormalized(const T threshold = Constants<T>::delta) const noexcept
    {
        return simd::vectorIsNormalized3(reg, threshold);
    }

    /// @brief Returns the component-wise absolute value.
    /// @return `Vector3Simd<T>` with `(|x|, |y|, |z|)`.
    [[nodiscard]] Vector3Simd<T> abs() const noexcept
    {
        return Vector3Simd<T>{ simd::vectorAbs(reg) };
    }

    /// @brief Returns the component-wise minimum of `a` and `b`.
    /// @param[in] a First vector.
    /// @param[in] b Second vector.
    /// @return Component-wise minimum vector.
    [[nodiscard]] static Vector3Simd<T> min(const Vector3Simd<T>& a, const Vector3Simd<T>& b) noexcept
    {
        return Vector3Simd<T>{ simd::vectorMin(a.reg, b.reg) };
    }

    /// @brief Returns the component-wise maximum of `a` and `b`.
    /// @param[in] a First vector.
    /// @param[in] b Second vector.
    /// @return Component-wise maximum vector.
    [[nodiscard]] static Vector3Simd<T> max(const Vector3Simd<T>& a, const Vector3Simd<T>& b) noexcept
    {
        return Vector3Simd<T>{ simd::vectorMax(a.reg, b.reg) };
    }

    /// @brief Clamps `value` component-wise to `[minVec, maxVec]`.
    /// @param[in] value Vector to clamp.
    /// @param[in] minVec Lower bound vector.
    /// @param[in] maxVec Upper bound vector.
    /// @return Clamped `Vector3Simd<T>`.
    [[nodiscard]] static Vector3Simd<T>
        clamp(const Vector3Simd<T>& value, const Vector3Simd<T>& minVec, const Vector3Simd<T>& maxVec) noexcept
    {
        return Vector3Simd<T>{ simd::vectorClamp(value.reg, minVec.reg, maxVec.reg) };
    }

    /// @brief Linearly interpolates between `start` and `end` by scalar `alpha`.
    /// @param[in] start Start vector (`alpha = 0`).
    /// @param[in] end End vector (`alpha = 1`).
    /// @param[in] alpha Interpolation factor.
    /// @return Interpolated `Vector3Simd<T>`.
    [[nodiscard]] static Vector3Simd<T>
        lerp(const Vector3Simd<T>& start, const Vector3Simd<T>& end, const T alpha) noexcept
    {
        return Vector3Simd<T>{ simd::vectorLerp(start.reg, end.reg, alpha) };
    }

    /// @brief Fused multiply-add `(a * b) + c`.
    /// @param[in] a First multiplicand.
    /// @param[in] b Second multiplicand.
    /// @param[in] c Addend.
    /// @return Result of `(a * b) + c`.
    [[nodiscard]] static Vector3Simd<T>
        mulAdd(const Vector3Simd<T>& a, const Vector3Simd<T>& b, const Vector3Simd<T>& c) noexcept
    {
        return Vector3Simd<T>{ simd::vectorMulAdd(a.reg, b.reg, c.reg) };
    }

    /// @brief Checks if `x, y, z` are within `epsilon` of `other`.
    /// @param[in] other Vector to compare against.
    /// @param[in] epsilon Maximum allowed absolute difference per lane.
    /// @return `true` if all three lanes are within `epsilon`.
    [[nodiscard]] bool isNearlyEqual(const Vector3Simd<T>& other, const T epsilon = Constants<T>::delta) const noexcept
    {
        return simd::vectorAllNearEqual3(reg, other.reg, epsilon);
    }

    /// @brief Checks if `x, y, z` are finite (not NaN or infinity).
    /// @return `true` if all three lanes are finite.
    [[nodiscard]] bool isFinite() const noexcept
    {
        return simd::vectorIsFinite3(reg);
    }

    /// @brief Unary plus operator.
    /// @return Copy of this vector.
    [[nodiscard]] Vector3Simd<T> operator+() const noexcept
    {
        return *this;
    }

    /// @brief Unary negation operator.
    /// @return Negated `Vector3Simd<T>`.
    [[nodiscard]] Vector3Simd<T> operator-() const noexcept
    {
        return Vector3Simd<T>{ simd::vectorNeg(reg) };
    }

    /// @brief Component-wise in-place addition.
    /// @param[in] rhs Vector to add.
    /// @return Reference to `*this`.
    Vector3Simd<T>& operator+=(const Vector3Simd<T>& rhs) noexcept
    {
        reg = simd::vectorAdd(reg, rhs.reg);
        return *this;
    }

    /// @brief Component-wise in-place subtraction.
    /// @param[in] rhs Vector to subtract.
    /// @return Reference to `*this`.
    Vector3Simd<T>& operator-=(const Vector3Simd<T>& rhs) noexcept
    {
        reg = simd::vectorSub(reg, rhs.reg);
        return *this;
    }

    /// @brief Component-wise in-place multiplication.
    /// @param[in] rhs Vector to multiply by.
    /// @return Reference to `*this`.
    Vector3Simd<T>& operator*=(const Vector3Simd<T>& rhs) noexcept
    {
        reg = simd::vectorMul(reg, rhs.reg);
        return *this;
    }

    /// @brief Component-wise in-place scalar multiplication.
    /// @param[in] scalar Scalar multiplier.
    /// @return Reference to `*this`.
    Vector3Simd<T>& operator*=(const T scalar) noexcept
    {
        reg = simd::vectorMul(reg, simd::vectorSet(scalar));
        return *this;
    }

    /// @brief Component-wise in-place scalar division.
    /// @param[in] scalar Non-zero scalar divisor.
    /// @return Reference to `*this`.
    Vector3Simd<T>& operator/=(const T scalar) noexcept
    {
        reg = simd::vectorMul(reg, simd::vectorSet(T{ 1 } / scalar));
        return *this;
    }
};

/// @brief Component-wise addition of two `Vector3Simd<T>`.
/// @tparam T Floating-point scalar type.
/// @param[in] lhs Left-hand vector.
/// @param[in] rhs Right-hand vector.
/// @return Component-wise sum.
template <concepts::IsFloatingPoint T>
[[nodiscard]] inline Vector3Simd<T> operator+(const Vector3Simd<T>& lhs, const Vector3Simd<T>& rhs) noexcept
{
    return Vector3Simd<T>{ simd::vectorAdd(lhs.reg, rhs.reg) };
}

/// @brief Component-wise subtraction of two `Vector3Simd<T>`.
/// @tparam T Floating-point scalar type.
/// @param[in] lhs Left-hand vector.
/// @param[in] rhs Right-hand vector.
/// @return Component-wise difference.
template <concepts::IsFloatingPoint T>
[[nodiscard]] inline Vector3Simd<T> operator-(const Vector3Simd<T>& lhs, const Vector3Simd<T>& rhs) noexcept
{
    return Vector3Simd<T>{ simd::vectorSub(lhs.reg, rhs.reg) };
}

/// @brief Component-wise multiplication of two `Vector3Simd<T>`.
/// @tparam T Floating-point scalar type.
/// @param[in] lhs Left-hand vector.
/// @param[in] rhs Right-hand vector.
/// @return Component-wise product.
template <concepts::IsFloatingPoint T>
[[nodiscard]] inline Vector3Simd<T> operator*(const Vector3Simd<T>& lhs, const Vector3Simd<T>& rhs) noexcept
{
    return Vector3Simd<T>{ simd::vectorMul(lhs.reg, rhs.reg) };
}

/// @brief Component-wise multiplication of `Vector3Simd<T>` by scalar.
/// @tparam T Floating-point scalar type.
/// @param[in] lhs Vector to scale.
/// @param[in] scalar Scalar multiplier.
/// @return Scaled vector.
template <concepts::IsFloatingPoint T>
[[nodiscard]] inline Vector3Simd<T> operator*(const Vector3Simd<T>& lhs, const T scalar) noexcept
{
    return Vector3Simd<T>{ simd::vectorMul(lhs.reg, simd::vectorSet(scalar)) };
}

/// @brief Component-wise multiplication of scalar by `Vector3Simd<T>`.
/// @tparam T Floating-point scalar type.
/// @param[in] scalar Scalar multiplier.
/// @param[in] rhs Vector to scale.
/// @return Scaled vector.
template <concepts::IsFloatingPoint T>
[[nodiscard]] inline Vector3Simd<T> operator*(const T scalar, const Vector3Simd<T>& rhs) noexcept
{
    return rhs * scalar;
}

/// @brief Component-wise division of `Vector3Simd<T>` by scalar.
/// @tparam T Floating-point scalar type.
/// @param[in] lhs Vector to divide.
/// @param[in] scalar Non-zero scalar divisor.
/// @return Divided vector.
template <concepts::IsFloatingPoint T>
[[nodiscard]] inline Vector3Simd<T> operator/(const Vector3Simd<T>& lhs, const T scalar) noexcept
{
    return lhs * (T{ 1 } / scalar);
}

using Vector3SimdF = Vector3Simd<gp::Float32>;
using Vector3SimdD = Vector3Simd<gp::Float64>;

static_assert(alignof(Vector3SimdF) >= 16, "Vector3SimdF must be at least 16-byte aligned.");
static_assert(alignof(Vector3SimdD) >= 16, "Vector3SimdD must be at least 16-byte aligned.");

}   // namespace gp::math
