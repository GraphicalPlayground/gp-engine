// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "concepts/Concepts.hpp"
#include "CoreMinimal.hpp"
#include "maths/base/Constants.hpp"
#include "maths/base/Scalar.hpp"              // IWYU pragma: keep
#include "maths/base/Thresholds.hpp"          // IWYU pragma: keep
#include "maths/MathForward.hpp"
#include "maths/simd/matrix/Matrix2x2D.hpp"   // IWYU pragma: keep
#include "maths/simd/matrix/Matrix2x2F.hpp"   // IWYU pragma: keep
#include "maths/vector/Vector2.hpp"
#include <cmath>                              // IWYU pragma: keep
#include <limits>
#include <type_traits>

namespace gp::math
{

/// @brief A row-major 2x2 floating-point matrix with `constexpr` compile-time evaluation and runtime SIMD acceleration.
/// @tparam T Floating-point scalar type (`gp::Float32` or `gp::Float64`).
/// @details Uses standard column-vector multiplication (`M * v`). At runtime (`if !consteval`), `gp::Float32` and
///          `gp::Float64` operations dispatch to `gp::simd::Matrix2x2F` / `Matrix2x2D`.
template <concepts::IsFloatingPoint T>
struct Matrix2x2
{
public:
    T m00{};
    T m01{};
    T m10{};
    T m11{};

public:
    /// @brief Default-constructs a zero-initialized 2x2 matrix.
    constexpr Matrix2x2() noexcept = default;

    /// @brief Constructs a diagonal 2x2 matrix with `diagonal` on the main diagonal.
    /// @param[in] diagonal Value assigned to `m00` and `m11`.
    explicit constexpr Matrix2x2(T diagonal) noexcept;

    /// @brief Constructs a 2x2 matrix from explicit row-major entries.
    /// @param[in] in00 Entry at row 0, column 0.
    /// @param[in] in01 Entry at row 0, column 1.
    /// @param[in] in10 Entry at row 1, column 0.
    /// @param[in] in11 Entry at row 1, column 1.
    constexpr Matrix2x2(T in00, T in01, T in10, T in11) noexcept;

    /// @brief Constructs a 2x2 matrix from two row vectors.
    /// @param[in] row0 First row `[m00, m01]`.
    /// @param[in] row1 Second row `[m10, m11]`.
    constexpr Matrix2x2(const Vector2<T>& row0, const Vector2<T>& row1) noexcept;

    /// @brief Returns the 2x2 zero matrix.
    /// @return Zero-filled `Matrix2x2<T>`.
    [[nodiscard]] static constexpr Matrix2x2<T> zero() noexcept;

    /// @brief Returns the 2x2 identity matrix.
    /// @return Identity `Matrix2x2<T>`.
    [[nodiscard]] static constexpr Matrix2x2<T> identity() noexcept;

    /// @brief Builds a 2x2 matrix from two row vectors.
    /// @param[in] row0 First row.
    /// @param[in] row1 Second row.
    /// @return Constructed `Matrix2x2<T>`.
    [[nodiscard]] static constexpr Matrix2x2<T> fromRows(const Vector2<T>& row0, const Vector2<T>& row1) noexcept;

    /// @brief Builds a 2x2 matrix from two column vectors.
    /// @param[in] col0 First column.
    /// @param[in] col1 Second column.
    /// @return Constructed `Matrix2x2<T>`.
    [[nodiscard]] static constexpr Matrix2x2<T> fromColumns(const Vector2<T>& col0, const Vector2<T>& col1) noexcept;

    /// @brief Builds a 2D counter-clockwise rotation matrix (column-vector convention).
    /// @param[in] radians Rotation angle in radians.
    /// @return Rotation `Matrix2x2<T>`.
    [[nodiscard]] static Matrix2x2<T> rotation(T radians) noexcept;

    /// @brief Builds a 2D scale matrix from explicit axis factors.
    /// @param[in] sx Scale factor along X.
    /// @param[in] sy Scale factor along Y.
    /// @return Scale `Matrix2x2<T>`.
    [[nodiscard]] static constexpr Matrix2x2<T> scale(T sx, T sy) noexcept;

