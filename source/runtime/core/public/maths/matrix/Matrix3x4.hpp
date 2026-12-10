// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "concepts/Concepts.hpp"
#include "CoreMinimal.hpp"
#include "maths/base/Constants.hpp"
#include "maths/base/Scalar.hpp"       // IWYU pragma: keep
#include "maths/base/Thresholds.hpp"   // IWYU pragma: keep
#include "maths/MathForward.hpp"
#include "maths/matrix/Matrix3x3.hpp"
#include "maths/simd/matrix/Matrix3x4D.hpp"   // IWYU pragma: keep
#include "maths/simd/matrix/Matrix3x4F.hpp"   // IWYU pragma: keep
#include "maths/vector/Vector3.hpp"
#include "maths/vector/Vector4.hpp"
#include "templates/NumericLimits.hpp"
#include <cmath>   // IWYU pragma: keep
#include <type_traits>

namespace gp::math
{

/// @brief A compact row-major 3x4 affine transform matrix (implicit 4th row `[0, 0, 0, 1]`).
/// @tparam T Floating-point scalar type (`gp::Float32` or `gp::Float64`).
/// @details Ideal for GPU skinning palettes and instance buffers (3 `float4` rows). Translation lives in
///          column 3 (`m03, m13, m23`). Uses standard column-vector multiplication (`M * v`).
template <concepts::IsFloatingPoint T>
struct Matrix3x4
{
public:
    T m00{};
    T m01{};
    T m02{};
    T m03{};
    T m10{};
    T m11{};
    T m12{};
    T m13{};
    T m20{};
    T m21{};
    T m22{};
    T m23{};

public:
    /// @brief Default-constructs a zero-initialized 3x4 matrix.
    constexpr Matrix3x4() noexcept = default;

    /// @brief Constructs a 3x4 matrix from explicit row-major entries.
    /// @param[in] in00 Entry at row 0, column 0.
    /// @param[in] in01 Entry at row 0, column 1.
    /// @param[in] in02 Entry at row 0, column 2.
    /// @param[in] in03 Entry at row 0, column 3 (translation X).
    /// @param[in] in10 Entry at row 1, column 0.
    /// @param[in] in11 Entry at row 1, column 1.
    /// @param[in] in12 Entry at row 1, column 2.
    /// @param[in] in13 Entry at row 1, column 3 (translation Y).
    /// @param[in] in20 Entry at row 2, column 0.
    /// @param[in] in21 Entry at row 2, column 1.
    /// @param[in] in22 Entry at row 2, column 2.
    /// @param[in] in23 Entry at row 2, column 3 (translation Z).
    constexpr Matrix3x4(
        T in00, T in01, T in02, T in03, T in10, T in11, T in12, T in13, T in20, T in21, T in22, T in23
    ) noexcept;

    /// @brief Constructs a 3x4 matrix from three 4D row vectors.
    /// @param[in] row0 First row `[m00, m01, m02, m03]`.
    /// @param[in] row1 Second row `[m10, m11, m12, m13]`.
    /// @param[in] row2 Third row `[m20, m21, m22, m23]`.
    constexpr Matrix3x4(const Vector4<T>& row0, const Vector4<T>& row1, const Vector4<T>& row2) noexcept;

    /// @brief Constructs a 3x4 affine matrix from a 3x3 linear block and 3D translation.
    /// @param[in] linear Upper-left 3x3 rotation/scale/shear block.
    /// @param[in] translation 3D translation stored in column 3.
    constexpr Matrix3x4(const Matrix3x3<T>& linear, const Vector3<T>& translation = Vector3<T>::zero()) noexcept;

    /// @brief Returns the 3x4 zero matrix.
    /// @return A 3x4 matrix with all entries set to zero.
    [[nodiscard]] static constexpr Matrix3x4<T> zero() noexcept;

