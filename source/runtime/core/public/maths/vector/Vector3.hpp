// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "concepts/Concepts.hpp"
#include "CoreMinimal.hpp"
#include "maths/base/Constants.hpp"
#include "maths/base/Scalar.hpp"
#include "maths/base/Thresholds.hpp"
#include "maths/MathForward.hpp"
#include "maths/simd/SimdTraits.hpp"
#include "maths/simd/vector/Vector4D.hpp"
#include "maths/simd/vector/Vector4F.hpp"
#include <type_traits>

namespace gp::math
{

/// @brief A 3D vector template
/// @tparam T The floating-point type for the vector components
template <concepts::IsFloatingPoint T>
struct Vector3
{
public:
    T x;   //<! The x component of the vector
    T y;   //<! The y component of the vector
    T z;   //<! The z component of the vector

public:
    /// @brief Returns a zero vector.
    /// @return A vector with all components set to zero.
    [[nodiscard]] static inline constexpr Vector3<T> zero()
    {
        return { T{ 0 }, T{ 0 }, T{ 0 } };
    }

    /// @brief Returns a vector with all components set to one.
    /// @return A vector with all components set to one.
    [[nodiscard]] static inline constexpr Vector3<T> one()
    {
        return { T{ 1 }, T{ 1 }, T{ 1 } };
    }

    /// @brief Returns a vector pointing upwards.
    /// @return A vector pointing upwards.
    [[nodiscard]] static inline constexpr Vector3<T> up()
    {
        return { T{ 0 }, T{ 1 }, T{ 0 } };
    }

    /// @brief Returns a vector pointing downwards.
    /// @return A vector pointing downwards.
    [[nodiscard]] static inline constexpr Vector3<T> down()
    {
        return { T{ 0 }, T{ -1 }, T{ 0 } };
    }

    /// @brief Returns a vector pointing to the left.
    /// @return A vector pointing to the left.
    [[nodiscard]] static inline constexpr Vector3<T> left()
    {
        return { T{ -1 }, T{ 0 }, T{ 0 } };
    }

    /// @brief Returns a vector pointing to the right.
    /// @return A vector pointing to the right.
    [[nodiscard]] static inline constexpr Vector3<T> right()
    {
        return { T{ 1 }, T{ 0 }, T{ 0 } };
    }

    /// @brief Returns a vector pointing forward.
    /// @return A vector pointing forward.
    [[nodiscard]] static inline constexpr Vector3<T> forward()
    {
        return { T{ 0 }, T{ 0 }, T{ 1 } };
    }

    /// @brief Returns a vector pointing backward.
    /// @return A vector pointing backward.
    [[nodiscard]] static inline constexpr Vector3<T> backward()
    {
        return { T{ 0 }, T{ 0 }, T{ -1 } };
    }

    /// @brief Returns a unit vector along the x-axis.
    /// @return A unit vector along the x-axis.
    [[nodiscard]] static inline constexpr Vector3<T> unitX()
    {
        return { T{ 1 }, T{ 0 }, T{ 0 } };
    }

    /// @brief Returns a unit vector along the y-axis.
    /// @return A unit vector along the y-axis.
    [[nodiscard]] static inline constexpr Vector3<T> unitY()
    {
        return { T{ 0 }, T{ 1 }, T{ 0 } };
    }

    /// @brief Returns a unit vector along the z-axis.
    /// @return A unit vector along the z-axis.
    [[nodiscard]] static inline constexpr Vector3<T> unitZ()
    {
        return { T{ 0 }, T{ 0 }, T{ 1 } };
    }

public:
    /// @brief Default constructor initializes to (0, 0, 0).
    [[nodiscard]] constexpr Vector3() noexcept
        : x(T{ 0 })
        , y(T{ 0 })
        , z(T{ 0 })
    {}

    /// @brief Constructor with individual components.
    /// @param[in] inX The x component of the vector.
    /// @param[in] inY The y component of the vector.
    /// @param[in] inZ The z component of the vector.
    [[nodiscard]] constexpr Vector3(const T inX, const T inY, const T inZ) noexcept
        : x(inX)
        , y(inY)
        , z(inZ)
    {}

    /// @brief Constructor that initializes all components to the same scalar value.
    /// @param[in] scalar The scalar value to initialize all components of the vector.
    [[nodiscard]] explicit constexpr Vector3(const T scalar) noexcept
        : x(scalar)
        , y(scalar)
        , z(scalar)
    {}

    /// @brief Constructor that initializes the vector from an array of 3 components.
    /// @param[in] ptr A pointer to an array of 3 components (x, y, z).
    /// @note The input pointer must not be null and should point to an array of at least 3 elements.
    [[nodiscard]] explicit constexpr Vector3(const T* const ptr) noexcept
        : x(ptr[0])
        , y(ptr[1])
        , z(ptr[2])
    {
        // GP_ASSERT(ptr != nullptr, "Input pointer cannot be null");
    }

