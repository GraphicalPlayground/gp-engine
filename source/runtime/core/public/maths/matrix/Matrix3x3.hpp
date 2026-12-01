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
#include "maths/simd/matrix/Matrix3x3D.hpp"   // IWYU pragma: keep
#include "maths/simd/matrix/Matrix3x3F.hpp"   // IWYU pragma: keep
#include "maths/vector/Vector3.hpp"
#include <cmath>                              // IWYU pragma: keep
#include <limits>
#include <type_traits>

namespace gp::math
{

/// @brief A row-major 3x3 floating-point matrix with `constexpr` compile-time evaluation and runtime SIMD acceleration.
/// @tparam T Floating-point scalar type (`gp::Float32` or `gp::Float64`).
/// @details Uses standard column-vector multiplication (`M * v`). At runtime (`if !consteval`), `gp::Float32` and
///          `gp::Float64` operations dispatch to `gp::simd::Matrix3x3F` / `Matrix3x3D`.
template <concepts::IsFloatingPoint T>
struct Matrix3x3
{
public:
    T m00{};
    T m01{};
    T m02{};
    T m10{};
    T m11{};
    T m12{};
    T m20{};
    T m21{};
    T m22{};

public:
    /// @brief Default-constructs a zero-initialized 3x3 matrix.
    constexpr Matrix3x3() noexcept = default;

    /// @brief Constructs a diagonal 3x3 matrix.
    /// @param[in] diagonal Value assigned to `m00`, `m11`, and `m22`.
    explicit constexpr Matrix3x3(T diagonal) noexcept;

    /// @brief Constructs a 3x3 matrix from explicit row-major entries.
    /// @param[in] in00 Entry at (0, 0).
    /// @param[in] in01 Entry at (0, 1).
    /// @param[in] in02 Entry at (0, 2).
    /// @param[in] in10 Entry at (1, 0).
    /// @param[in] in11 Entry at (1, 1).
    /// @param[in] in12 Entry at (1, 2).
    /// @param[in] in20 Entry at (2, 0).
    /// @param[in] in21 Entry at (2, 1).
    /// @param[in] in22 Entry at (2, 2).
    constexpr Matrix3x3(T in00, T in01, T in02, T in10, T in11, T in12, T in20, T in21, T in22) noexcept;

    /// @brief Constructs a 3x3 matrix from three row vectors.
    /// @param[in] row0 First row.
    /// @param[in] row1 Second row.
    /// @param[in] row2 Third row.
    constexpr Matrix3x3(const Vector3<T>& row0, const Vector3<T>& row1, const Vector3<T>& row2) noexcept;

    /// @brief Returns the 3x3 zero matrix.
    /// @return Zero-filled `Matrix3x3<T>`.
    [[nodiscard]] static constexpr Matrix3x3<T> zero() noexcept;

    /// @brief Returns the 3x3 identity matrix.
    /// @return Identity `Matrix3x3<T>`.
    [[nodiscard]] static constexpr Matrix3x3<T> identity() noexcept;

    /// @brief Builds a 3x3 matrix from three row vectors.
    /// @param[in] row0 First row.
    /// @param[in] row1 Second row.
    /// @param[in] row2 Third row.
    /// @return Constructed `Matrix3x3<T>`.
    [[nodiscard]] static constexpr Matrix3x3<T>
        fromRows(const Vector3<T>& row0, const Vector3<T>& row1, const Vector3<T>& row2) noexcept;

    /// @brief Builds a 3x3 matrix from three column vectors.
    /// @param[in] col0 First column.
    /// @param[in] col1 Second column.
    /// @param[in] col2 Third column.
    /// @return Constructed `Matrix3x3<T>`.
    [[nodiscard]] static constexpr Matrix3x3<T>
        fromColumns(const Vector3<T>& col0, const Vector3<T>& col1, const Vector3<T>& col2) noexcept;

    /// @brief Builds a 3D scale matrix.
    /// @param[in] sx Scale factor along X.
    /// @param[in] sy Scale factor along Y.
    /// @param[in] sz Scale factor along Z.
    /// @return Scale `Matrix3x3<T>`.
    [[nodiscard]] static constexpr Matrix3x3<T> scale(T sx, T sy, T sz) noexcept;

    /// @brief Builds a 3D scale matrix from a `Vector3<T>`.
    /// @param[in] s Per-axis scale vector `[sx, sy, sz]`.
    /// @return Scale `Matrix3x3<T>`.
    [[nodiscard]] static constexpr Matrix3x3<T> scale(const Vector3<T>& s) noexcept;

