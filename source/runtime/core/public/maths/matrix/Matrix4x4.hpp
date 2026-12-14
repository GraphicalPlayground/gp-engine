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
#include "maths/matrix/Matrix3x4.hpp"
#include "maths/simd/matrix/Matrix4x4D.hpp"   // IWYU pragma: keep
#include "maths/simd/matrix/Matrix4x4F.hpp"   // IWYU pragma: keep
#include "maths/vector/Vector3.hpp"
#include "maths/vector/Vector4.hpp"
#include "templates/NumericLimits.hpp"
#include <cmath>   // IWYU pragma: keep
#include <type_traits>

namespace gp::math
{

/// @brief A row-major 4x4 floating-point matrix with `constexpr` compile-time evaluation and runtime SIMD acceleration.
/// @tparam T Floating-point scalar type (`gp::Float32` or `gp::Float64`).
/// @details Uses standard column-vector multiplication (`M * v`), matching `ColorSpace` and mathematical notation.
///          Translation lives in column 3 (`m03, m13, m23`). Camera projection helpers target `[0, 1]` clip-space Z
///          (Vulkan / Direct3D 12 standard).
template <concepts::IsFloatingPoint T>
struct Matrix4x4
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
    T m30{};
    T m31{};
    T m32{};
    T m33{};

public:
    /// @brief Default-constructs a zero-initialized 4x4 matrix.
    constexpr Matrix4x4() noexcept = default;

    /// @brief Constructs a diagonal 4x4 matrix.
    /// @param[in] diagonal Value assigned to `m00, m11, m22, m33`; off-diagonals are zero.
    explicit constexpr Matrix4x4(T diagonal) noexcept;

    /// @brief Constructs a 4x4 matrix from explicit row-major entries.
    /// @param[in] in00 Entry at row 0, column 0.
    /// @param[in] in01 Entry at row 0, column 1.
    /// @param[in] in02 Entry at row 0, column 2.
    /// @param[in] in03 Entry at row 0, column 3.
    /// @param[in] in10 Entry at row 1, column 0.
    /// @param[in] in11 Entry at row 1, column 1.
    /// @param[in] in12 Entry at row 1, column 2.
    /// @param[in] in13 Entry at row 1, column 3.
    /// @param[in] in20 Entry at row 2, column 0.
    /// @param[in] in21 Entry at row 2, column 1.
    /// @param[in] in22 Entry at row 2, column 2.
    /// @param[in] in23 Entry at row 2, column 3.
    /// @param[in] in30 Entry at row 3, column 0.
    /// @param[in] in31 Entry at row 3, column 1.
    /// @param[in] in32 Entry at row 3, column 2.
    /// @param[in] in33 Entry at row 3, column 3.
    constexpr Matrix4x4(
        T in00,
        T in01,
        T in02,
        T in03,
        T in10,
        T in11,
        T in12,
        T in13,
        T in20,
        T in21,
        T in22,
        T in23,
        T in30,
        T in31,
        T in32,
        T in33
    ) noexcept;

    /// @brief Constructs a 4x4 matrix from four row vectors.
    /// @param[in] row0 First row `[m00, m01, m02, m03]`.
    /// @param[in] row1 Second row `[m10, m11, m12, m13]`.
    /// @param[in] row2 Third row `[m20, m21, m22, m23]`.
    /// @param[in] row3 Fourth row `[m30, m31, m32, m33]`.
    constexpr Matrix4x4(
        const Vector4<T>& row0, const Vector4<T>& row1, const Vector4<T>& row2, const Vector4<T>& row3
    ) noexcept;

    /// @brief Constructs a 4x4 affine matrix from a 3x3 linear block and optional translation.
    /// @param[in] linear Upper-left 3x3 linear block.
    /// @param[in] trans 3D translation stored in column 3 (`m03, m13, m23`).
    explicit constexpr Matrix4x4(const Matrix3x3<T>& linear, const Vector3<T>& trans = Vector3<T>::zero()) noexcept;

    /// @brief Constructs a 4x4 affine matrix from a `Matrix3x4` (appends `[0, 0, 0, 1]` row).
    /// @param[in] affine Source 3x4 affine matrix.
    explicit constexpr Matrix4x4(const Matrix3x4<T>& affine) noexcept;

