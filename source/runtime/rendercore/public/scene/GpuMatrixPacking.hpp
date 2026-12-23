// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "maths/matrix/Matrix3x4.hpp"
#include "maths/matrix/Matrix4x4.hpp"
#include "scene/PackedTransform.hpp"

/// @file GpuMatrixPacking.hpp
/// @brief The one CPU -> GPU matrix upload convention.
/// @details CPU math (`math::Matrix4x4F`, `math::Matrix3x4F`) is row-major storage with column-vector semantics
///          (`p' = M * p`, translation in column 3). Shaders compile with `-Zpc` (column-major packing), so a
///          `float4x4` reads its 16 floats column by column. Uploading the transpose of the row-major storage therefore
///          makes the HLSL matrix *equal* to the CPU matrix, and `mul(M, v)` in HLSL means exactly `M * v` on the CPU.
///          Affine object transforms skip the 4x4 entirely: `PackedTransform3x4` keeps the three rows as-is and HLSL
///          dots each row with `(p, 1)` (`transformPoint` in `RenderCoreLayouts.hlsli`), independent of `-Zpc`.
///          Every upload goes through these two functions; no pass builds a `Float32[16]` by hand.

namespace gp::rendercore
{

/// @brief Writes a 4x4 matrix in the column-major layout a `-Zpc` HLSL `float4x4` reads.
/// @details Element `(row, column)` lands at `[column * 4 + row]`: the transpose of `matrix`'s row-major storage.
///          HLSL `mul(M, float4(p, 1))` then reproduces `matrix.transformVector({ p, 1 })` on the CPU.
/// @param[in] matrix Column-vector CPU matrix (view, projection, view-projection, ...).
/// @param[out] outColumnMajor Receives the 16 floats to upload.
inline void toGpuColumnMajor(const math::Matrix4x4F& matrix, Float32 (&outColumnMajor)[16]) noexcept
{
    for (UInt32 row = 0u; row < 4u; ++row)
    {
        for (UInt32 column = 0u; column < 4u; ++column)
        {
            outColumnMajor[column * 4u + row] = matrix(row, column);
        }
    }
}

/// @brief Reads a matrix written by `toGpuColumnMajor`.
/// @param[in] columnMajor 16 floats, column after column.
/// @return The CPU matrix.
[[nodiscard]] inline math::Matrix4x4F fromGpuColumnMajor(const Float32 (&columnMajor)[16]) noexcept
{
    math::Matrix4x4F matrix{};
    for (UInt32 row = 0u; row < 4u; ++row)
    {
        for (UInt32 column = 0u; column < 4u; ++column)
        {
            matrix(row, column) = columnMajor[column * 4u + row];
        }
    }
    return matrix;
}

/// @brief Writes an array of matrices (for example one per shadow cascade) with `toGpuColumnMajor` each.
/// @tparam InCount Number of matrices.
/// @param[in] matrices Column-vector CPU matrices.
/// @param[out] outColumnMajor Receives 16 floats per matrix, in the same order.
template <USize InCount>
inline void
    toGpuColumnMajor(const math::Matrix4x4F (&matrices)[InCount], Float32 (&outColumnMajor)[InCount][16]) noexcept
{
    for (USize index = 0u; index < InCount; ++index)
    {
        toGpuColumnMajor(matrices[index], outColumnMajor[index]);
    }
}

/// @brief Packs an affine transform into the GPU Scene's `PackedTransform3x4` (the `VkTransformMatrixKHR` layout).
/// @details `Matrix3x4F` and `PackedTransform3x4` share the same rows (translation in column 3), so this is a straight
///          row copy: no transpose, and a TLAS build reads the result unchanged.
/// @param[in] matrix Affine object-to-world transform.
/// @return The packed transform.
[[nodiscard]] inline PackedTransform3x4 toPackedTransform(const math::Matrix3x4F& matrix) noexcept
{
    PackedTransform3x4 packed{};
    for (UInt32 row = 0u; row < 3u; ++row)
    {
        for (UInt32 column = 0u; column < 4u; ++column)
        {
            packed.rows[row][column] = matrix(row, column);
        }
    }
    return packed;
}

}   // namespace gp::rendercore