    /// @brief Returns the 3x4 affine identity matrix.
    /// @return The 3x4 identity matrix (`[I | 0]`).
    [[nodiscard]] static constexpr Matrix3x4<T> identity() noexcept;

    /// @brief Builds a pure translation 3x4 matrix.
    /// @param[in] t Translation offset vector.
    /// @return Translation matrix with identity linear block and column 3 set to `t`.
    [[nodiscard]] static constexpr Matrix3x4<T> translation(const Vector3<T>& t) noexcept;

    /// @brief Builds a pure translation 3x4 matrix.
    /// @param[in] tx Translation along X.
    /// @param[in] ty Translation along Y.
    /// @param[in] tz Translation along Z.
    /// @return Translation matrix `[I | (tx, ty, tz)^T]`.
    [[nodiscard]] static constexpr Matrix3x4<T> translation(T tx, T ty, T tz) noexcept;

    /// @brief Builds a pure scale 3x4 matrix.
    /// @param[in] s Per-axis scale factors `(sx, sy, sz)`.
    /// @return Scale matrix with zero translation.
    [[nodiscard]] static constexpr Matrix3x4<T> scale(const Vector3<T>& s) noexcept;

    /// @brief Builds a pure scale 3x4 matrix.
    /// @param[in] sx Scale factor along X.
    /// @param[in] sy Scale factor along Y.
    /// @param[in] sz Scale factor along Z.
    /// @return Scale matrix with zero translation.
    [[nodiscard]] static constexpr Matrix3x4<T> scale(T sx, T sy, T sz) noexcept;

    /// @brief Builds a rotation 3x4 matrix around +X.
    /// @param[in] radians Rotation angle in radians.
    /// @return Affine rotation matrix about the X axis.
    [[nodiscard]] static Matrix3x4<T> rotationX(T radians) noexcept;

    /// @brief Builds a rotation 3x4 matrix around +Y.
    /// @param[in] radians Rotation angle in radians.
    /// @return Affine rotation matrix about the Y axis.
    [[nodiscard]] static Matrix3x4<T> rotationY(T radians) noexcept;

    /// @brief Builds a rotation 3x4 matrix around +Z.
    /// @param[in] radians Rotation angle in radians.
    /// @return Affine rotation matrix about the Z axis.
    [[nodiscard]] static Matrix3x4<T> rotationZ(T radians) noexcept;

    /// @brief Builds a rotation 3x4 matrix around an arbitrary unit axis.
    /// @param[in] unitAxis Normalized rotation axis.
    /// @param[in] radians Rotation angle in radians.
    /// @return Affine rotation matrix about `unitAxis`.
    [[nodiscard]] static Matrix3x4<T> rotationAxis(const Vector3<T>& unitAxis, T radians) noexcept;

    /// @brief Builds a TRS affine matrix (`T * R * S`) from translation, unit rotation axis/angle, and scale.
    /// @param[in] trans Translation vector.
    /// @param[in] rotAxis Normalized rotation axis.
    /// @param[in] rotRadians Rotation angle in radians.
    /// @param[in] scaleVec Per-axis scale vector.
    /// @return Composed TRS 3x4 affine matrix.
    [[nodiscard]] static Matrix3x4<T>
        trs(const Vector3<T>& trans, const Vector3<T>& rotAxis, T rotRadians, const Vector3<T>& scaleVec) noexcept;

    /// @brief Returns a pointer to the first element in contiguous row-major storage.
    /// @return Mutable pointer to `m00`.
    [[nodiscard]] constexpr T* data() noexcept;

    /// @brief Returns a const pointer to the first element in contiguous row-major storage.
    /// @return Const pointer to `m00`.
    [[nodiscard]] constexpr const T* data() const noexcept;

    /// @brief Accesses element `(row, col)`.
    /// @param[in] row Zero-based row index (`0 <= row < 3`).
    /// @param[in] col Zero-based column index (`0 <= col < 4`).
    /// @return Mutable reference to the entry at `(row, col)`.
    [[nodiscard]] constexpr T& operator()(gp::USize row, gp::USize col) noexcept;