    /// @brief Constructor that converts from another Vector3 type with a different floating-point type.
    /// @tparam U The floating-point type of the input vector.
    /// @param[in] vec The input vector to convert from.
    template <concepts::IsFloatingPoint U>
    [[nodiscard]] explicit constexpr Vector3(const Vector3<U>& vec) noexcept
        : x(static_cast<T>(vec.x))
        , y(static_cast<T>(vec.y))
        , z(static_cast<T>(vec.z))
    {}

    /// @brief Constructor that initializes the vector from a Vector2 and one additional component.
    /// @tparam U The floating-point type of the input vector and additional component.
    /// @param[in] vec The input Vector2 to initialize the x and y components of the Vector3.
    /// @param[in] inZ The z component of the Vector3, defaulting to 0 if not provided.
    template <concepts::IsFloatingPoint U = T>
    [[nodiscard]] explicit constexpr Vector3(const Vector2<T>& vec, const U inZ = U{ 0 }) noexcept;

    /// @brief Constructor that initializes the vector from a Vector4 by discarding the w component.
    /// @param[in] vec The input Vector4 to initialize the x, y, and z components of the Vector3.
    [[nodiscard]] explicit constexpr Vector3(const Vector4<T>& vec) noexcept;

public:
    /// @brief Component-wise cross product of this vector with another vector.
    /// @param[in] other The other vector to compute the cross product with.
    /// @return The cross product of this vector and the other vector.
    [[nodiscard]] constexpr Vector3<T> operator^(const Vector3<T>& other) const noexcept
    {
        if !consteval
        {
            if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
            {
                return fromSimd(simd::vectorCross3(toSimd(), other.toSimd()));
            }
        }
        return Vector3<T>(y * other.z - z * other.y, z * other.x - x * other.z, x * other.y - y * other.x);
    }

    /// @brief Component-wise dot product of this vector with another vector.
    /// @param[in] other The other vector to compute the dot product with.
    /// @return The dot product of this vector and the other vector.
    [[nodiscard]] constexpr T operator|(const Vector3<T>& other) const noexcept
    {
        if !consteval
        {
            if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
            {
                return simd::vectorDot3(toSimd(), other.toSimd());
            }
        }
        return x * other.x + y * other.y + z * other.z;
    }

    /// @brief Negation operator, returns a vector with all components negated.
    /// @return A vector with all components negated.
    [[nodiscard]] constexpr Vector3<T> operator-() const noexcept
    {
        if !consteval
        {
            if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
            {
                return fromSimd(simd::vectorNeg(toSimd()));
            }
        }
        return Vector3<T>(-x, -y, -z);
    }

    /// @brief Unary plus operator, returns the vector itself.
    /// @return The vector itself.
    [[nodiscard]] constexpr Vector3<T> operator+() const noexcept
    {
        return *this;
    }

    /// @brief Component-wise addition of this vector with another vector.
    /// @param[in] other The other vector to add to this vector.
    /// @return The component-wise sum of this vector and the other vector.
    [[nodiscard]] constexpr Vector3<T> operator+(const Vector3<T>& other) const noexcept
    {
        if !consteval
        {
            if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
            {
                return fromSimd(simd::vectorAdd(toSimd(), other.toSimd()));
            }
        }
        return Vector3<T>(x + other.x, y + other.y, z + other.z);
    }

    /// @brief Component-wise addition of a scalar bias to this vector.
    /// @param[in] bias The scalar bias to add to each component of the vector.
    /// @return The component-wise sum of this vector and the scalar bias.
    template <concepts::IsArithmetic U>
    [[nodiscard]] constexpr Vector3<T> operator+(const U bias) const noexcept
    {
        const T scalar = static_cast<T>(bias);
        if !consteval
        {
            if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
            {
                return fromSimd(simd::vectorAdd(toSimd(), simd::vectorSet(scalar)));
            }
        }
        return Vector3<T>(x + scalar, y + scalar, z + scalar);
    }

    /// @brief Component-wise subtraction of another vector from this vector.
    /// @param[in] other The other vector to subtract from this vector.
    /// @return The component-wise difference of this vector and the other vector.
    [[nodiscard]] constexpr Vector3<T> operator-(const Vector3<T>& other) const noexcept
    {
        if !consteval
        {
            if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
            {
                return fromSimd(simd::vectorSub(toSimd(), other.toSimd()));
            }
        }
        return Vector3<T>(x - other.x, y - other.y, z - other.z);
    }

    /// @brief Component-wise subtraction of a scalar bias from this vector.
    /// @param[in] bias The scalar bias to subtract from each component of the vector.
    /// @return The component-wise difference of this vector and the scalar bias.
    template <concepts::IsArithmetic U>
    [[nodiscard]] constexpr Vector3<T> operator-(const U bias) const noexcept
    {
        const T scalar = static_cast<T>(bias);
        if !consteval
        {
            if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
            {
                return fromSimd(simd::vectorSub(toSimd(), simd::vectorSet(scalar)));
            }
        }
        return Vector3<T>(x - scalar, y - scalar, z - scalar);
    }