    /// @brief Builds a 2D scale matrix from a `Vector2<T>`.
    /// @param[in] s Per-axis scale vector `[sx, sy]`.
    /// @return Scale `Matrix2x2<T>`.
    [[nodiscard]] static constexpr Matrix2x2<T> scale(const Vector2<T>& s) noexcept;

    /// @brief Builds a 2D shear matrix `[[1, shx], [shy, 1]]`.
    /// @param[in] shx Horizontal shear factor.
    /// @param[in] shy Vertical shear factor.
    /// @return Shear `Matrix2x2<T>`.
    [[nodiscard]] static constexpr Matrix2x2<T> shear(T shx, T shy) noexcept;

    /// @brief Returns a mutable pointer to the first element in contiguous row-major storage.
    /// @return Pointer to `m00`.
    [[nodiscard]] constexpr T* data() noexcept;

    /// @brief Returns a const pointer to the first element in contiguous row-major storage.
    /// @return Const pointer to `m00`.
    [[nodiscard]] constexpr const T* data() const noexcept;

    /// @brief Accesses element `(row, col)` (0-indexed).
    /// @param[in] row Row index in `[0, 1]`.
    /// @param[in] col Column index in `[0, 1]`.
    /// @return Mutable reference to element `(row, col)`.
    [[nodiscard]] constexpr T& operator()(gp::USize row, gp::USize col) noexcept;

    /// @brief Accesses const element `(row, col)` (0-indexed).
    /// @param[in] row Row index in `[0, 1]`.
    /// @param[in] col Column index in `[0, 1]`.
    /// @return Const reference to element `(row, col)`.
    [[nodiscard]] constexpr const T& operator()(gp::USize row, gp::USize col) const noexcept;

    /// @brief Returns row `row` as a `Vector2<T>`.
    /// @param[in] row Row index in `[0, 1]`.
    /// @return Row vector.
    [[nodiscard]] constexpr Vector2<T> getRow(gp::USize row) const noexcept;

    /// @brief Sets row `row` from a `Vector2<T>`.
    /// @param[in] row Row index in `[0, 1]`.
    /// @param[in] v Replacement row values.
    constexpr void setRow(gp::USize row, const Vector2<T>& v) noexcept;

    /// @brief Returns column `col` as a `Vector2<T>`.
    /// @param[in] col Column index in `[0, 1]`.
    /// @return Column vector.
    [[nodiscard]] constexpr Vector2<T> getColumn(gp::USize col) const noexcept;

    /// @brief Sets column `col` from a `Vector2<T>`.
    /// @param[in] col Column index in `[0, 1]`.
    /// @param[in] v Replacement column values.
    constexpr void setColumn(gp::USize col, const Vector2<T>& v) noexcept;

    /// @brief Returns the main diagonal `[m00, m11]`.
    /// @return Diagonal `Vector2<T>`.
    [[nodiscard]] constexpr Vector2<T> diagonal() const noexcept;

    /// @brief Returns the trace `m00 + m11`.
    /// @return Sum of diagonal elements.
    [[nodiscard]] constexpr T trace() const noexcept;

    /// @brief Returns the transpose of this matrix.
    /// @return Transposed `Matrix2x2<T>`.
    [[nodiscard]] constexpr Matrix2x2<T> transposed() const noexcept;

    /// @brief Transposes this matrix in place.
    /// @return Reference to `*this`.
    constexpr Matrix2x2<T>& transpose() noexcept;

    /// @brief Computes the determinant `m00 * m11 - m01 * m10`.
    /// @return Scalar determinant.
    [[nodiscard]] constexpr T determinant() const noexcept;

    /// @brief Computes the adjugate matrix `[[m11, -m01], [-m10, m00]]`.
    /// @return Adjugate `Matrix2x2<T>`.
    [[nodiscard]] constexpr Matrix2x2<T> adjugate() const noexcept;