    /// @brief Returns the 4x4 zero matrix.
    /// @return A 4x4 matrix with all entries set to zero.
    [[nodiscard]] static constexpr Matrix4x4<T> zero() noexcept;

    /// @brief Returns the 4x4 identity matrix.
    /// @return The 4x4 identity matrix.
    [[nodiscard]] static constexpr Matrix4x4<T> identity() noexcept;

    /// @brief Builds a 4x4 matrix from four row vectors.
    /// @param[in] row0 First row.
    /// @param[in] row1 Second row.
    /// @param[in] row2 Third row.
    /// @param[in] row3 Fourth row.
    /// @return Constructed 4x4 matrix.
    [[nodiscard]] static constexpr Matrix4x4<T> fromRows(
        const Vector4<T>& row0, const Vector4<T>& row1, const Vector4<T>& row2, const Vector4<T>& row3
    ) noexcept;

    /// @brief Builds a 4x4 matrix from four column vectors.
    /// @param[in] col0 First column.
    /// @param[in] col1 Second column.
    /// @param[in] col2 Third column.
    /// @param[in] col3 Fourth column.
    /// @return Constructed 4x4 matrix.
    [[nodiscard]] static constexpr Matrix4x4<T> fromColumns(
        const Vector4<T>& col0, const Vector4<T>& col1, const Vector4<T>& col2, const Vector4<T>& col3
    ) noexcept;

    /// @brief Builds a pure translation 4x4 matrix.
    /// @param[in] t Translation offset vector.
    /// @return Translation matrix with column 3 set to `(t.x, t.y, t.z, 1)`.
    [[nodiscard]] static constexpr Matrix4x4<T> translation(const Vector3<T>& t) noexcept;

    /// @brief Builds a pure translation 4x4 matrix.
    /// @param[in] tx Translation along X.
    /// @param[in] ty Translation along Y.
    /// @param[in] tz Translation along Z.
    /// @return Translation matrix.
    [[nodiscard]] static constexpr Matrix4x4<T> translation(T tx, T ty, T tz) noexcept;

    /// @brief Builds a pure scale 4x4 matrix.
    /// @param[in] s Per-axis scale factors `(sx, sy, sz)`.
    /// @return Diagonal scale matrix with `m33 = 1`.
    [[nodiscard]] static constexpr Matrix4x4<T> scale(const Vector3<T>& s) noexcept;

    /// @brief Builds a pure scale 4x4 matrix.
    /// @param[in] sx Scale factor along X.
    /// @param[in] sy Scale factor along Y.
    /// @param[in] sz Scale factor along Z.
    /// @return Diagonal scale matrix with `m33 = 1`.
    [[nodiscard]] static constexpr Matrix4x4<T> scale(T sx, T sy, T sz) noexcept;

    /// @brief Builds a rotation 4x4 matrix around +X.
    /// @param[in] radians Rotation angle in radians.
    /// @return Rotation matrix about the X axis.
    [[nodiscard]] static Matrix4x4<T> rotationX(T radians) noexcept;

    /// @brief Builds a rotation 4x4 matrix around +Y.
    /// @param[in] radians Rotation angle in radians.
    /// @return Rotation matrix about the Y axis.
    [[nodiscard]] static Matrix4x4<T> rotationY(T radians) noexcept;

    /// @brief Builds a rotation 4x4 matrix around +Z.
    /// @param[in] radians Rotation angle in radians.
    /// @return Rotation matrix about the Z axis.
    [[nodiscard]] static Matrix4x4<T> rotationZ(T radians) noexcept;

    /// @brief Builds a rotation 4x4 matrix around an arbitrary unit axis.
    /// @param[in] unitAxis Normalized rotation axis.
    /// @param[in] radians Rotation angle in radians.
    /// @return Rotation matrix about `unitAxis`.
    [[nodiscard]] static Matrix4x4<T> rotationAxis(const Vector3<T>& unitAxis, T radians) noexcept;