    /// @brief Component-wise multiplication of this vector with another vector.
    /// @param[in] other The other vector to multiply with this vector.
    /// @return The component-wise product of this vector and the other vector.
    [[nodiscard]] constexpr Vector3<T> operator*(const Vector3<T>& other) const noexcept
    {
        if !consteval
        {
            if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
            {
                return fromSimd(simd::vectorMul(toSimd(), other.toSimd()));
            }
        }
        return Vector3<T>(x * other.x, y * other.y, z * other.z);
    }

    /// @brief Component-wise multiplication of this vector by a scalar scale factor.
    /// @param[in] scale The scalar scale factor to multiply each component of the vector by.
    /// @return The component-wise product of this vector and the scalar scale factor.
    template <concepts::IsArithmetic U>
    [[nodiscard]] constexpr Vector3<T> operator*(const U scale) const noexcept
    {
        const T scalar = static_cast<T>(scale);
        if !consteval
        {
            if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
            {
                return fromSimd(simd::vectorMul(toSimd(), simd::vectorSet(scalar)));
            }
        }
        return Vector3<T>(x * scalar, y * scalar, z * scalar);
    }

    /// @brief Component-wise division of this vector by another vector.
    /// @param[in] other The other vector to divide this vector by.
    /// @return The component-wise quotient of this vector and the other vector.
    [[nodiscard]] constexpr Vector3<T> operator/(const Vector3<T>& other) const noexcept
    {
        if !consteval
        {
            if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
            {
                return fromSimd(simd::vectorDiv(toSimd(T{ 1 }), other.toSimd(T{ 1 })));
            }
        }
        return Vector3<T>(x / other.x, y / other.y, z / other.z);
    }

    /// @brief Component-wise division of this vector by a scalar scale factor.
    /// @param[in] scale The scalar scale factor to divide each component of the vector by.
    /// @return The component-wise quotient of this vector and the scalar scale factor.
    /// @details
    /// This operator computes the inverse of the scalar scale factor and multiplies it with each component
    /// of the vector for improved performance, especially when the scalar is a constant or can be optimized by the
    /// compiler.
    template <concepts::IsArithmetic U>
    [[nodiscard]] constexpr Vector3<T> operator/(const U scale) const noexcept
    {
        const T invScale = static_cast<T>(1) / static_cast<T>(scale);
        if !consteval
        {
            if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
            {
                return fromSimd(simd::vectorMul(toSimd(), simd::vectorSet(invScale)));
            }
        }
        return Vector3<T>(x * invScale, y * invScale, z * invScale);
    }

    /// @brief Component-wise equality comparison of this vector with another vector.
    /// @param[in] other The other vector to compare with this vector.
    /// @return True if all components of this vector are equal to the corresponding components of the other vector,
    /// false otherwise.
    [[nodiscard]] constexpr bool operator==(const Vector3<T>& other) const noexcept
    {
        return x == other.x && y == other.y && z == other.z;
    }

    /// @brief Component-wise inequality comparison of this vector with another vector.
    /// @param[in] other The other vector to compare with this vector.
    /// @return True if any component of this vector is not equal to the corresponding component of the other vector,
    /// false otherwise.
    [[nodiscard]] constexpr bool operator!=(const Vector3<T>& other) const noexcept
    {
        return x != other.x || y != other.y || z != other.z;
    }

    /// @brief Subscript operator for non-const access to vector components by index.
    /// @param[in] index The index of the component to access (0 for x, 1 for y, 2 for z).
    /// @return A reference to the component at the specified index.
    /// @note The behavior is undefined if the index is out of range (not 0, 1, or 2).
    [[nodiscard]] constexpr T& operator[](const Int32 index) noexcept
    {
        return this->component(index);
    }

    /// @brief Subscript operator for const access to vector components by index.
    /// @param[in] index The index of the component to access (0 for x, 1 for y, 2 for z).
    /// @return A const reference to the component at the specified index.
    /// @note The behavior is undefined if the index is out of range (not 0, 1, or 2).
    [[nodiscard]] constexpr const T& operator[](const Int32 index) const noexcept
    {
        return this->component(index);
    }

    /// @brief In-place component-wise addition of another vector to this vector.
    /// @param[in] other The other vector to add to this vector.
    /// @return A reference to this vector after the addition.
    constexpr Vector3<T>& operator+=(const Vector3<T>& other) noexcept
    {
        x += other.x;
        y += other.y;
        z += other.z;
        return *this;
    }

    /// @brief In-place component-wise addition of a scalar bias to this vector.
    /// @tparam U The arithmetic type of the scalar bias.
    /// @param[in] bias The scalar bias to add to each component of the vector.
    /// @return A reference to this vector after the addition.
    template <concepts::IsArithmetic U>
    constexpr Vector3<T>& operator+=(const U bias) noexcept
    {
        x += static_cast<T>(bias);
        y += static_cast<T>(bias);
        z += static_cast<T>(bias);
        return *this;
    }