    /// @brief Accesses const element `(row, col)`.
    /// @param[in] row Zero-based row index (`0 <= row < 3`).
    /// @param[in] col Zero-based column index (`0 <= col < 4`).
    /// @return Const reference to the entry at `(row, col)`.
    [[nodiscard]] constexpr const T& operator()(gp::USize row, gp::USize col) const noexcept;

    /// @brief Returns row `row` as a `Vector4<T>`.
    /// @param[in] row Zero-based row index (`0 <= row < 3`).
    /// @return Copy of the requested row.
    [[nodiscard]] constexpr Vector4<T> getRow(gp::USize row) const noexcept;

    /// @brief Sets row `row` from a `Vector4<T>`.
    /// @param[in] row Zero-based row index (`0 <= row < 3`).
    /// @param[in] v New values for the row.
    constexpr void setRow(gp::USize row, const Vector4<T>& v) noexcept;

    /// @brief Returns column `col` as a `Vector3<T>`.
    /// @param[in] col Zero-based column index (`0 <= col < 4`).
    /// @return Copy of the requested column.
    [[nodiscard]] constexpr Vector3<T> getColumn(gp::USize col) const noexcept;

    /// @brief Sets column `col` from a `Vector3<T>`.
    /// @param[in] col Zero-based column index (`0 <= col < 4`).
    /// @param[in] v New values for the column.
    constexpr void setColumn(gp::USize col, const Vector3<T>& v) noexcept;

    /// @brief Extracts the upper-left 3x3 linear block.
    /// @return The 3x3 linear sub-matrix.
    [[nodiscard]] constexpr Matrix3x3<T> toMatrix3x3() const noexcept;

    /// @brief Extracts the translation vector `[m03, m13, m23]`.
    /// @return Translation column vector.
    [[nodiscard]] constexpr Vector3<T> getTranslation() const noexcept;

    /// @brief Sets the translation column `[m03, m13, m23]`.
    /// @param[in] t New translation vector.
    constexpr void setTranslation(const Vector3<T>& t) noexcept;

    /// @brief Extracts the per-axis scale magnitudes (Euclidean lengths of columns 0, 1, 2).
    /// @return 3D scale vector `(||col0||, ||col1||, ||col2||)`.
    [[nodiscard]] Vector3<T> getScale() const noexcept;

    /// @brief Fast inverse assuming an orthonormal upper-left 3x3 rotation block (rigid transform, zero divisions).
    /// @return Rigid inverse `[R^T | -R^T * t]`.
    [[nodiscard]] constexpr Matrix3x4<T> inversedRigid() const noexcept;

    /// @brief Computes the determinant of the upper-left 3x3 linear block.
    /// @return Scalar determinant of the linear block.
    [[nodiscard]] constexpr T determinant() const noexcept;

    /// @brief Returns the affine inverse, or `fallback` if `|determinant()| <= epsilon`.
    /// @param[in] fallback Matrix returned when this matrix is singular.
    /// @param[in] epsilon Minimum absolute determinant considered invertible.
    /// @return Affine inverse matrix, or `fallback` if singular.
    [[nodiscard]] constexpr Matrix3x4<T>
        inversed(const Matrix3x4<T>& fallback = identity(), T epsilon = (gp::NumericLimits<T>::min)()) const noexcept;

    /// @brief Attempts to compute the affine inverse; writes `outInverse` and returns `true` on success.
    /// @param[out] outInverse Receives the affine inverse when invertible; unmodified on failure.
    /// @param[in] epsilon Minimum absolute determinant considered invertible.
    /// @return `true` if inversion succeeded, `false` if singular.
    [[nodiscard]] constexpr bool
        tryInverse(Matrix3x4<T>& outInverse, T epsilon = (gp::NumericLimits<T>::min)()) const noexcept;