    /// @brief Builds a rotation matrix around the +X axis (right-handed, column-vector convention).
    /// @param[in] radians Rotation angle in radians.
    /// @return Rotation `Matrix3x3<T>`.
    [[nodiscard]] static Matrix3x3<T> rotationX(T radians) noexcept;

    /// @brief Builds a rotation matrix around the +Y axis (right-handed, column-vector convention).
    /// @param[in] radians Rotation angle in radians.
    /// @return Rotation `Matrix3x3<T>`.
    [[nodiscard]] static Matrix3x3<T> rotationY(T radians) noexcept;

    /// @brief Builds a rotation matrix around the +Z axis (right-handed, column-vector convention).
    /// @param[in] radians Rotation angle in radians.
    /// @return Rotation `Matrix3x3<T>`.
    [[nodiscard]] static Matrix3x3<T> rotationZ(T radians) noexcept;

    /// @brief Builds a rotation matrix around an arbitrary unit axis (Rodrigues' formula, column-vector convention).
    /// @param[in] unitAxis Normalized rotation axis.
    /// @param[in] radians Rotation angle in radians.
    /// @return Rotation `Matrix3x3<T>`.
    [[nodiscard]] static Matrix3x3<T> rotationAxis(const Vector3<T>& unitAxis, T radians) noexcept;

    /// @brief Builds a rotation matrix from a unit quaternion `[x, y, z, w]` (column-vector convention).
    /// @param[in] x Quaternion imaginary X component.
    /// @param[in] y Quaternion imaginary Y component.
    /// @param[in] z Quaternion imaginary Z component.
    /// @param[in] w Quaternion real W component.
    /// @return Rotation `Matrix3x3<T>`.
    [[nodiscard]] static constexpr Matrix3x3<T> fromQuaternion(T x, T y, T z, T w) noexcept;

    /// @brief Returns a mutable pointer to the first element in contiguous row-major storage.
    /// @return Pointer to `m00`.
    [[nodiscard]] constexpr T* data() noexcept;

    /// @brief Returns a const pointer to the first element in contiguous row-major storage.
    /// @return Const pointer to `m00`.
    [[nodiscard]] constexpr const T* data() const noexcept;

    /// @brief Accesses element `(row, col)` (0-indexed).
    /// @param[in] row Row index in `[0, 2]`.
    /// @param[in] col Column index in `[0, 2]`.
    /// @return Mutable reference to element `(row, col)`.
    [[nodiscard]] constexpr T& operator()(gp::USize row, gp::USize col) noexcept;

    /// @brief Accesses const element `(row, col)` (0-indexed).
    /// @param[in] row Row index in `[0, 2]`.
    /// @param[in] col Column index in `[0, 2]`.
    /// @return Const reference to element `(row, col)`.
    [[nodiscard]] constexpr const T& operator()(gp::USize row, gp::USize col) const noexcept;

    /// @brief Returns row `row` as a `Vector3<T>`.
    /// @param[in] row Row index in `[0, 2]`.
    /// @return Row vector.
    [[nodiscard]] constexpr Vector3<T> getRow(gp::USize row) const noexcept;

    /// @brief Sets row `row` from a `Vector3<T>`.
    /// @param[in] row Row index in `[0, 2]`.
    /// @param[in] v Replacement row values.
    constexpr void setRow(gp::USize row, const Vector3<T>& v) noexcept;

    /// @brief Returns column `col` as a `Vector3<T>`.
    /// @param[in] col Column index in `[0, 2]`.
    /// @return Column vector.
    [[nodiscard]] constexpr Vector3<T> getColumn(gp::USize col) const noexcept;

    /// @brief Sets column `col` from a `Vector3<T>`.
    /// @param[in] col Column index in `[0, 2]`.
    /// @param[in] v Replacement column values.
    constexpr void setColumn(gp::USize col, const Vector3<T>& v) noexcept;

    /// @brief Returns the main diagonal `[m00, m11, m22]`.
    /// @return Diagonal `Vector3<T>`.
    [[nodiscard]] constexpr Vector3<T> diagonal() const noexcept;

    /// @brief Returns the trace `m00 + m11 + m22`.
    /// @return Sum of diagonal elements.
    [[nodiscard]] constexpr T trace() const noexcept;

    /// @brief Extracts the per-axis scale magnitudes (Euclidean lengths of columns 0, 1, 2).
    /// @return 3D scale vector `(||col0||, ||col1||, ||col2||)`.
    [[nodiscard]] Vector3<T> getScale() const noexcept;