    /// @brief In-place component-wise subtraction of another vector from this vector.
    /// @param[in] other The other vector to subtract from this vector.
    /// @return A reference to this vector after the subtraction.
    constexpr Vector3<T>& operator-=(const Vector3<T>& other) noexcept
    {
        x -= other.x;
        y -= other.y;
        z -= other.z;
        return *this;
    }

    /// @brief In-place component-wise subtraction of a scalar bias from this vector.
    /// @tparam U The arithmetic type of the scalar bias.
    /// @param[in] bias The scalar bias to subtract from each component of the vector.
    /// @return A reference to this vector after the subtraction.
    template <concepts::IsArithmetic U>
    constexpr Vector3<T>& operator-=(const U bias) noexcept
    {
        x -= static_cast<T>(bias);
        y -= static_cast<T>(bias);
        z -= static_cast<T>(bias);
        return *this;
    }

    /// @brief In-place component-wise multiplication of this vector with another vector.
    /// @param[in] other The other vector to multiply with this vector.
    /// @return A reference to this vector after the multiplication.
    constexpr Vector3<T>& operator*=(const Vector3<T>& other) noexcept
    {
        x *= other.x;
        y *= other.y;
        z *= other.z;
        return *this;
    }

    /// @brief In-place component-wise multiplication of this vector by a scalar scale factor.
    /// @tparam U The arithmetic type of the scalar scale factor.
    /// @param[in] scale The scalar scale factor to multiply each component of the vector by.
    /// @return A reference to this vector after the multiplication.
    template <concepts::IsArithmetic U>
    constexpr Vector3<T>& operator*=(const U scale) noexcept
    {
        x *= static_cast<T>(scale);
        y *= static_cast<T>(scale);
        z *= static_cast<T>(scale);
        return *this;
    }

    /// @brief In-place component-wise division of this vector by another vector.
    /// @param[in] other The other vector to divide this vector by.
    /// @return A reference to this vector after the division.
    constexpr Vector3<T>& operator/=(const Vector3<T>& other) noexcept
    {
        x /= other.x;
        y /= other.y;
        z /= other.z;
        return *this;
    }

    /// @brief In-place component-wise division of this vector by a scalar scale factor.
    /// @tparam U The arithmetic type of the scalar scale factor.
    /// @param[in] scale The scalar scale factor to divide each component of the vector by.
    /// @return A reference to this vector after the division.
    template <concepts::IsArithmetic U>
    constexpr Vector3<T>& operator/=(const U scale) noexcept
    {
        GP_ASSERT(scale != T{ 0 }, "Division by zero");
        T invScale = static_cast<T>(1) / static_cast<T>(scale);
        x *= invScale;
        y *= invScale;
        z *= invScale;
        return *this;
    }

public:
    /// @brief Gets a reference to a component of the vector by index.
    /// @param[in] index The index of the component to access (0 for x, 1 for y, 2 for z).
    /// @return A reference to the component at the specified index.
    /// @note The behavior is undefined if the index is out of range (not 0, 1, or 2).
    [[nodiscard]] constexpr T& component(const Int32 index) noexcept
    {
        GP_ASSERT(index >= 0 && index < 3, "Index out of range");
        return *(&x + index);
    }

    /// @brief Gets a const reference to a component of the vector by index.
    /// @param[in] index The index of the component to access (0 for x, 1 for y, 2 for z).
    /// @return A const reference to the component at the specified index.
    /// @note The behavior is undefined if the index is out of range (not 0, 1, or 2).
    [[nodiscard]] constexpr const T& component(const Int32 index) const noexcept
    {
        GP_ASSERT(index >= 0 && index < 3, "Index out of range");
        return *(&x + index);
    }

    /// @brief Component-wise cross product of this vector with another vector.
    /// @param[in] other The other vector to compute the cross product with.
    /// @return The cross product of this vector and the other vector.
    [[nodiscard]] constexpr Vector3<T> cross(const Vector3<T>& other) const noexcept
    {
        return *this ^ other;
    }

    /// @brief Component-wise dot product of this vector with another vector.
    /// @param[in] other The other vector to compute the dot product with.
    /// @return The dot product of this vector and the other vector.
    [[nodiscard]] constexpr T dot(const Vector3<T>& other) const noexcept
    {
        return *this | other;
    }

    /// @brief Checks if this vector is equal to another vector within a given tolerance.
    /// @param[in] other The other vector to compare with this vector.
    /// @param[in] tolerance The tolerance for the comparison.
    /// @return True if all components of this vector are equal to the corresponding components of the other vector
    /// within the tolerance, false otherwise.
    [[nodiscard]] constexpr bool
        equals(const Vector3<T>& other, const T tolerance = Constants<T>::kindaSmallNumber) const noexcept
    {
        if !consteval
        {
            if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
            {
                return simd::vectorAllNearEqual3(toSimd(), other.toSimd(), tolerance);
            }
        }
        return math::abs(x - other.x) <= tolerance && math::abs(y - other.y) <= tolerance &&
               math::abs(z - other.z) <= tolerance;
    }

