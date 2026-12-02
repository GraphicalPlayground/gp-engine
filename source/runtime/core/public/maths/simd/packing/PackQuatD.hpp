// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "maths/simd/quat/QuatD.hpp"
#include "maths/simd/SimdArg.hpp"
#include "maths/simd/SimdConfig.hpp"
#include "maths/simd/SimdTypes.hpp"
#include "maths/simd/vector/Vector4D.hpp"

namespace gp::simd
{

/// @brief Packs a unit `QuatD` into 3 doubles `[x, y, z]` after canonicalizing `w >= 0`.
/// @param[in] input Unit rotation quaternion.
/// @param[out] output Pointer to 3 writable `Float64` slots.
GP_FORCEINLINE void GP_SIMD_CALL quatPackXyz(QuatDArg input, gp::Float64* const output) noexcept
{
    const QuatD canonical = quatEnsurePositiveW(input);
    vectorStore3(quatToVector(canonical), output);
}

/// @brief Unpacks 3 doubles `[x, y, z]` into a unit `QuatD` with reconstructed non-negative `[w]`.
/// @param[in] input Pointer to 3 readable `Float64` values.
/// @return Reconstructed `QuatD`.
[[nodiscard]] GP_FORCEINLINE QuatD GP_SIMD_CALL quatUnpackXyz(const gp::Float64* const input) noexcept
{
    return quatFromPositiveW(vectorLoad3(input));
}

}   // namespace gp::simd