    /// @brief Builds a rotation 4x4 matrix from a unit quaternion `[x, y, z, w]`.
    /// @param[in] x Imaginary X component.
    /// @param[in] y Imaginary Y component.
    /// @param[in] z Imaginary Z component.
    /// @param[in] w Real scalar component.
    /// @return Rotation matrix corresponding to the unit quaternion.
    [[nodiscard]] static constexpr Matrix4x4<T> fromQuaternion(T x, T y, T z, T w) noexcept;

    /// @brief Builds a TRS transform matrix (`T * R * S`).
    /// @param[in] trans Translation vector.
    /// @param[in] rotAxis Normalized rotation axis.
    /// @param[in] rotRadians Rotation angle in radians.
    /// @param[in] scaleVec Per-axis scale vector.
    /// @return Composed TRS 4x4 transform matrix.
    [[nodiscard]] static Matrix4x4<T>
        trs(const Vector3<T>& trans, const Vector3<T>& rotAxis, T rotRadians, const Vector3<T>& scaleVec) noexcept;

    /// @brief Builds a left-handed world-to-view matrix (X+ right, Y+ up, Z+ forward).
    /// @param[in] eye Camera position in world space.
    /// @param[in] target Point the camera looks toward in world space.
    /// @param[in] up World-space up reference direction.
    /// @return Left-handed view matrix.
    [[nodiscard]] static Matrix4x4<T>
        lookAtLH(const Vector3<T>& eye, const Vector3<T>& target, const Vector3<T>& up) noexcept;

    /// @brief Builds a right-handed world-to-view matrix (X+ right, Y+ up, -Z forward).
    /// @param[in] eye Camera position in world space.
    /// @param[in] target Point the camera looks toward in world space.
    /// @param[in] up World-space up reference direction.
    /// @return Right-handed view matrix.
    [[nodiscard]] static Matrix4x4<T>
        lookAtRH(const Vector3<T>& eye, const Vector3<T>& target, const Vector3<T>& up) noexcept;

    /// @brief Builds a left-handed perspective projection matrix (clip Z in `[0, 1]`).
    /// @param[in] fovYRadians Vertical field of view in radians.
    /// @param[in] aspectRatio Viewport width divided by height.
    /// @param[in] nearZ Positive distance to the near clip plane.
    /// @param[in] farZ Positive distance to the far clip plane.
    /// @return Left-handed perspective projection matrix.
    [[nodiscard]] static Matrix4x4<T> perspectiveLH(T fovYRadians, T aspectRatio, T nearZ, T farZ) noexcept;

    /// @brief Builds a right-handed perspective projection matrix (clip Z in `[0, 1]`).
    /// @param[in] fovYRadians Vertical field of view in radians.
    /// @param[in] aspectRatio Viewport width divided by height.
    /// @param[in] nearZ Positive distance to the near clip plane.
    /// @param[in] farZ Positive distance to the far clip plane.
    /// @return Right-handed perspective projection matrix.
    [[nodiscard]] static Matrix4x4<T> perspectiveRH(T fovYRadians, T aspectRatio, T nearZ, T farZ) noexcept;

    /// @brief Builds a left-handed Reversed-Z perspective projection matrix (`nearZ -> 1`, `farZ -> 0`).
    /// @param[in] fovYRadians Vertical field of view in radians.
    /// @param[in] aspectRatio Viewport width divided by height.
    /// @param[in] nearZ Positive distance to the near clip plane.
    /// @param[in] farZ Positive distance to the far clip plane.
    /// @return Left-handed Reversed-Z perspective projection matrix.
    [[nodiscard]] static Matrix4x4<T> perspectiveReverseZLH(T fovYRadians, T aspectRatio, T nearZ, T farZ) noexcept;

    /// @brief Builds a right-handed Reversed-Z perspective projection matrix (`-nearZ -> 1`, `-farZ -> 0`).
    /// @param[in] fovYRadians Vertical field of view in radians.
    /// @param[in] aspectRatio Viewport width divided by height.
    /// @param[in] nearZ Positive distance to the near clip plane.
    /// @param[in] farZ Positive distance to the far clip plane.
    /// @return Right-handed Reversed-Z perspective projection matrix.
    [[nodiscard]] static Matrix4x4<T> perspectiveReverseZRH(T fovYRadians, T aspectRatio, T nearZ, T farZ) noexcept;

