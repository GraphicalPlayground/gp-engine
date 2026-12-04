// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "maths/packing/NormalizedPacking.hpp"
#include "maths/vector/Vector2.hpp"
#include "maths/vector/Vector3.hpp"

namespace gp::math
{

/// @brief Unit vector stored as two `SNorm16` octahedral coordinates (4 bytes, the `SNorm16x2` vertex format).
struct Oct16
{
public:
    Int16 x{ 0 };   //<! Octahedral X coordinate, `SNorm16`.
    Int16 y{ 0 };   //<! Octahedral Y coordinate, `SNorm16`.

public:
    /// @brief Compares both coordinates bit for bit.
    /// @param[in] other Value to compare against.
    /// @return True if both coordinates are equal.
    [[nodiscard]] constexpr bool operator==(const Oct16& other) const noexcept = default;
};

static_assert(sizeof(Oct16) == 4, "Oct16 must match the 4-byte SNorm16x2 GPU format.");

namespace detail
{

/// @brief Returns `-1` for negative inputs and `+1` otherwise, so that `-0.0f` and `0.0f` both fold to `+1`.
/// @param[in] value Input value.
/// @return `+1.0f` or `-1.0f`.
[[nodiscard]] constexpr Float32 signNotZero(const Float32 value) noexcept
{
    return value >= 0.0f ? 1.0f : -1.0f;
}

}   // namespace detail

/// @brief Maps a unit vector onto the `[-1, 1]^2` octahedral square (Cigolle et al., JCGT 2014).
/// @details The sphere is projected onto the octahedron `|x| + |y| + |z| = 1`. The upper half (`z >= 0`) is kept
///          as is; the lower half is folded over the diagonals into the four outer triangles of the square. Every
///          direction gets a 2D coordinate with near-uniform precision, which is why two 16-bit values beat three.
/// @param[in] unitVector Direction to encode; must be non-zero (it does not need to be exactly unit length).
/// @return Octahedral coordinates in `[-1, 1]^2`.
[[nodiscard]] constexpr Vector2<Float32> encodeOctahedral(const Vector3<Float32>& unitVector) noexcept
{
    const Float32 invL1Norm = 1.0f / ((unitVector.x >= 0.0f ? unitVector.x : -unitVector.x) +
                                      (unitVector.y >= 0.0f ? unitVector.y : -unitVector.y) +
                                      (unitVector.z >= 0.0f ? unitVector.z : -unitVector.z));
    const Float32 px = unitVector.x * invL1Norm;
    const Float32 py = unitVector.y * invL1Norm;
    if (unitVector.z >= 0.0f)
    {
        return Vector2<Float32>{ px, py };
    }

    // Fold the lower hemisphere: reflect across the diagonal and keep the quadrant sign.
    return Vector2<Float32>{ (1.0f - (py >= 0.0f ? py : -py)) * detail::signNotZero(px),
                             (1.0f - (px >= 0.0f ? px : -px)) * detail::signNotZero(py) };
}

/// @brief Maps an octahedral `[-1, 1]^2` coordinate back to a unit vector.
/// @details Inverse of `encodeOctahedral()`: `z = 1 - |x| - |y|` is negative for the folded lower half, which is
///          unfolded before the result is normalized. Mirrored verbatim in the HLSL vertex decode.
/// @param[in] encoded Octahedral coordinates in `[-1, 1]^2`.
/// @return Unit-length direction.
[[nodiscard]] inline Vector3<Float32> decodeOctahedral(const Vector2<Float32>& encoded) noexcept
{
    const Float32 absX = encoded.x >= 0.0f ? encoded.x : -encoded.x;
    const Float32 absY = encoded.y >= 0.0f ? encoded.y : -encoded.y;
    Vector3<Float32> result{ encoded.x, encoded.y, 1.0f - absX - absY };
    if (result.z < 0.0f)
    {
        result.x = (1.0f - absY) * detail::signNotZero(encoded.x);
        result.y = (1.0f - absX) * detail::signNotZero(encoded.y);
    }

    result.normalize();
    return result;
}

/// @brief Encodes a unit vector to two `SNorm16` octahedral coordinates.
/// @details Angular error after a round trip stays below 0.01 degrees over the whole sphere.
/// @param[in] unitVector Direction to encode; must be non-zero.
/// @return Packed octahedral coordinates.
[[nodiscard]] constexpr Oct16 encodeOct16(const Vector3<Float32>& unitVector) noexcept
{
    const Vector2<Float32> encoded = encodeOctahedral(unitVector);
    return Oct16{ toSNorm<Int16>(encoded.x), toSNorm<Int16>(encoded.y) };
}

/// @brief Decodes two `SNorm16` octahedral coordinates to a unit vector.
/// @param[in] packed Packed octahedral coordinates.
/// @return Unit-length direction.
[[nodiscard]] inline Vector3<Float32> decodeOct16(const Oct16 packed) noexcept
{
    return decodeOctahedral(Vector2<Float32>{ fromSNorm(packed.x), fromSNorm(packed.y) });
}

}   // namespace gp::math
