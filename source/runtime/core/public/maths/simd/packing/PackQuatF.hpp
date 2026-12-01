// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "maths/simd/packing/PackVector4F.hpp"
#include "maths/simd/quat/QuatF.hpp"
#include "maths/simd/SimdArg.hpp"
#include "maths/simd/SimdConfig.hpp"
#include "maths/simd/SimdTypes.hpp"
#include "maths/simd/vector/Vector4F.hpp"

namespace gp::simd
{

/// @brief Packs a unit `QuatF` into 3 floats `[x, y, z]` after canonicalizing `w >= 0`.
/// @param[in] input Unit rotation quaternion.
/// @param[out] output Pointer to 3 writable `Float32` slots.
GP_FORCEINLINE void GP_SIMD_CALL quatPackXyz(QuatFArg input, gp::Float32* const output) noexcept
{
    const QuatF canonical = quatEnsurePositiveW(input);
    vectorStore3(quatToVector(canonical), output);
}

/// @brief Unpacks 3 floats `[x, y, z]` into a unit `QuatF` with reconstructed non-negative `[w]`.
/// @param[in] input Pointer to 3 readable `Float32` values.
/// @return Reconstructed `QuatF`.
[[nodiscard]] GP_FORCEINLINE QuatF GP_SIMD_CALL quatUnpackXyz(const gp::Float32* const input) noexcept
{
    return quatFromPositiveW(vectorLoad3(input));
}

/// @brief Packs a `QuatF` into four IEEE-754 binary16 half-floats.
/// @param[in] input Source quaternion.
/// @param[out] output Pointer to 4 writable `UInt16` slots.
GP_FORCEINLINE void GP_SIMD_CALL quatPackHalf(QuatFArg input, gp::UInt16* const output) noexcept
{
    vectorPackHalf(quatToVector(input), output);
}

/// @brief Unpacks four IEEE-754 binary16 half-floats into a `QuatF`.
/// @param[in] input Pointer to 4 readable `UInt16` values.
/// @return Unpacked `QuatF`.
[[nodiscard]] GP_FORCEINLINE QuatF GP_SIMD_CALL quatUnpackHalf(const gp::UInt16* const input) noexcept
{
    return vectorToQuat(vectorUnpackHalf(input));
}

}   // namespace gp::simd