    /// @brief Transforms a 3D point (implicit `w = 1`, includes translation).
    /// @param[in] point 3D point to transform.
    /// @return Transformed 3D point.
    [[nodiscard]] constexpr Vector3<T> transformPoint(const Vector3<T>& point) const noexcept;

    /// @brief Transforms a 3D direction vector (implicit `w = 0`, ignores translation).
    /// @param[in] dir 3D direction vector to transform.
    /// @return Transformed 3D direction vector.
    [[nodiscard]] constexpr Vector3<T> transformDirection(const Vector3<T>& dir) const noexcept;

    /// @brief Returns `true` if all 12 entries are within `epsilon` of `other`.
    /// @param[in] other Matrix to compare against.
    /// @param[in] epsilon Maximum allowed absolute difference per entry.
    /// @return `true` if every entry is within `epsilon`.
    [[nodiscard]] constexpr bool
        isNearlyEqual(const Matrix3x4<T>& other, T epsilon = Constants<T>::delta) const noexcept;

    /// @brief Returns `true` if this matrix is within `epsilon` of `identity()`.
    /// @param[in] epsilon Maximum allowed absolute difference per entry.
    /// @return `true` if nearly equal to the affine identity matrix.
    [[nodiscard]] constexpr bool isIdentity(T epsilon = Constants<T>::delta) const noexcept;

    /// @brief Returns `true` if all 12 entries are finite.
    /// @return `true` if no entry is NaN or infinite.
    [[nodiscard]] bool isFinite() const noexcept;

    /// @brief Converts this column-vector 3x4 matrix to RTM's row-vector `gp::simd::Matrix3x4F/D` (transposed).
    /// @return Register-resident SIMD 3x4 matrix representation.
    [[nodiscard]] typename simd::SimdTraits<T>::Matrix3x4 toSimd() const noexcept
        requires(std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>);

    /// @brief Constructs a column-vector `Matrix3x4<T>` from RTM's row-vector `gp::simd::Matrix3x4F/D`.
    /// @param[in] m SIMD 3x4 matrix to convert.
    /// @return Packed row-major `Matrix3x4<T>`.
    [[nodiscard]] static Matrix3x4<T> fromSimd(const typename simd::SimdTraits<T>::Matrix3x4& m) noexcept
        requires(std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>);

    /// @brief Unary plus operator.
    /// @return Copy of this matrix.
    [[nodiscard]] constexpr Matrix3x4<T> operator+() const noexcept;

    /// @brief Unary negation operator.
    /// @return Component-wise negated matrix.
    [[nodiscard]] constexpr Matrix3x4<T> operator-() const noexcept;

    /// @brief Component-wise in-place addition.
    /// @param[in] rhs Matrix to add.
    /// @return Reference to `*this`.
    constexpr Matrix3x4<T>& operator+=(const Matrix3x4<T>& rhs) noexcept;

    /// @brief Component-wise in-place subtraction.
    /// @param[in] rhs Matrix to subtract.
    /// @return Reference to `*this`.
    constexpr Matrix3x4<T>& operator-=(const Matrix3x4<T>& rhs) noexcept;

    /// @brief In-place affine matrix composition (`*this = (*this) * rhs`).
    /// @param[in] rhs Right-hand affine matrix.
    /// @return Reference to `*this`.
    constexpr Matrix3x4<T>& operator*=(const Matrix3x4<T>& rhs) noexcept;

    /// @brief Component-wise in-place scalar multiplication.
    /// @param[in] scalar Scalar multiplier.
    /// @return Reference to `*this`.
    constexpr Matrix3x4<T>& operator*=(T scalar) noexcept;

    /// @brief Component-wise in-place scalar division.
    /// @param[in] scalar Non-zero scalar divisor.
    /// @return Reference to `*this`.
    constexpr Matrix3x4<T>& operator/=(T scalar) noexcept;