    /// @brief Builds a left-handed infinite far-plane Reversed-Z perspective projection matrix (`nearZ -> 1`, `inf ->
    /// 0`).
    /// @param[in] fovYRadians Vertical field of view in radians.
    /// @param[in] aspectRatio Viewport width divided by height.
    /// @param[in] nearZ Positive distance to the near clip plane.
    /// @return Left-handed infinite Reversed-Z perspective projection matrix.
    [[nodiscard]] static Matrix4x4<T> perspectiveInfiniteReverseZLH(T fovYRadians, T aspectRatio, T nearZ) noexcept;

    /// @brief Builds a right-handed infinite far-plane Reversed-Z perspective projection matrix (`-nearZ -> 1`, `-inf
    /// -> 0`).
    /// @param[in] fovYRadians Vertical field of view in radians.
    /// @param[in] aspectRatio Viewport width divided by height.
    /// @param[in] nearZ Positive distance to the near clip plane.
    /// @return Right-handed infinite Reversed-Z perspective projection matrix.
    [[nodiscard]] static Matrix4x4<T> perspectiveInfiniteReverseZRH(T fovYRadians, T aspectRatio, T nearZ) noexcept;

    /// @brief Builds a left-handed orthographic projection matrix (clip Z in `[0, 1]`).
    /// @param[in] width View volume width.
    /// @param[in] height View volume height.
    /// @param[in] nearZ Near clip plane depth.
    /// @param[in] farZ Far clip plane depth.
    /// @return Left-handed orthographic projection matrix.
    [[nodiscard]] static constexpr Matrix4x4<T> orthographicLH(T width, T height, T nearZ, T farZ) noexcept;

    /// @brief Builds a right-handed orthographic projection matrix (clip Z in `[0, 1]`).
    /// @param[in] width View volume width.
    /// @param[in] height View volume height.
    /// @param[in] nearZ Near clip plane depth.
    /// @param[in] farZ Far clip plane depth.
    /// @return Right-handed orthographic projection matrix.
    [[nodiscard]] static constexpr Matrix4x4<T> orthographicRH(T width, T height, T nearZ, T farZ) noexcept;

    /// @brief Builds a left-handed Reversed-Z orthographic projection matrix (`nearZ -> 1`, `farZ -> 0`).
    /// @details Centered form of `orthographicOffCenterReverseZLH()` with `[-width/2, width/2] x [-height/2,
    /// height/2]`.
    ///          Reversed-Z spends float precision near the far plane where depth values cluster, and matches the
    ///          `GreaterEqual` depth test the scene passes already use for perspective views.
    /// @param[in] width View volume width.
    /// @param[in] height View volume height.
    /// @param[in] nearZ Near clip plane depth (view-space `+Z`).
    /// @param[in] farZ Far clip plane depth (view-space `+Z`); must differ from `nearZ`.
    /// @return Left-handed Reversed-Z orthographic projection matrix.
    [[nodiscard]] static constexpr Matrix4x4<T> orthographicReverseZLH(T width, T height, T nearZ, T farZ) noexcept;

    /// @brief Builds a right-handed Reversed-Z orthographic projection matrix (`-nearZ -> 1`, `-farZ -> 0`).
    /// @details Centered form of `orthographicOffCenterReverseZRH()`.
    /// @param[in] width View volume width.
    /// @param[in] height View volume height.
    /// @param[in] nearZ Positive distance to the near clip plane (view-space `-Z`).
    /// @param[in] farZ Positive distance to the far clip plane (view-space `-Z`); must differ from `nearZ`.
    /// @return Right-handed Reversed-Z orthographic projection matrix.
    [[nodiscard]] static constexpr Matrix4x4<T> orthographicReverseZRH(T width, T height, T nearZ, T farZ) noexcept;