    /// @brief Checks if all components of this vector are equal within a given tolerance.
    /// @param[in] tolerance The tolerance for the comparison.
    /// @return True if all components of this vector are equal within the tolerance, false otherwise.
    [[nodiscard]] constexpr bool isAllComponentsEqual(const T tolerance = Constants<T>::kindaSmallNumber) const noexcept
    {
        return math::abs(x - y) <= tolerance && math::abs(x - z) <= tolerance && math::abs(y - z) <= tolerance;
    }

    /// @brief Checks if the vector is nearly zero within a given tolerance.
    /// @param[in] tolerance The tolerance for the comparison.
    /// @return True if all components of the vector are nearly zero within the tolerance, false otherwise.
    [[nodiscard]] constexpr bool isNearlyZero(const T tolerance = Constants<T>::kindaSmallNumber) const noexcept
    {
        return math::abs(x) <= tolerance && math::abs(y) <= tolerance && math::abs(z) <= tolerance;
    }

    /// @brief Checks if the vector is exactly zero.
    /// @return True if all components of the vector are exactly zero, false otherwise.
    [[nodiscard]] constexpr bool isZero() const noexcept
    {
        return x == T{ 0 } && y == T{ 0 } && z == T{ 0 };
    }

    /// @brief Checks if the vector is a unit vector within a given tolerance.
    /// @param[in] tolerance The tolerance for the comparison.
    /// @return True if the vector is a unit vector within the tolerance, false otherwise.
    [[nodiscard]] constexpr bool isUnit(const T tolerance = Constants<T>::kindaSmallNumber) const noexcept
    {
        return math::abs(T{ 1 } - lengthSquared()) <= tolerance;
    }

    /// @brief Checks if the vector is normalized within a given tolerance.
    /// @param[in] tolerance The tolerance for the comparison.
    /// @return True if the vector is normalized within the tolerance, false otherwise.
    [[nodiscard]] constexpr bool isNormalized(const T tolerance = Thresholds<T>::vectorNormalized) const noexcept
    {
        return isUnit(tolerance);
    }

    /// @brief Checks if all components of the vector are uniform within a given tolerance.
    /// @param[in] tolerance The tolerance for the comparison.
    /// @return True if all components of the vector are uniform within the tolerance, false otherwise.
    [[nodiscard]] constexpr bool isUniform(const T tolerance = Constants<T>::kindaSmallNumber) const noexcept
    {
        return isAllComponentsEqual(tolerance);
    }

    /// @brief Get the maximum component value of the vector.
    /// @return The maximum component value among x, y, and z.
    [[nodiscard]] constexpr T getMax() const noexcept
    {
        return math::max(x, math::max(y, z));
    }

    /// @brief Get the minimum component value of the vector.
    /// @return The minimum component value among x, y, and z.
    [[nodiscard]] constexpr T getMin() const noexcept
    {
        return math::min(x, math::min(y, z));
    }

    /// @brief Get the maximum absolute component value of the vector.
    /// @return The maximum absolute component value among x, y, and z.
    [[nodiscard]] constexpr T getAbsMax() const noexcept
    {
        return math::max(math::abs(x), math::max(math::abs(y), math::abs(z)));
    }

    /// @brief Get the minimum absolute component value of the vector.
    /// @return The minimum absolute component value among x, y, and z.
    [[nodiscard]] constexpr T getAbsMin() const noexcept
    {
        return math::min(math::abs(x), math::min(math::abs(y), math::abs(z)));
    }

    /// @brief Get the component-wise minimum of this vector and another vector.
    /// @param[in] other The other vector to compare with this vector.
    /// @return A vector containing the minimum of each component between this vector and the other vector.
    [[nodiscard]] constexpr Vector3<T> getComponentMin(const Vector3<T>& other) const noexcept
    {
        if !consteval
        {
            if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
            {
                return fromSimd(simd::vectorMin(toSimd(), other.toSimd()));
            }
        }
        return Vector3<T>(math::min(x, other.x), math::min(y, other.y), math::min(z, other.z));
    }

    /// @brief Get the component-wise maximum of this vector and another vector.
    /// @param[in] other The other vector to compare with this vector.
    /// @return A vector containing the maximum of each component between this vector and the other vector.
    [[nodiscard]] constexpr Vector3<T> getComponentMax(const Vector3<T>& other) const noexcept
    {
        if !consteval
        {
            if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
            {
                return fromSimd(simd::vectorMax(toSimd(), other.toSimd()));
            }
        }
        return Vector3<T>(math::max(x, other.x), math::max(y, other.y), math::max(z, other.z));
    }

    /// @brief Get the component-wise minimum of the absolute values of this vector and another vector.
    /// @param[in] other The other vector to compare with this vector.
    /// @return A vector containing the minimum of the absolute values of each component between this vector and the
    /// other vector.
    [[nodiscard]] constexpr Vector3<T> getComponentAbsMin(const Vector3<T>& other) const noexcept
    {
        if !consteval
        {
            if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
            {
                return fromSimd(simd::vectorMin(simd::vectorAbs(toSimd()), simd::vectorAbs(other.toSimd())));
            }
        }
        return Vector3<T>(
            math::min(math::abs(x), math::abs(other.x)),
            math::min(math::abs(y), math::abs(other.y)),
            math::min(math::abs(z), math::abs(other.z))
        );
    }