    /// @brief Returns a copy with column scale removed (columns normalized to unit length).
    /// @return Scale-free 3x3 basis matrix.
    [[nodiscard]] Matrix3x3<T> removeScale() const noexcept;

    /// @brief Returns the transpose of this matrix.
    /// @return Transposed `Matrix3x3<T>`.
    [[nodiscard]] constexpr Matrix3x3<T> transposed() const noexcept;

    /// @brief Transposes this matrix in place.
    /// @return Reference to `*this`.
    constexpr Matrix3x3<T>& transpose() noexcept;

    /// @brief Computes the determinant of this 3x3 matrix.
    /// @return Scalar determinant.
    [[nodiscard]] constexpr T determinant() const noexcept;

    /// @brief Computes the cofactor matrix (ideal for transforming surface normals under non-uniform scale).
    /// @return Cofactor `Matrix3x3<T>`.
    [[nodiscard]] constexpr Matrix3x3<T> cofactor() const noexcept;

    /// @brief Computes the adjugate matrix (transpose of cofactor).
    /// @return Adjugate `Matrix3x3<T>`.
    [[nodiscard]] constexpr Matrix3x3<T> adjugate() const noexcept;

    /// @brief Returns the inverse, or `fallback` if `|determinant()| <= epsilon`.
    /// @param[in] fallback Matrix returned when singular.
    /// @param[in] epsilon Singularity threshold on `|det|`.
    /// @return Inverted matrix or `fallback`.
    [[nodiscard]] constexpr Matrix3x3<T>
        inversed(const Matrix3x3<T>& fallback = identity(), T epsilon = (std::numeric_limits<T>::min)()) const noexcept;

    /// @brief Attempts to invert this matrix; writes `outInverse` and returns `true` on success.
    /// @param[out] outInverse Receives the inverse when invertible.
    /// @param[in] epsilon Singularity threshold on `|det|`.
    /// @return `true` if invertible, `false` otherwise.
    [[nodiscard]] constexpr bool
        tryInverse(Matrix3x3<T>& outInverse, T epsilon = (std::numeric_limits<T>::min)()) const noexcept;

    /// @brief Transforms a 3D column vector (`M * v`).
    /// @param[in] v Input 3D vector.
    /// @return Transformed `Vector3<T>`.
    [[nodiscard]] constexpr Vector3<T> transformVector(const Vector3<T>& v) const noexcept;

    /// @brief Returns `true` if all entries are within `epsilon` of `other`.
    /// @param[in] other Matrix to compare against.
    /// @param[in] epsilon Per-element tolerance.
    /// @return `true` if nearly equal.
    [[nodiscard]] constexpr bool
        isNearlyEqual(const Matrix3x3<T>& other, T epsilon = Constants<T>::delta) const noexcept;

    /// @brief Returns `true` if this matrix is within `epsilon` of `identity()`.
    /// @param[in] epsilon Per-element tolerance.
    /// @return `true` if nearly identity.
    [[nodiscard]] constexpr bool isIdentity(T epsilon = Constants<T>::delta) const noexcept;

    /// @brief Returns `true` if all entries are finite.
    /// @return `true` if finite.
    [[nodiscard]] bool isFinite() const noexcept;

    /// @brief Converts this matrix to its `gp::simd::Matrix3x3F/D` representation.
    /// @return SIMD register-backed 3x3 matrix.
    [[nodiscard]] typename simd::SimdTraits<T>::Matrix3x3 toSimd() const noexcept
        requires(std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>);

    /// @brief Constructs a `Matrix3x3<T>` from a `gp::simd::Matrix3x3F/D`.
    /// @param[in] m Source SIMD 3x3 matrix.
    /// @return Packed `Matrix3x3<T>`.
    [[nodiscard]] static Matrix3x3<T> fromSimd(const typename simd::SimdTraits<T>::Matrix3x3& m) noexcept
        requires(std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>);

    /// @brief Unary plus operator.
    /// @return Copy of `*this`.
    [[nodiscard]] constexpr Matrix3x3<T> operator+() const noexcept;

    /// @brief Unary negation operator.
    /// @return Component-wise negated matrix.
    [[nodiscard]] constexpr Matrix3x3<T> operator-() const noexcept;

    /// @brief Component-wise addition assignment.
    /// @param[in] rhs Matrix to add.
    /// @return Reference to `*this`.
    constexpr Matrix3x3<T>& operator+=(const Matrix3x3<T>& rhs) noexcept;

    /// @brief Component-wise subtraction assignment.
    /// @param[in] rhs Matrix to subtract.
    /// @return Reference to `*this`.
    constexpr Matrix3x3<T>& operator-=(const Matrix3x3<T>& rhs) noexcept;