    /// @brief Builds a left-handed off-center Reversed-Z orthographic projection matrix (`nearZ -> 1`, `farZ -> 0`).
    /// @details Maps `[left, right] -> [-1, 1]`, `[bottom, top] -> [-1, 1]`, and `z' = (z - farZ) / (nearZ - farZ)`.
    ///          The off-center form lets a shadow clipmap snap its window to texel-aligned bounds without rebuilding
    ///          the light view matrix.
    /// @param[in] left View-space X mapped to clip `-1`.
    /// @param[in] right View-space X mapped to clip `+1`; must differ from `left`.
    /// @param[in] bottom View-space Y mapped to clip `-1`.
    /// @param[in] top View-space Y mapped to clip `+1`; must differ from `bottom`.
    /// @param[in] nearZ Near clip plane depth (view-space `+Z`).
    /// @param[in] farZ Far clip plane depth (view-space `+Z`); must differ from `nearZ`.
    /// @return Left-handed off-center Reversed-Z orthographic projection matrix.
    [[nodiscard]] static constexpr Matrix4x4<T>
        orthographicOffCenterReverseZLH(T left, T right, T bottom, T top, T nearZ, T farZ) noexcept;

    /// @brief Builds a right-handed off-center Reversed-Z orthographic projection matrix (`-nearZ -> 1`, `-farZ -> 0`).
    /// @details Same X/Y mapping as the left-handed form; the view looks down `-Z`, so `z' = (-z - farZ) / (nearZ -
    ///          farZ)`.
    /// @param[in] left View-space X mapped to clip `-1`.
    /// @param[in] right View-space X mapped to clip `+1`; must differ from `left`.
    /// @param[in] bottom View-space Y mapped to clip `-1`.
    /// @param[in] top View-space Y mapped to clip `+1`; must differ from `bottom`.
    /// @param[in] nearZ Positive distance to the near clip plane (view-space `-Z`).
    /// @param[in] farZ Positive distance to the far clip plane (view-space `-Z`); must differ from `nearZ`.
    /// @return Right-handed off-center Reversed-Z orthographic projection matrix.
    [[nodiscard]] static constexpr Matrix4x4<T>
        orthographicOffCenterReverseZRH(T left, T right, T bottom, T top, T nearZ, T farZ) noexcept;

    /// @brief Returns a pointer to the first element in contiguous row-major storage.
    /// @return Mutable pointer to `m00`.
    [[nodiscard]] constexpr T* data() noexcept;

    /// @brief Returns a const pointer to the first element in contiguous row-major storage.
    /// @return Const pointer to `m00`.
    [[nodiscard]] constexpr const T* data() const noexcept;

    /// @brief Accesses element `(row, col)`.
    /// @param[in] row Zero-based row index (`0 <= row < 4`).
    /// @param[in] col Zero-based column index (`0 <= col < 4`).
    /// @return Mutable reference to the entry at `(row, col)`.
    [[nodiscard]] constexpr T& operator()(gp::USize row, gp::USize col) noexcept;

    /// @brief Accesses const element `(row, col)`.
    /// @param[in] row Zero-based row index (`0 <= row < 4`).
    /// @param[in] col Zero-based column index (`0 <= col < 4`).
    /// @return Const reference to the entry at `(row, col)`.
    [[nodiscard]] constexpr const T& operator()(gp::USize row, gp::USize col) const noexcept;

    /// @brief Returns row `row` as a `Vector4<T>`.
    /// @param[in] row Zero-based row index (`0 <= row < 4`).
    /// @return Copy of the requested row.
    [[nodiscard]] constexpr Vector4<T> getRow(gp::USize row) const noexcept;

    /// @brief Sets row `row` from a `Vector4<T>`.
    /// @param[in] row Zero-based row index (`0 <= row < 4`).
    /// @param[in] v New values for the row.
    constexpr void setRow(gp::USize row, const Vector4<T>& v) noexcept;

    /// @brief Returns column `col` as a `Vector4<T>`.
    /// @param[in] col Zero-based column index (`0 <= col < 4`).
    /// @return Copy of the requested column.
    [[nodiscard]] constexpr Vector4<T> getColumn(gp::USize col) const noexcept;

    /// @brief Sets column `col` from a `Vector4<T>`.
    /// @param[in] col Zero-based column index (`0 <= col < 4`).
    /// @param[in] v New values for the column.
    constexpr void setColumn(gp::USize col, const Vector4<T>& v) noexcept;

