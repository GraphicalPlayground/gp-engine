// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "maths/simd/matrix/MatrixCommon.hpp"   // IWYU pragma: keep
#include "maths/simd/SimdArg.hpp"
#include "maths/simd/SimdConfig.hpp"
#include "maths/simd/SimdTypes.hpp"
#include "maths/simd/vector/Vector4F.hpp"
#include "templates/NumericLimits.hpp"

namespace gp::simd
{

/// @brief Returns the single-precision 2x2 identity matrix `[1, 0, 0, 1]`.
/// @return Resulting SIMD matrix.
[[nodiscard]] GP_FORCEINLINE Matrix2x2F GP_SIMD_CALL matrix2x2IdentityF() noexcept
{
    return Matrix2x2F{ vectorSet(1.0f, 0.0f, 0.0f, 1.0f) };
}

/// @brief Constructs a `Matrix2x2F` from scalar row-major entries `[m00, m01; m10, m11]`.
/// @param[in] m00 Row 0, column 0 entry.
/// @param[in] m01 Row 0, column 1 entry.
/// @param[in] m10 Row 1, column 0 entry.
/// @param[in] m11 Row 1, column 1 entry.
/// @return Resulting SIMD matrix.
[[nodiscard]] GP_FORCEINLINE Matrix2x2F GP_SIMD_CALL
    matrix2x2Set(const gp::Float32 m00, const gp::Float32 m01, const gp::Float32 m10, const gp::Float32 m11) noexcept
{
    return Matrix2x2F{ vectorSet(m00, m01, m10, m11) };
}

/// @brief Constructs a `Matrix2x2F` directly from a packed `Vector4F` `[m00, m01, m10, m11]`.
/// @param[in] xy Input parameter `xy`.
/// @return Resulting SIMD matrix.
[[nodiscard]] GP_FORCEINLINE constexpr Matrix2x2F GP_SIMD_CALL matrix2x2Set(Vector4FArg xy) noexcept
{
    return Matrix2x2F{ xy };
}

/// @brief Loads a `Matrix2x2F` from 4 unaligned `Float32` values `[m00, m01, m10, m11]`.
/// @param[in] input Input SIMD matrix.
/// @return Resulting SIMD matrix.
[[nodiscard]] GP_FORCEINLINE Matrix2x2F GP_SIMD_CALL matrix2x2Load(const gp::Float32* const input) noexcept
{
    return Matrix2x2F{ vectorLoad(input) };
}

/// @brief Loads a `Matrix2x2F` from a packed `Float4F`.
/// @param[in] input Input SIMD matrix.
/// @return Resulting SIMD matrix.
[[nodiscard]] GP_FORCEINLINE Matrix2x2F GP_SIMD_CALL matrix2x2Load(const Float4F* const input) noexcept
{
    return Matrix2x2F{ vectorLoad(input) };
}

/// @brief Stores a `Matrix2x2F` to 4 unaligned `Float32` values `[m00, m01, m10, m11]`.
/// @param[in] input Input SIMD matrix.
/// @param[out] output Destination pointer receiving stored elements.
GP_FORCEINLINE void GP_SIMD_CALL matrix2x2Store(Matrix2x2FArg input, gp::Float32* const output) noexcept
{
    vectorStore(input.xy, output);
}

/// @brief Stores a `Matrix2x2F` into a packed `Float4F`.
/// @param[in] input Input SIMD matrix.
/// @param[out] output Destination pointer receiving stored elements.
GP_FORCEINLINE void GP_SIMD_CALL matrix2x2Store(Matrix2x2FArg input, Float4F* const output) noexcept
{
    vectorStore(input.xy, output);
}

/// @brief Narrowing cast from `Matrix2x2D` to `Matrix2x2F`.
/// @param[in] input Input SIMD matrix.
/// @return Resulting SIMD matrix.
[[nodiscard]] GP_FORCEINLINE Matrix2x2F GP_SIMD_CALL matrix2x2Cast(Matrix2x2DArg input) noexcept
{
    return Matrix2x2F{ vectorCast(input.xy) };
}

/// @brief Multiplies two 2x2 matrices: `result = lhs * rhs` (row-major).
/// @param[in] lhs Left-hand SIMD operand.
/// @param[in] rhs Right-hand SIMD operand.
/// @return Resulting SIMD matrix.
[[nodiscard]] GP_FORCEINLINE Matrix2x2F GP_SIMD_CALL matrix2x2Mul(Matrix2x2FArg lhs, Matrix2x2FArg rhs) noexcept
{
    const Vector4F a00a10 = vectorMix<Mix4::X, Mix4::X, Mix4::Z, Mix4::Z>(lhs.xy, lhs.xy);
    const Vector4F b00b01 = vectorMix<Mix4::X, Mix4::Y, Mix4::X, Mix4::Y>(rhs.xy, rhs.xy);
    const Vector4F a01a11 = vectorMix<Mix4::Y, Mix4::Y, Mix4::W, Mix4::W>(lhs.xy, lhs.xy);
    const Vector4F b10b11 = vectorMix<Mix4::Z, Mix4::W, Mix4::Z, Mix4::W>(rhs.xy, rhs.xy);
    return Matrix2x2F{ vectorMulAdd(a01a11, b10b11, vectorMul(a00a10, b00b01)) };
}

/// @brief Multiplies a 2D row vector `[vx, vy]` by a 2x2 matrix: `[vx*m00 + vy*m10, vx*m01 + vy*m11, 0, 0]`.
/// @param[in] vec2 Input parameter `vec2`.
/// @param[in] mtx Input parameter `mtx`.
/// @return Resulting SIMD vector.
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL matrix2x2MulVector2(Vector4FArg vec2, Matrix2x2FArg mtx) noexcept
{
    const Vector4F vx = vectorDupX(vec2);
    const Vector4F vy = vectorDupY(vec2);
    const Vector4F row0 = mtx.xy;
    const Vector4F row1 = vectorMix<Mix4::Z, Mix4::W, Mix4::Z, Mix4::W>(mtx.xy, mtx.xy);
    const Vector4F res = vectorMulAdd(vy, row1, vectorMul(vx, row0));
    return vectorMix<Mix4::X, Mix4::Y, Mix4::C, Mix4::D>(res, vectorZeroF());
}

/// @brief Transposes a 2x2 matrix: `[m00, m10, m01, m11]`.
/// @param[in] input Input SIMD matrix.
/// @return Resulting SIMD matrix.
[[nodiscard]] GP_FORCEINLINE Matrix2x2F GP_SIMD_CALL matrix2x2Transpose(Matrix2x2FArg input) noexcept
{
    return Matrix2x2F{ vectorMix<Mix4::X, Mix4::Z, Mix4::Y, Mix4::W>(input.xy, input.xy) };
}

/// @brief Computes the determinant `m00 * m11 - m01 * m10`.
/// @param[in] input Input SIMD matrix.
/// @return Computed scalar result.
[[nodiscard]] GP_FORCEINLINE ScalarF GP_SIMD_CALL matrix2x2Determinant(Matrix2x2FArg input) noexcept
{
    const Vector4F swapped = vectorMix<Mix4::W, Mix4::Z, Mix4::Y, Mix4::X>(input.xy, input.xy);
    const Vector4F prod = vectorMul(input.xy, swapped);
    return scalarSub(vectorGetXAsScalar(prod), vectorGetYAsScalar(prod));
}

/// @brief Computes the adjugate matrix `[m11, -m01, -m10, m00]`.
/// @param[in] input Input SIMD matrix.
/// @return Resulting SIMD matrix.
[[nodiscard]] GP_FORCEINLINE Matrix2x2F GP_SIMD_CALL matrix2x2Adjugate(Matrix2x2FArg input) noexcept
{
    const Vector4F swapped = vectorMix<Mix4::W, Mix4::Y, Mix4::Z, Mix4::X>(input.xy, input.xy);
    return Matrix2x2F{ vectorMul(swapped, vectorSet(1.0f, -1.0f, -1.0f, 1.0f)) };
}

/// @brief Inverts a 2x2 matrix (undefined if singular).
/// @param[in] input Input SIMD matrix.
/// @return Resulting SIMD matrix.
[[nodiscard]] GP_FORCEINLINE Matrix2x2F GP_SIMD_CALL matrix2x2Inverse(Matrix2x2FArg input) noexcept
{
    const Matrix2x2F adj = matrix2x2Adjugate(input);
    const ScalarF invDet = scalarReciprocal(matrix2x2Determinant(input));
    return Matrix2x2F{ vectorMul(adj.xy, vectorSet(invDet)) };
}

/// @brief Safely inverts a 2x2 matrix, returning `fallback` if `|det(input)| <= threshold`.
/// @param[in] input Input SIMD matrix.
/// @param[in] fallback Fallback matrix returned if the input is singular.
/// @param[in] threshold Minimum absolute determinant or comparison tolerance.
/// @return Resulting SIMD matrix.
[[nodiscard]] GP_FORCEINLINE Matrix2x2F GP_SIMD_CALL matrix2x2Inverse(
    Matrix2x2FArg input, Matrix2x2FArg fallback, const gp::Float32 threshold = (gp::NumericLimits<gp::Float32>::min)()
) noexcept
{
    const ScalarF det = matrix2x2Determinant(input);
    if (scalarCast(scalarAbs(det)) <= threshold)
    {
        return fallback;
    }
    const Matrix2x2F adj = matrix2x2Adjugate(input);
    return Matrix2x2F{ vectorMul(adj.xy, vectorSet(scalarReciprocal(det))) };
}

/// @brief Returns `true` if all four entries of `lhs` and `rhs` are within `threshold`.
/// @param[in] lhs Left-hand SIMD operand.
/// @param[in] rhs Right-hand SIMD operand.
/// @param[in] threshold Minimum absolute determinant or comparison tolerance.
/// @return `true` if the predicate holds, `false` otherwise.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL
    matrix2x2NearEqual(Matrix2x2FArg lhs, Matrix2x2FArg rhs, const gp::Float32 threshold = 1.0e-5f) noexcept
{
    return vectorAllNearEqual(lhs.xy, rhs.xy, threshold);
}

/// @brief Returns `true` if all four entries of `input` are finite.
/// @param[in] input Input SIMD matrix.
/// @return `true` if the predicate holds, `false` otherwise.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL matrix2x2IsFinite(Matrix2x2FArg input) noexcept
{
    return vectorIsFinite(input.xy);
}

}   // namespace gp::simd