    /// @brief Returns the inverse, or `fallback` if `|determinant()| <= epsilon`.
    /// @param[in] fallback Matrix returned when singular.
    /// @param[in] epsilon Singularity threshold on `|det|`.
    /// @return Inverted matrix or `fallback`.
    [[nodiscard]] constexpr Matrix2x2<T>
        inversed(const Matrix2x2<T>& fallback = identity(), T epsilon = (std::numeric_limits<T>::min)()) const noexcept;

    /// @brief Attempts to invert this matrix; writes `outInverse` and returns `true` on success.
    /// @param[out] outInverse Receives the inverse when invertible.
    /// @param[in] epsilon Singularity threshold on `|det|`.
    /// @return `true` if invertible, `false` otherwise.
    [[nodiscard]] constexpr bool
        tryInverse(Matrix2x2<T>& outInverse, T epsilon = (std::numeric_limits<T>::min)()) const noexcept;

    /// @brief Transforms a 2D column vector (`M * v`).
    /// @param[in] v Input 2D vector.
    /// @return Transformed `Vector2<T>`.
    [[nodiscard]] constexpr Vector2<T> transformVector(const Vector2<T>& v) const noexcept;

    /// @brief Returns `true` if all entries are within `epsilon` of `other`.
    /// @param[in] other Matrix to compare against.
    /// @param[in] epsilon Per-element tolerance.
    /// @return `true` if nearly equal.
    [[nodiscard]] constexpr bool
        isNearlyEqual(const Matrix2x2<T>& other, T epsilon = Constants<T>::delta) const noexcept;

    /// @brief Returns `true` if this matrix is within `epsilon` of `identity()`.
    /// @param[in] epsilon Per-element tolerance.
    /// @return `true` if nearly identity.
    [[nodiscard]] constexpr bool isIdentity(T epsilon = Constants<T>::delta) const noexcept;

    /// @brief Returns `true` if all entries are finite (no NaN/Inf).
    /// @return `true` if finite.
    [[nodiscard]] bool isFinite() const noexcept;

    /// @brief Converts this matrix to its `gp::simd::Matrix2x2F/D` representation.
    /// @return SIMD register-backed 2x2 matrix.
    [[nodiscard]] typename simd::SimdTraits<T>::Matrix2x2 toSimd() const noexcept
        requires(std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>);

    /// @brief Constructs a `Matrix2x2<T>` from a `gp::simd::Matrix2x2F/D`.
    /// @param[in] m Source SIMD 2x2 matrix.
    /// @return Packed `Matrix2x2<T>`.
    [[nodiscard]] static Matrix2x2<T> fromSimd(const typename simd::SimdTraits<T>::Matrix2x2& m) noexcept
        requires(std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>);

    /// @brief Unary plus operator.
    /// @return Copy of `*this`.
    [[nodiscard]] constexpr Matrix2x2<T> operator+() const noexcept;

    /// @brief Unary negation operator.
    /// @return Component-wise negated matrix.
    [[nodiscard]] constexpr Matrix2x2<T> operator-() const noexcept;

    /// @brief Component-wise addition assignment.
    /// @param[in] rhs Matrix to add.
    /// @return Reference to `*this`.
    constexpr Matrix2x2<T>& operator+=(const Matrix2x2<T>& rhs) noexcept;

    /// @brief Component-wise subtraction assignment.
    /// @param[in] rhs Matrix to subtract.
    /// @return Reference to `*this`.
    constexpr Matrix2x2<T>& operator-=(const Matrix2x2<T>& rhs) noexcept;

    /// @brief Matrix multiplication assignment (`*this = *this * rhs`).
    /// @param[in] rhs Right-hand matrix operand.
    /// @return Reference to `*this`.
    constexpr Matrix2x2<T>& operator*=(const Matrix2x2<T>& rhs) noexcept;

    /// @brief Scalar multiplication assignment.
    /// @param[in] scalar Scalar multiplier.
    /// @return Reference to `*this`.
    constexpr Matrix2x2<T>& operator*=(T scalar) noexcept;