    /// @brief Returns the main diagonal `[m00, m11, m22, m33]`.
    /// @return Main diagonal vector.
    [[nodiscard]] constexpr Vector4<T> diagonal() const noexcept;

    /// @brief Returns the trace `m00 + m11 + m22 + m33`.
    /// @return Sum of diagonal entries.
    [[nodiscard]] constexpr T trace() const noexcept;

    /// @brief Extracts the upper-left 3x3 linear block.
    /// @return The 3x3 linear sub-matrix.
    [[nodiscard]] constexpr Matrix3x3<T> toMatrix3x3() const noexcept;

    /// @brief Extracts the upper 3x4 affine block.
    /// @return The 3x4 affine sub-matrix.
    [[nodiscard]] constexpr Matrix3x4<T> toMatrix3x4() const noexcept;

    /// @brief Extracts the translation column `[m03, m13, m23]`.
    /// @return Translation vector.
    [[nodiscard]] constexpr Vector3<T> getTranslation() const noexcept;

    /// @brief Sets the translation column `[m03, m13, m23]`.
    /// @param[in] t New translation vector.
    constexpr void setTranslation(const Vector3<T>& t) noexcept;

    /// @brief Extracts the per-axis scale magnitudes of the upper-left 3x3 block.
    /// @return 3D scale vector `(||col0||, ||col1||, ||col2||)`.
    [[nodiscard]] Vector3<T> getScale() const noexcept;

    /// @brief Fast inverse assuming an affine transform (bottom row `[0, 0, 0, 1]`).
    /// @param[in] fallback Matrix returned if the upper-left 3x3 block is singular.
    /// @param[in] epsilon Minimum absolute 3x3 determinant considered invertible.
    /// @return Affine inverse matrix, or `fallback` if singular.
    [[nodiscard]] constexpr Matrix4x4<T> inversedAffine(
        const Matrix4x4<T>& fallback = identity(), T epsilon = (gp::NumericLimits<T>::min)()
    ) const noexcept;

    /// @brief Fast inverse assuming a rigid transform (orthonormal 3x3 rotation + translation, zero divisions).
    /// @return Rigid inverse `[R^T | -R^T * t; 0 0 0 1]`.
    [[nodiscard]] constexpr Matrix4x4<T> inversedRigid() const noexcept;

    /// @brief Returns the transpose of this matrix.
    /// @return Transposed 4x4 matrix.
    [[nodiscard]] constexpr Matrix4x4<T> transposed() const noexcept;

    /// @brief Transposes this matrix in place.
    /// @return Reference to `*this`.
    constexpr Matrix4x4<T>& transpose() noexcept;

    /// @brief Computes the determinant of this 4x4 matrix.
    /// @return Scalar determinant.
    [[nodiscard]] constexpr T determinant() const noexcept;

    /// @brief Computes the adjugate matrix (transpose of the cofactor matrix).
    /// @return Adjugate 4x4 matrix.
    [[nodiscard]] constexpr Matrix4x4<T> adjugate() const noexcept;

    /// @brief Returns the inverse, or `fallback` if `|determinant()| <= epsilon`.
    /// @param[in] fallback Matrix returned when this matrix is singular.
    /// @param[in] epsilon Minimum absolute determinant considered invertible.
    /// @return Inverse matrix, or `fallback` if singular.
    [[nodiscard]] constexpr Matrix4x4<T>
        inversed(const Matrix4x4<T>& fallback = identity(), T epsilon = (gp::NumericLimits<T>::min)()) const noexcept;

    /// @brief Attempts to invert this matrix; writes `outInverse` and returns `true` on success.
    /// @param[out] outInverse Receives the inverse when invertible; unmodified on failure.
    /// @param[in] epsilon Minimum absolute determinant considered invertible.
    /// @return `true` if inversion succeeded, `false` if singular.
    [[nodiscard]] constexpr bool
        tryInverse(Matrix4x4<T>& outInverse, T epsilon = (gp::NumericLimits<T>::min)()) const noexcept;

