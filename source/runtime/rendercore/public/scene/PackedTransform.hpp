// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include <type_traits>

namespace gp::rendercore
{

/// @brief An affine object-to-world transform as the GPU Scene stores it: 3 rows of 4 floats (48 bytes).
/// @details Row-major 3x4, translation in column 3: exactly `VkTransformMatrixKHR` (and D3D12's instance-desc
///          transform), so a TLAS build can read the GPU Scene's transform buffer unchanged. A point transforms as
///          `p' = (dot(row0, p1), dot(row1, p1), dot(row2, p1))` with `p1 = (p, 1)`. The implicit fourth row is
///          `(0, 0, 0, 1)`, which saves 16 bytes per instance over a `float4x4`.
struct PackedTransform3x4
{
public:
    Float32 rows[3][4]{
        { 1.0f, 0.0f, 0.0f, 0.0f },
        { 0.0f, 1.0f, 0.0f, 0.0f },
        { 0.0f, 0.0f, 1.0f, 0.0f }
    };

public:
    /// @brief Packs the top three rows of a column-major 4x4 affine matrix (element `(r, c)` at `[c * 4 + r]`).
    /// @param[in] columnMajor Affine matrix; its last row is assumed to be `(0, 0, 0, 1)` and is dropped.
    /// @return The packed transform.
    [[nodiscard]] static constexpr PackedTransform3x4 fromColumnMajor(const Float32 (&columnMajor)[16]) noexcept
    {
        PackedTransform3x4 packed{};
        for (UInt32 row = 0u; row < 3u; ++row)
        {
            for (UInt32 column = 0u; column < 4u; ++column)
            {
                packed.rows[row][column] = columnMajor[column * 4u + row];
            }
        }
        return packed;
    }
};

static_assert(sizeof(PackedTransform3x4) == 48, "PackedTransform3x4 must match VkTransformMatrixKHR.");
static_assert(std::is_trivially_copyable_v<PackedTransform3x4>);

}   // namespace gp::rendercore