    /// @brief Scalar division assignment.
    /// @param[in] scalar Non-zero scalar divisor.
    /// @return Reference to `*this`.
    constexpr Matrix2x2<T>& operator/=(T scalar) noexcept;

    /// @brief Exact component-wise equality comparison.
    /// @param[in] rhs Matrix to compare against.
    /// @return `true` if all entries are exactly equal.
    [[nodiscard]] constexpr bool operator==(const Matrix2x2<T>& rhs) const noexcept = default;
};

/// @brief Component-wise matrix addition.
/// @tparam T Floating-point scalar type.
/// @param[in] lhs Left operand.
/// @param[in] rhs Right operand.
/// @return Sum `lhs + rhs`.
template <concepts::IsFloatingPoint T>
[[nodiscard]] constexpr Matrix2x2<T> operator+(const Matrix2x2<T>& lhs, const Matrix2x2<T>& rhs) noexcept;

/// @brief Component-wise matrix subtraction.
/// @tparam T Floating-point scalar type.
/// @param[in] lhs Left operand.
/// @param[in] rhs Right operand.
/// @return Difference `lhs - rhs`.
template <concepts::IsFloatingPoint T>
[[nodiscard]] constexpr Matrix2x2<T> operator-(const Matrix2x2<T>& lhs, const Matrix2x2<T>& rhs) noexcept;

/// @brief Matrix-matrix product `lhs * rhs`.
/// @tparam T Floating-point scalar type.
/// @param[in] lhs Left matrix.
/// @param[in] rhs Right matrix.
/// @return Product matrix.
template <concepts::IsFloatingPoint T>
[[nodiscard]] constexpr Matrix2x2<T> operator*(const Matrix2x2<T>& lhs, const Matrix2x2<T>& rhs) noexcept;

/// @brief Multiplies a matrix by a scalar (`lhs * scalar`).
/// @tparam T Floating-point scalar type.
/// @param[in] lhs Source matrix.
/// @param[in] scalar Scalar multiplier.
/// @return Scaled matrix.
template <concepts::IsFloatingPoint T>
[[nodiscard]] constexpr Matrix2x2<T> operator*(const Matrix2x2<T>& lhs, T scalar) noexcept;

/// @brief Multiplies a scalar by a matrix (`scalar * rhs`).
/// @tparam T Floating-point scalar type.
/// @param[in] scalar Scalar multiplier.
/// @param[in] rhs Source matrix.
/// @return Scaled matrix.
template <concepts::IsFloatingPoint T>
[[nodiscard]] constexpr Matrix2x2<T> operator*(T scalar, const Matrix2x2<T>& rhs) noexcept;

/// @brief Divides a matrix by a scalar (`lhs / scalar`).
/// @tparam T Floating-point scalar type.
/// @param[in] lhs Source matrix.
/// @param[in] scalar Non-zero scalar divisor.
/// @return Scaled matrix.
template <concepts::IsFloatingPoint T>
[[nodiscard]] constexpr Matrix2x2<T> operator/(const Matrix2x2<T>& lhs, T scalar) noexcept;

/// @brief Transforms a 2D column vector by a 2x2 matrix (`lhs * rhs`).
/// @tparam T Floating-point scalar type.
/// @param[in] lhs Transformation matrix.
/// @param[in] rhs Input 2D vector.
/// @return Transformed `Vector2<T>`.
template <concepts::IsFloatingPoint T>
[[nodiscard]] constexpr Vector2<T> operator*(const Matrix2x2<T>& lhs, const Vector2<T>& rhs) noexcept;

using Matrix2x2F = Matrix2x2<gp::Float32>;
using Matrix2x2D = Matrix2x2<gp::Float64>;

static_assert(sizeof(Matrix2x2F) == 4 * sizeof(gp::Float32), "Matrix2x2F must be tightly packed.");
static_assert(sizeof(Matrix2x2D) == 4 * sizeof(gp::Float64), "Matrix2x2D must be tightly packed.");

}   // namespace gp::math

#include "maths/matrix/Matrix2x2.inl"