    /// @brief Transforms a 4D column vector (`M * v`).
    /// @param[in] v 4D column vector to transform.
    /// @return Transformed 4D vector.
    [[nodiscard]] constexpr Vector4<T> transformVector(const Vector4<T>& v) const noexcept;

    /// @brief Transforms a 3D point (implicit `w = 1`, no perspective divide).
    /// @param[in] point 3D point to transform.
    /// @return Transformed 3D point.
    [[nodiscard]] constexpr Vector3<T> transformPoint(const Vector3<T>& point) const noexcept;

    /// @brief Transforms a 3D point and performs perspective division by `w`.
    /// @param[in] point 3D point to project.
    /// @return Projected 3D point `(x/w, y/w, z/w)`.
    [[nodiscard]] constexpr Vector3<T> projectPoint(const Vector3<T>& point) const noexcept;

    /// @brief Transforms a 3D direction vector (implicit `w = 0`, ignores translation).
    /// @param[in] dir 3D direction vector to transform.
    /// @return Transformed 3D direction vector.
    [[nodiscard]] constexpr Vector3<T> transformDirection(const Vector3<T>& dir) const noexcept;

    /// @brief Returns `true` if all 16 entries are within `epsilon` of `other`.
    /// @param[in] other Matrix to compare against.
    /// @param[in] epsilon Maximum allowed absolute difference per entry.
    /// @return `true` if every entry is within `epsilon`.
    [[nodiscard]] constexpr bool
        isNearlyEqual(const Matrix4x4<T>& other, T epsilon = Constants<T>::delta) const noexcept;

    /// @brief Returns `true` if this matrix is within `epsilon` of `identity()`.
    /// @param[in] epsilon Maximum allowed absolute difference per entry.
    /// @return `true` if nearly equal to the identity matrix.
    [[nodiscard]] constexpr bool isIdentity(T epsilon = Constants<T>::delta) const noexcept;

    /// @brief Returns `true` if all 16 entries are finite.
    /// @return `true` if no entry is NaN or infinite.
    [[nodiscard]] bool isFinite() const noexcept;

    /// @brief Converts this matrix to `gp::simd::Matrix4x4F/D` (row-major 4x4 registers).
    /// @return Register-resident SIMD 4x4 matrix.
    [[nodiscard]] typename simd::SimdTraits<T>::Matrix4x4 toSimd() const noexcept
        requires(std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>);

    /// @brief Constructs a `Matrix4x4<T>` from `gp::simd::Matrix4x4F/D`.
    /// @param[in] m SIMD 4x4 matrix to convert.
    /// @return Packed row-major `Matrix4x4<T>`.
    [[nodiscard]] static Matrix4x4<T> fromSimd(const typename simd::SimdTraits<T>::Matrix4x4& m) noexcept
        requires(std::is_same_v<T, gp::Float32> || std::is_same_v<T, gp::Float64>);

    /// @brief Unary plus operator.
    /// @return Copy of this matrix.
    [[nodiscard]] constexpr Matrix4x4<T> operator+() const noexcept;

    /// @brief Unary negation operator.
    /// @return Component-wise negated matrix.
    [[nodiscard]] constexpr Matrix4x4<T> operator-() const noexcept;

    /// @brief Component-wise in-place addition.
    /// @param[in] rhs Matrix to add.
    /// @return Reference to `*this`.
    constexpr Matrix4x4<T>& operator+=(const Matrix4x4<T>& rhs) noexcept;

    /// @brief Component-wise in-place subtraction.
    /// @param[in] rhs Matrix to subtract.
    /// @return Reference to `*this`.
    constexpr Matrix4x4<T>& operator-=(const Matrix4x4<T>& rhs) noexcept;

    /// @brief In-place matrix multiplication (`*this = (*this) * rhs`).
    /// @param[in] rhs Right-hand matrix.
    /// @return Reference to `*this`.
    constexpr Matrix4x4<T>& operator*=(const Matrix4x4<T>& rhs) noexcept;

    /// @brief Component-wise in-place scalar multiplication.
    /// @param[in] scalar Scalar multiplier.
    /// @return Reference to `*this`.
    constexpr Matrix4x4<T>& operator*=(T scalar) noexcept;