    /// @brief Get the component-wise maximum of the absolute values of this vector and another vector.
    /// @param[in] other The other vector to compare with this vector.
    /// @return A vector containing the maximum of the absolute values of each component between this vector and the
    /// other vector.
    [[nodiscard]] constexpr Vector3<T> getComponentAbsMax(const Vector3<T>& other) const noexcept
    {
        if !consteval
        {
            if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
            {
                return fromSimd(simd::vectorMax(simd::vectorAbs(toSimd()), simd::vectorAbs(other.toSimd())));
            }
        }
        return Vector3<T>(
            math::max(math::abs(x), math::abs(other.x)),
            math::max(math::abs(y), math::abs(other.y)),
            math::max(math::abs(z), math::abs(other.z))
        );
    }

    /// @brief Get a vector containing the absolute values of each component of this vector.
    /// @return A vector with the absolute values of each component of this vector.
    [[nodiscard]] constexpr Vector3<T> getAbsolute() const noexcept
    {
        if !consteval
        {
            if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
            {
                return fromSimd(simd::vectorAbs(toSimd()));
            }
        }
        return Vector3<T>(math::abs(x), math::abs(y), math::abs(z));
    }

    /// @brief Get the length of the vector.
    /// @return The length of the vector.
    [[nodiscard]] constexpr T length() const noexcept
    {
        if !consteval
        {
            if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
            {
                return simd::vectorLength3(toSimd());
            }
        }
        return math::sqrt(lengthSquared());
    }

    /// @brief Get the squared length of the vector.
    /// @return The squared length of the vector.
    [[nodiscard]] constexpr T lengthSquared() const noexcept
    {
        if !consteval
        {
            if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
            {
                return simd::vectorLengthSquared3(toSimd());
            }
        }
        return x * x + y * y + z * z;
    }

    /// @brief Normalize the vector in place if its length is greater than a given tolerance.
    /// @param[in] tolerance The tolerance for the length check to avoid division by zero or very small numbers.
    /// @return True if the vector was successfully normalized, false if the length was too small and the vector was not
    /// modified.
    constexpr bool normalize(const T tolerance = Constants<T>::smallNumber) noexcept
    {
        const T squareSum = lengthSquared();
        if (squareSum > tolerance * tolerance)
        {
            const T scale = math::inverseSqrt(squareSum);
            x *= scale;
            y *= scale;
            z *= scale;
            return true;
        }
        return false;
    }

    /// @brief Get a normalized version of this vector without modifying the original vector unsafely, assuming the
    /// length of the vector is greater than zero.
    /// @return A normalized version of this vector if its length is greater than zero, or an undefined result if the
    /// length is zero (caller must ensure the length is greater than zero).
    [[nodiscard]] constexpr Vector3<T> getUnsafeNormal() const
    {
        const T scale = math::inverseSqrt(lengthSquared());
        return Vector3<T>(x * scale, y * scale, z * scale);
    }

    /// @brief Get a normalized version of this vector, returning a zero vector if the length is less than or equal to a
    /// given tolerance to avoid division by zero or very small numbers.
    /// @param[in] tolerance The tolerance for the length check to determine if the vector is too small to normalize.
    /// @return A normalized version of this vector if its length is greater than the tolerance, or a zero vector if the
    /// length is less than or equal to the tolerance.
    [[nodiscard]] constexpr Vector3<T> getSafeNormal(const T tolerance = Constants<T>::smallNumber) const noexcept
    {
        const T squareSum = lengthSquared();

        if (squareSum == T{ 1 })
        {
            return *this;
        }
        else if (squareSum <= tolerance * tolerance)
        {
            return Vector3<T>::zero();
        }

        const T scale = math::inverseSqrt(squareSum);
        return Vector3<T>(x * scale, y * scale, z * scale);
    }

    /// @brief Get a vector containing the sign of each component of this vector.
    /// @return A vector with the sign of each component of this vector, where each component is -1, 0, or 1 depending
    /// on whether the original component is negative, zero, or positive, respectively.
    [[nodiscard]] constexpr Vector3<T> getSignVector() const noexcept
    {
        return Vector3<T>(math::sign(x), math::sign(y), math::sign(z));
    }

    /// @brief Get the projection of this vector onto the xy-plane by dividing the x and y components by the z component
    /// @return A vector containing the projected x and y components, with the z component set to 1.
    [[nodiscard]] constexpr Vector3<T> getProjection() const noexcept
    {
        const T invZ = T{ 1 } / z;
        return Vector3<T>(x * invZ, y * invZ, T{ 1 });
    }