    /// @brief Exact component-wise equality comparison.
    /// @param[in] rhs Matrix to compare against.
    /// @return `true` if all 12 entries are equal.
    [[nodiscard]] constexpr bool operator==(const Matrix3x4<T>& rhs) const noexcept = default;
};

/// @brief Component-wise matrix addition.
/// @tparam T Floating-point scalar type.
/// @param[in] lhs Left-hand matrix.
/// @param[in] rhs Right-hand matrix.
/// @return Component-wise sum `lhs + rhs`.
template <concepts::IsFloatingPoint T>
[[nodiscard]] constexpr Matrix3x4<T> operator+(const Matrix3x4<T>& lhs, const Matrix3x4<T>& rhs) noexcept;

/// @brief Component-wise matrix subtraction.
/// @tparam T Floating-point scalar type.
/// @param[in] lhs Left-hand matrix.
/// @param[in] rhs Right-hand matrix.
/// @return Component-wise difference `lhs - rhs`.
template <concepts::IsFloatingPoint T>
[[nodiscard]] constexpr Matrix3x4<T> operator-(const Matrix3x4<T>& lhs, const Matrix3x4<T>& rhs) noexcept;

/// @brief Composes two 3x4 affine matrices (treating each as a 4x4 with implicit `[0, 0, 0, 1]` bottom row).
/// @tparam T Floating-point scalar type.
/// @param[in] lhs Left-hand affine matrix.
/// @param[in] rhs Right-hand affine matrix.
/// @return Composed affine matrix `lhs * rhs`.
template <concepts::IsFloatingPoint T>
[[nodiscard]] constexpr Matrix3x4<T> operator*(const Matrix3x4<T>& lhs, const Matrix3x4<T>& rhs) noexcept;

/// @brief Component-wise matrix-scalar multiplication.
/// @tparam T Floating-point scalar type.
/// @param[in] lhs Matrix to scale.
/// @param[in] scalar Scalar multiplier.
/// @return Scaled matrix `lhs * scalar`.
template <concepts::IsFloatingPoint T>
[[nodiscard]] constexpr Matrix3x4<T> operator*(const Matrix3x4<T>& lhs, T scalar) noexcept;

/// @brief Component-wise scalar-matrix multiplication.
/// @tparam T Floating-point scalar type.
/// @param[in] scalar Scalar multiplier.
/// @param[in] rhs Matrix to scale.
/// @return Scaled matrix `scalar * rhs`.
template <concepts::IsFloatingPoint T>
[[nodiscard]] constexpr Matrix3x4<T> operator*(T scalar, const Matrix3x4<T>& rhs) noexcept;

/// @brief Component-wise matrix-scalar division.
/// @tparam T Floating-point scalar type.
/// @param[in] lhs Matrix to divide.
/// @param[in] scalar Non-zero scalar divisor.
/// @return Divided matrix `lhs / scalar`.
template <concepts::IsFloatingPoint T>
[[nodiscard]] constexpr Matrix3x4<T> operator/(const Matrix3x4<T>& lhs, T scalar) noexcept;

/// @brief Multiplies a 3x4 matrix by a 4D column vector, returning the 3D result.
/// @tparam T Floating-point scalar type.
/// @param[in] lhs 3x4 transform matrix.
/// @param[in] rhs 4D column vector.
/// @return Resulting 3D vector `lhs * rhs`.
template <concepts::IsFloatingPoint T>
[[nodiscard]] constexpr Vector3<T> operator*(const Matrix3x4<T>& lhs, const Vector4<T>& rhs) noexcept;

using Matrix3x4F = Matrix3x4<gp::Float32>;
using Matrix3x4D = Matrix3x4<gp::Float64>;

static_assert(sizeof(Matrix3x4F) == 12 * sizeof(gp::Float32), "Matrix3x4F must be tightly packed.");
static_assert(sizeof(Matrix3x4D) == 12 * sizeof(gp::Float64), "Matrix3x4D must be tightly packed.");

}   // namespace gp::math

#include "maths/matrix/Matrix3x4.inl"