    /// @brief Component-wise in-place scalar division.
    /// @param[in] scalar Non-zero scalar divisor.
    /// @return Reference to `*this`.
    constexpr Matrix4x4<T>& operator/=(T scalar) noexcept;

    /// @brief Exact component-wise equality comparison.
    /// @param[in] rhs Matrix to compare against.
    /// @return `true` if all 16 entries are equal.
    [[nodiscard]] constexpr bool operator==(const Matrix4x4<T>& rhs) const noexcept = default;
};

/// @brief Component-wise matrix addition.
/// @tparam T Floating-point scalar type.
/// @param[in] lhs Left-hand matrix.
/// @param[in] rhs Right-hand matrix.
/// @return Component-wise sum `lhs + rhs`.
template <concepts::IsFloatingPoint T>
[[nodiscard]] constexpr Matrix4x4<T> operator+(const Matrix4x4<T>& lhs, const Matrix4x4<T>& rhs) noexcept;

/// @brief Component-wise matrix subtraction.
/// @tparam T Floating-point scalar type.
/// @param[in] lhs Left-hand matrix.
/// @param[in] rhs Right-hand matrix.
/// @return Component-wise difference `lhs - rhs`.
template <concepts::IsFloatingPoint T>
[[nodiscard]] constexpr Matrix4x4<T> operator-(const Matrix4x4<T>& lhs, const Matrix4x4<T>& rhs) noexcept;

/// @brief Matrix-matrix product `lhs * rhs`.
/// @tparam T Floating-point scalar type.
/// @param[in] lhs Left-hand 4x4 matrix.
/// @param[in] rhs Right-hand 4x4 matrix.
/// @return Product matrix `lhs * rhs`.
template <concepts::IsFloatingPoint T>
[[nodiscard]] constexpr Matrix4x4<T> operator*(const Matrix4x4<T>& lhs, const Matrix4x4<T>& rhs) noexcept;

/// @brief Component-wise matrix-scalar multiplication.
/// @tparam T Floating-point scalar type.
/// @param[in] lhs Matrix to scale.
/// @param[in] scalar Scalar multiplier.
/// @return Scaled matrix `lhs * scalar`.
template <concepts::IsFloatingPoint T>
[[nodiscard]] constexpr Matrix4x4<T> operator*(const Matrix4x4<T>& lhs, T scalar) noexcept;

/// @brief Component-wise scalar-matrix multiplication.
/// @tparam T Floating-point scalar type.
/// @param[in] scalar Scalar multiplier.
/// @param[in] rhs Matrix to scale.
/// @return Scaled matrix `scalar * rhs`.
template <concepts::IsFloatingPoint T>
[[nodiscard]] constexpr Matrix4x4<T> operator*(T scalar, const Matrix4x4<T>& rhs) noexcept;

/// @brief Component-wise matrix-scalar division.
/// @tparam T Floating-point scalar type.
/// @param[in] lhs Matrix to divide.
/// @param[in] scalar Non-zero scalar divisor.
/// @return Divided matrix `lhs / scalar`.
template <concepts::IsFloatingPoint T>
[[nodiscard]] constexpr Matrix4x4<T> operator/(const Matrix4x4<T>& lhs, T scalar) noexcept;

/// @brief Multiplies a 4x4 matrix by a 4D column vector (`lhs * rhs`).
/// @tparam T Floating-point scalar type.
/// @param[in] lhs 4x4 transform matrix.
/// @param[in] rhs 4D column vector.
/// @return Transformed 4D vector.
template <concepts::IsFloatingPoint T>
[[nodiscard]] constexpr Vector4<T> operator*(const Matrix4x4<T>& lhs, const Vector4<T>& rhs) noexcept;

using Matrix4x4F = Matrix4x4<gp::Float32>;
using Matrix4x4D = Matrix4x4<gp::Float64>;

static_assert(sizeof(Matrix4x4F) == 16 * sizeof(gp::Float32), "Matrix4x4F must be tightly packed.");
static_assert(sizeof(Matrix4x4D) == 16 * sizeof(gp::Float64), "Matrix4x4D must be tightly packed.");

}   // namespace gp::math

#include "maths/matrix/Matrix4x4.inl"