    /// @brief Get the component-wise reciprocal of this vector, where each component is replaced by its reciprocal.
    /// @return A vector containing the reciprocal of each component of this vector, where each component is 1 divided
    /// by the original component.
    [[nodiscard]] constexpr Vector3<T> getReciprocal() const noexcept
    {
        return Vector3<T>(
            x != T{ 0 } ? T{ 1 } / x : Constants<T>::bigNumber,
            y != T{ 0 } ? T{ 1 } / y : Constants<T>::bigNumber,
            z != T{ 0 } ? T{ 1 } / z : Constants<T>::bigNumber
        );
    }

    /// @brief Project this vector onto another vector.
    /// @param[in] other The vector to project onto.
    /// @return The projected vector.
    [[nodiscard]] constexpr Vector3<T> projectOnTo(const Vector3<T>& other) const noexcept
    {
        return other * ((*this | other) / (other | other));
    }

    /// @brief Project this vector onto a normal vector.
    /// @param[in] normal The normal vector to project onto.
    /// @return The projected vector.
    [[nodiscard]] constexpr Vector3<T> projectOnToNormal(const Vector3<T>& normal) const noexcept
    {
        return normal * (*this | normal);
    }

    /// @brief Mirror this vector by another vector.
    /// @param[in] normal The vector to mirror by.
    /// @return The mirrored vector.
    [[nodiscard]] Vector3<T> mirrorByVector(const Vector3<T>& normal) const noexcept
    {
        return *this - normal * (T{ 2 } * (*this | normal));
    }

public:
    /// @brief Component-wise cross product of two vectors.
    /// @param[in] lhs The first vector to compute the cross product with.
    /// @param[in] rhs The second vector to compute the cross product with.
    /// @return The cross product of the two vectors.
    [[nodiscard]] constexpr static Vector3<T> cross(const Vector3<T>& lhs, const Vector3<T>& rhs) noexcept
    {
        return lhs ^ rhs;
    }

    /// @brief Component-wise dot product of two vectors.
    /// @param[in] lhs The first vector to compute the dot product with.
    /// @param[in] rhs The second vector to compute the dot product with.
    /// @return The dot product of the two vectors.
    [[nodiscard]] constexpr static T dot(const Vector3<T>& lhs, const Vector3<T>& rhs) noexcept
    {
        return lhs | rhs;
    }

    /// @brief Get the component-wise minimum of two vectors.
    /// @param[in] a The first vector to compare.
    /// @param[in] b The second vector to compare.
    /// @return A vector containing the minimum of each component between the two vectors.
    [[nodiscard]] constexpr static inline Vector3<T> min(const Vector3<T>& a, const Vector3<T>& b) noexcept
    {
        return Vector3<T>(math::min(a.x, b.x), math::min(a.y, b.y), math::min(a.z, b.z));
    }

    /// @brief Get the component-wise maximum of two vectors.
    /// @param[in] a The first vector to compare.
    /// @param[in] b The second vector to compare.
    /// @return A vector containing the maximum of each component between the two vectors.
    [[nodiscard]] constexpr static inline Vector3<T> max(const Vector3<T>& a, const Vector3<T>& b) noexcept
    {
        return Vector3<T>(math::max(a.x, b.x), math::max(a.y, b.y), math::max(a.z, b.z));
    }

    /// @brief Get the component-wise minimum of three vectors.
    /// @param[in] a The first vector to compare.
    /// @param[in] b The second vector to compare.
    /// @param[in] c The third vector to compare.
    /// @return A vector containing the minimum of each component between the three vectors.
    [[nodiscard]] constexpr static inline Vector3<T>
        min(const Vector3<T>& a, const Vector3<T>& b, const Vector3<T>& c) noexcept
    {
        return Vector3<T>(math::min(a.x, b.x, c.x), math::min(a.y, b.y, c.y), math::min(a.z, b.z, c.z));
    }

    /// @brief Get the component-wise maximum of three vectors.
    /// @param[in] a The first vector to compare.
    /// @param[in] b The second vector to compare.
    /// @param[in] c The third vector to compare.
    /// @return A vector containing the maximum of each component between the three vectors.
    [[nodiscard]] constexpr static inline Vector3<T>
        max(const Vector3<T>& a, const Vector3<T>& b, const Vector3<T>& c) noexcept
    {
        return Vector3<T>(math::max(a.x, b.x, c.x), math::max(a.y, b.y, c.y), math::max(a.z, b.z, c.z));
    }