    /// @brief Matrix multiplication assignment (`*this = *this * rhs`).
    /// @param[in] rhs Right-hand matrix operand.
    /// @return Reference to `*this`.
    constexpr Matrix3x3<T>& operator*=(const Matrix3x3<T>& rhs) noexcept;

    /// @brief Scalar multiplication assignment.
    /// @param[in] scalar Scalar multiplier.
    /// @return Reference to `*this`.
    constexpr Matrix3x3<T>& operator*=(T scalar) noexcept;

    /// @brief Scalar division assignment.
    /// @param[in] scalar Non-zero scalar divisor.
    /// @return Reference to `*this`.
    constexpr Matrix3x3<T>& operator/=(T scalar) noexcept;

    /// @brief Exact component-wise equality comparison.
    /// @param[in] rhs Matrix to compare against.
    /// @return `true` if all entries are exactly equal.
    [[nodiscard]] constexpr bool operator==(const Matrix3x3<T>& rhs) const noexcept = default;
};

/// @brief Component-wise matrix addition.
/// @tparam T Floating-point scalar type.
/// @param[in] lhs Left operand.
/// @param[in] rhs Right operand.
/// @return Sum `lhs + rhs`.
template <concepts::IsFloatingPoint T>
[[nodiscard]] constexpr Matrix3x3<T> operator+(const Matrix3x3<T>& lhs, const Matrix3x3<T>& rhs) noexcept;

/// @brief Component-wise matrix subtraction.
/// @tparam T Floating-point scalar type.
/// @param[in] lhs Left operand.
/// @param[in] rhs Right operand.
/// @return Difference `lhs - rhs`.
template <concepts::IsFloatingPoint T>
[[nodiscard]] constexpr Matrix3x3<T> operator-(const Matrix3x3<T>& lhs, const Matrix3x3<T>& rhs) noexcept;

/// @brief Matrix-matrix product `lhs * rhs`.
/// @tparam T Floating-point scalar type.
/// @param[in] lhs Left matrix.
/// @param[in] rhs Right matrix.
/// @return Product matrix.
template <concepts::IsFloatingPoint T>
[[nodiscard]] constexpr Matrix3x3<T> operator*(const Matrix3x3<T>& lhs, const Matrix3x3<T>& rhs) noexcept;

/// @brief Multiplies a matrix by a scalar (`lhs * scalar`).
/// @tparam T Floating-point scalar type.
/// @param[in] lhs Source matrix.
/// @param[in] scalar Scalar multiplier.
/// @return Scaled matrix.
template <concepts::IsFloatingPoint T>
[[nodiscard]] constexpr Matrix3x3<T> operator*(const Matrix3x3<T>& lhs, T scalar) noexcept;

/// @brief Multiplies a scalar by a matrix (`scalar * rhs`).
/// @tparam T Floating-point scalar type.
/// @param[in] scalar Scalar multiplier.
/// @param[in] rhs Source matrix.
/// @return Scaled matrix.
template <concepts::IsFloatingPoint T>
[[nodiscard]] constexpr Matrix3x3<T> operator*(T scalar, const Matrix3x3<T>& rhs) noexcept;

/// @brief Divides a matrix by a scalar (`lhs / scalar`).
/// @tparam T Floating-point scalar type.
/// @param[in] lhs Source matrix.
/// @param[in] scalar Non-zero scalar divisor.
/// @return Scaled matrix.
template <concepts::IsFloatingPoint T>
[[nodiscard]] constexpr Matrix3x3<T> operator/(const Matrix3x3<T>& lhs, T scalar) noexcept;

/// @brief Transforms a 3D column vector by a 3x3 matrix (`lhs * rhs`).
/// @tparam T Floating-point scalar type.
/// @param[in] lhs Transformation matrix.
/// @param[in] rhs Input 3D vector.
/// @return Transformed `Vector3<T>`.
template <concepts::IsFloatingPoint T>
[[nodiscard]] constexpr Vector3<T> operator*(const Matrix3x3<T>& lhs, const Vector3<T>& rhs) noexcept;

using Matrix3x3F = Matrix3x3<gp::Float32>;
using Matrix3x3D = Matrix3x3<gp::Float64>;

static_assert(sizeof(Matrix3x3F) == 9 * sizeof(gp::Float32), "Matrix3x3F must be tightly packed.");
static_assert(sizeof(Matrix3x3D) == 9 * sizeof(gp::Float64), "Matrix3x3D must be tightly packed.");

}   // namespace gp::math

#include "maths/matrix/Matrix3x3.inl"