    /// @brief Clamp a vector between two other vectors.
    /// @param[in] value The vector to clamp.
    /// @param[in] minVec The minimum vector.
    /// @param[in] maxVec The maximum vector.
    /// @return The clamped vector.
    [[nodiscard]] constexpr static inline Vector3<T>
        clamp(const Vector3<T>& value, const Vector3<T>& minVec, const Vector3<T>& maxVec) noexcept
    {
        if !consteval
        {
            if constexpr (std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
            {
                return fromSimd(simd::vectorClamp(value.toSimd(), minVec.toSimd(), maxVec.toSimd()));
            }
        }
        return Vector3<T>(
            math::clamp(value.x, minVec.x, maxVec.x),
            math::clamp(value.y, minVec.y, maxVec.y),
            math::clamp(value.z, minVec.z, maxVec.z)
        );
    }

    /// @brief Converts this packed 3D vector to a register-resident SIMD 4-lane vector `(x, y, z, w)`.
    /// @param[in] w Optional value for the 4th SIMD lane (defaults to `0`).
    /// @return SIMD vector with `(x, y, z, w)`.
    [[nodiscard]] typename simd::SimdTraits<T>::Vector4 toSimd(const T w = T{ 0 }) const noexcept
        requires(std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
    {
        return simd::vectorSet(x, y, z, w);
    }

    /// @brief Constructs a packed `Vector3<T>` from the `x, y, z` lanes of a SIMD vector.
    /// @param[in] v Source SIMD 4-lane vector.
    /// @return Packed `Vector3<T>` containing `(v.x, v.y, v.z)`.
    [[nodiscard]] static Vector3<T> fromSimd(simd::Arg<typename simd::SimdTraits<T>::Vector4> v) noexcept
        requires(std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>)
    {
        Vector3<T> out{};
        simd::vectorStore3(v, &out.x);
        return out;
    }
};

/// @brief Get the component-wise minimum of two vectors.
/// @param[in] a The first vector to compare.
/// @param[in] b The second vector to compare.
/// @return A vector containing the minimum of each component between the two vectors.
template <concepts::IsFloatingPoint T>
[[nodiscard]] constexpr Vector3<T> min(const Vector3<T>& a, const Vector3<T>& b) noexcept
{
    return Vector3<T>::min(a, b);
}

/// @brief Get the component-wise maximum of two vectors.
/// @param[in] a The first vector to compare.
/// @param[in] b The second vector to compare.
/// @return A vector containing the maximum of each component between the two vectors.
template <concepts::IsFloatingPoint T>
[[nodiscard]] constexpr Vector3<T> max(const Vector3<T>& a, const Vector3<T>& b) noexcept
{
    return Vector3<T>::max(a, b);
}

/// @brief Get the component-wise minimum of three vectors.
/// @param[in] a The first vector to compare.
/// @param[in] b The second vector to compare.
/// @param[in] c The third vector to compare.
/// @return A vector containing the minimum of each component between the three vectors.
template <concepts::IsFloatingPoint T>
[[nodiscard]] constexpr Vector3<T> min(const Vector3<T>& a, const Vector3<T>& b, const Vector3<T>& c) noexcept
{
    return Vector3<T>::min(a, b, c);
}

/// @brief Get the component-wise maximum of three vectors.
/// @param[in] a The first vector to compare.
/// @param[in] b The second vector to compare.
/// @param[in] c The third vector to compare.
/// @return A vector containing the maximum of each component between the three vectors.
template <concepts::IsFloatingPoint T>
[[nodiscard]] constexpr Vector3<T> max(const Vector3<T>& a, const Vector3<T>& b, const Vector3<T>& c) noexcept
{
    return Vector3<T>::max(a, b, c);
}

/// @brief Clamp a vector between two other vectors.
/// @param[in] value The vector to clamp.
/// @param[in] minVec The minimum vector.
/// @param[in] maxVec The maximum vector.
/// @return The clamped vector.
template <concepts::IsFloatingPoint T>
[[nodiscard]] constexpr Vector3<T>
    clamp(const Vector3<T>& value, const Vector3<T>& minVec, const Vector3<T>& maxVec) noexcept
{
    return Vector3<T>::clamp(value, minVec, maxVec);
}

/// @brief Single-precision 3D vector, the renderer-facing default (mirrors `Matrix4x4F`).
/// @note Distinct from the register-resident `gp::simd::Vector4F`; always qualify one or the other.
using Vector3F = Vector3<gp::Float32>;

/// @brief Double-precision 3D vector, for large-world and offline (cooker) computations.
using Vector3D = Vector3<gp::Float64>;

}   // namespace gp::math

/// @brief Component-wise addition of a scalar bias to a vector, with the scalar on the left-hand side of the operator.
/// @param[in] bias The scalar bias to add to each component of the vector.
/// @param[in] vec The vector to add the bias to.
/// @return A vector containing the result of the component-wise addition.
template <gp::concepts::IsFloatingPoint T, gp::concepts::IsArithmetic U>
[[nodiscard]] constexpr gp::math::Vector3<T> operator+(const U bias, const gp::math::Vector3<T>& vec) noexcept
{
    return vec + bias;
}

/// @brief Component-wise multiplication of a vector by a scalar scale factor, with the scalar on the left-hand side of
/// the operator.
/// @param[in] scale The scalar scale factor to multiply each component of the vector by.
/// @param[in] vec The vector to multiply by the scale factor.
/// @return A vector containing the result of the component-wise multiplication.
template <gp::concepts::IsFloatingPoint T, gp::concepts::IsArithmetic U>
[[nodiscard]] constexpr gp::math::Vector3<T> operator*(const U scale, const gp::math::Vector3<T>& vec) noexcept
{
    return vec * scale;
}

// Include the implementation of the Vector3 template
#include "maths/vector/Vector3.inl"
