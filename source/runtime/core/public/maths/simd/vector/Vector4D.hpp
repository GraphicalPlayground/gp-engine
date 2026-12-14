// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "maths/simd/mask/Mask4D.hpp"
#include "maths/simd/scalar/ScalarD.hpp"
#include "maths/simd/SimdArg.hpp"
#include "maths/simd/SimdConfig.hpp"
#include "maths/simd/SimdConstants.hpp"
#include "maths/simd/SimdMemory.hpp"   // IWYU pragma: keep
#include "maths/simd/SimdTypes.hpp"
#include "maths/simd/vector/VectorCommon.hpp"
#include "templates/NumericLimits.hpp"
#include <cmath>   // IWYU pragma: keep

namespace gp::simd
{

/// @brief Loads a `Vector4D` from an unaligned `Float4D` pointer.
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL vectorLoad(const Float4D* const input) noexcept
{
#if GP_SSE2_INTRINSICS
    return Vector4D{ _mm_loadu_pd(&input->x), _mm_loadu_pd(&input->z) };
#elif GP_WASM128_INTRINSICS
    return Vector4D{ wasm_v128_load(&input->x), wasm_v128_load(&input->z) };
#elif GP_NEON64_INTRINSICS
    return Vector4D{ vld1q_f64(&input->x), vld1q_f64(&input->z) };
#else
    return Vector4D{ input->x, input->y, input->z, input->w };
#endif
}

/// @brief Loads a `Vector4D` from an unaligned `Float3D` pointer (`[w] = 0.0`).
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL vectorLoad(const Float3D* const input) noexcept
{
    return vectorSet(input->x, input->y, input->z, 0.0);
}

/// @brief Loads a `Vector4D` from an unaligned `Float2D` pointer (`[zw] = 0.0`).
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL vectorLoad(const Float2D* const input) noexcept
{
    return vectorSet(input->x, input->y, 0.0, 0.0);
}

/// @brief Loads 4 unaligned `Float64` values into a `Vector4D`.
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL vectorLoad(const gp::Float64* const input) noexcept
{
#if GP_SSE2_INTRINSICS
    return Vector4D{ _mm_loadu_pd(input), _mm_loadu_pd(input + 2) };
#elif GP_WASM128_INTRINSICS
    return Vector4D{ wasm_v128_load(input), wasm_v128_load(input + 2) };
#elif GP_NEON64_INTRINSICS
    return Vector4D{ vld1q_f64(input), vld1q_f64(input + 2) };
#else
    return Vector4D{ input[0], input[1], input[2], input[3] };
#endif
}

/// @brief Loads 1 `Float64` into `[x]`, setting `[yzw] = 0.0`.
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL vectorLoad1(const gp::Float64* const input) noexcept
{
    return vectorSet(input[0], 0.0, 0.0, 0.0);
}

/// @brief Loads 2 `Float64` values into `[xy]`, setting `[zw] = 0.0`.
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL vectorLoad2(const gp::Float64* const input) noexcept
{
#if GP_SSE2_INTRINSICS
    return Vector4D{ _mm_loadu_pd(input), _mm_setzero_pd() };
#else
    return vectorSet(input[0], input[1], 0.0, 0.0);
#endif
}

/// @brief Loads 3 `Float64` values into `[xyz]`, setting `[w] = 0.0`.
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL vectorLoad3(const gp::Float64* const input) noexcept
{
    return vectorSet(input[0], input[1], input[2], 0.0);
}

/// @brief Stores all 4 lanes of a `Vector4D` to an unaligned `Float64` array.
GP_FORCEINLINE void GP_SIMD_CALL vectorStore(Vector4DArg input, gp::Float64* const output) noexcept
{
#if GP_SSE2_INTRINSICS
    _mm_storeu_pd(output, input.xy);
    _mm_storeu_pd(output + 2, input.zw);
#elif GP_WASM128_INTRINSICS
    wasm_v128_store(output, input.xy);
    wasm_v128_store(output + 2, input.zw);
#elif GP_NEON64_INTRINSICS
    vst1q_f64(output, input.xy);
    vst1q_f64(output + 2, input.zw);
#else
    output[0] = input.x;
    output[1] = input.y;
    output[2] = input.z;
    output[3] = input.w;
#endif
}

/// @brief Stores all 4 lanes of a `Vector4D` into a packed `Float4D`.
GP_FORCEINLINE void GP_SIMD_CALL vectorStore(Vector4DArg input, Float4D* const output) noexcept
{
    vectorStore(input, &output->x);
}

/// @brief Stores `[x]` of a `Vector4D` to memory.
GP_FORCEINLINE void GP_SIMD_CALL vectorStore1(Vector4DArg input, gp::Float64* const output) noexcept
{
#if GP_SSE2_INTRINSICS
    _mm_store_sd(output, input.xy);
#elif GP_WASM128_INTRINSICS
    output[0] = wasm_f64x2_extract_lane(input.xy, 0);
#elif GP_NEON64_INTRINSICS
    vst1q_lane_f64(output, input.xy, 0);
#else
    output[0] = input.x;
#endif
}

/// @brief Stores `[xy]` of a `Vector4D` to memory.
GP_FORCEINLINE void GP_SIMD_CALL vectorStore2(Vector4DArg input, gp::Float64* const output) noexcept
{
#if GP_SSE2_INTRINSICS
    _mm_storeu_pd(output, input.xy);
#elif GP_WASM128_INTRINSICS
    wasm_v128_store(output, input.xy);
#elif GP_NEON64_INTRINSICS
    vst1q_f64(output, input.xy);
#else
    output[0] = input.x;
    output[1] = input.y;
#endif
}

/// @brief Stores `[xy]` of a `Vector4D` into a packed `Float2D`.
GP_FORCEINLINE void GP_SIMD_CALL vectorStore2(Vector4DArg input, Float2D* const output) noexcept
{
    vectorStore2(input, &output->x);
}

/// @brief Stores `[xyz]` of a `Vector4D` to memory.
GP_FORCEINLINE void GP_SIMD_CALL vectorStore3(Vector4DArg input, gp::Float64* const output) noexcept
{
#if GP_SSE2_INTRINSICS
    _mm_storeu_pd(output, input.xy);
    _mm_store_sd(output + 2, input.zw);
#elif GP_WASM128_INTRINSICS
    wasm_v128_store(output, input.xy);
    output[2] = wasm_f64x2_extract_lane(input.zw, 0);
#elif GP_NEON64_INTRINSICS
    vst1q_f64(output, input.xy);
    vst1q_lane_f64(output + 2, input.zw, 0);
#else
    output[0] = input.x;
    output[1] = input.y;
    output[2] = input.z;
#endif
}

/// @brief Stores `[xyz]` of a `Vector4D` into a packed `Float3D`.
GP_FORCEINLINE void GP_SIMD_CALL vectorStore3(Vector4DArg input, Float3D* const output) noexcept
{
    vectorStore3(input, &output->x);
}

/// @brief Widening cast from `Vector4F` to `Vector4D`.
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL vectorCast(Vector4FArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return Vector4D{ _mm_cvtps_pd(input), _mm_cvtps_pd(_mm_movehl_ps(input, input)) };
#elif GP_WASM128_INTRINSICS
    return Vector4D{ wasm_f64x2_promote_low_f32x4(input),
                     wasm_f64x2_promote_low_f32x4(wasm_i32x4_shuffle(input, input, 2, 3, 2, 3)) };
#elif GP_NEON64_INTRINSICS
    return Vector4D{ vcvt_f64_f32(vget_low_f32(input)), vcvt_f64_f32(vget_high_f32(input)) };
#else
    return Vector4D{ static_cast<gp::Float64>(input.x),
                     static_cast<gp::Float64>(input.y),
                     static_cast<gp::Float64>(input.z),
                     static_cast<gp::Float64>(input.w) };
#endif
}

/// @brief Reinterprets a `QuatD` as a `Vector4D`.
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL quatToVector(QuatDArg input) noexcept
{
#if GP_SSE2_INTRINSICS || GP_NEON64_INTRINSICS || GP_WASM128_INTRINSICS
    return Vector4D{ input.xy, input.zw };
#else
    return Vector4D{ input.x, input.y, input.z, input.w };
#endif
}

/// @brief Returns the `[x]` lane of a `Vector4D`.
[[nodiscard]] GP_FORCEINLINE gp::Float64 GP_SIMD_CALL vectorGetX(Vector4DArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_cvtsd_f64(input.xy);
#elif GP_WASM128_INTRINSICS
    return wasm_f64x2_extract_lane(input.xy, 0);
#elif GP_NEON64_INTRINSICS
    return vgetq_lane_f64(input.xy, 0);
#else
    return input.x;
#endif
}

/// @brief Returns the `[y]` lane of a `Vector4D`.
[[nodiscard]] GP_FORCEINLINE gp::Float64 GP_SIMD_CALL vectorGetY(Vector4DArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_cvtsd_f64(_mm_shuffle_pd(input.xy, input.xy, 1));
#elif GP_WASM128_INTRINSICS
    return wasm_f64x2_extract_lane(input.xy, 1);
#elif GP_NEON64_INTRINSICS
    return vgetq_lane_f64(input.xy, 1);
#else
    return input.y;
#endif
}

/// @brief Returns the `[z]` lane of a `Vector4D`.
[[nodiscard]] GP_FORCEINLINE gp::Float64 GP_SIMD_CALL vectorGetZ(Vector4DArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_cvtsd_f64(input.zw);
#elif GP_WASM128_INTRINSICS
    return wasm_f64x2_extract_lane(input.zw, 0);
#elif GP_NEON64_INTRINSICS
    return vgetq_lane_f64(input.zw, 0);
#else
    return input.z;
#endif
}

/// @brief Returns the `[w]` lane of a `Vector4D`.
[[nodiscard]] GP_FORCEINLINE gp::Float64 GP_SIMD_CALL vectorGetW(Vector4DArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_cvtsd_f64(_mm_shuffle_pd(input.zw, input.zw, 1));
#elif GP_WASM128_INTRINSICS
    return wasm_f64x2_extract_lane(input.zw, 1);
#elif GP_NEON64_INTRINSICS
    return vgetq_lane_f64(input.zw, 1);
#else
    return input.w;
#endif
}

/// @brief Returns the `[x]` lane as `ScalarD`.
[[nodiscard]] GP_FORCEINLINE ScalarD GP_SIMD_CALL vectorGetXAsScalar(Vector4DArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return ScalarD{ input.xy };
#else
    return vectorGetX(input);
#endif
}

/// @brief Returns the `[y]` lane as `ScalarD`.
[[nodiscard]] GP_FORCEINLINE ScalarD GP_SIMD_CALL vectorGetYAsScalar(Vector4DArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return ScalarD{ _mm_shuffle_pd(input.xy, input.xy, 1) };
#else
    return vectorGetY(input);
#endif
}

/// @brief Returns the `[z]` lane as `ScalarD`.
[[nodiscard]] GP_FORCEINLINE ScalarD GP_SIMD_CALL vectorGetZAsScalar(Vector4DArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return ScalarD{ input.zw };
#else
    return vectorGetZ(input);
#endif
}

/// @brief Returns the `[w]` lane as `ScalarD`.
[[nodiscard]] GP_FORCEINLINE ScalarD GP_SIMD_CALL vectorGetWAsScalar(Vector4DArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return ScalarD{ _mm_shuffle_pd(input.zw, input.zw, 1) };
#else
    return vectorGetW(input);
#endif
}

/// @brief Extracts a compile-time selected component from a `Vector4D`.
template <Component4 InComponent>
[[nodiscard]] GP_FORCEINLINE gp::Float64 GP_SIMD_CALL vectorGetComponent(Vector4DArg input) noexcept
{
    if constexpr (InComponent == Component4::X)
    {
        return vectorGetX(input);
    }
    else if constexpr (InComponent == Component4::Y)
    {
        return vectorGetY(input);
    }
    else if constexpr (InComponent == Component4::Z)
    {
        return vectorGetZ(input);
    }
    else
    {
        return vectorGetW(input);
    }
}

/// @brief Replaces `[x]` of `input` with `laneValue`.
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL vectorSetX(Vector4DArg input, const gp::Float64 laneValue) noexcept
{
#if GP_SSE2_INTRINSICS
    return Vector4D{ _mm_move_sd(input.xy, _mm_set_sd(laneValue)), input.zw };
#elif GP_WASM128_INTRINSICS
    return Vector4D{ wasm_f64x2_replace_lane(input.xy, 0, laneValue), input.zw };
#elif GP_NEON64_INTRINSICS
    return Vector4D{ vsetq_lane_f64(laneValue, input.xy, 0), input.zw };
#else
    return Vector4D{ laneValue, input.y, input.z, input.w };
#endif
}

/// @brief Replaces `[y]` of `input` with `laneValue`.
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL vectorSetY(Vector4DArg input, const gp::Float64 laneValue) noexcept
{
#if GP_SSE2_INTRINSICS
    return Vector4D{ _mm_unpacklo_pd(input.xy, _mm_set_sd(laneValue)), input.zw };
#elif GP_WASM128_INTRINSICS
    return Vector4D{ wasm_f64x2_replace_lane(input.xy, 1, laneValue), input.zw };
#elif GP_NEON64_INTRINSICS
    return Vector4D{ vsetq_lane_f64(laneValue, input.xy, 1), input.zw };
#else
    return Vector4D{ input.x, laneValue, input.z, input.w };
#endif
}

/// @brief Replaces `[z]` of `input` with `laneValue`.
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL vectorSetZ(Vector4DArg input, const gp::Float64 laneValue) noexcept
{
#if GP_SSE2_INTRINSICS
    return Vector4D{ input.xy, _mm_move_sd(input.zw, _mm_set_sd(laneValue)) };
#elif GP_WASM128_INTRINSICS
    return Vector4D{ input.xy, wasm_f64x2_replace_lane(input.zw, 0, laneValue) };
#elif GP_NEON64_INTRINSICS
    return Vector4D{ input.xy, vsetq_lane_f64(laneValue, input.zw, 0) };
#else
    return Vector4D{ input.x, input.y, laneValue, input.w };
#endif
}

/// @brief Replaces `[w]` of `input` with `laneValue`.
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL vectorSetW(Vector4DArg input, const gp::Float64 laneValue) noexcept
{
#if GP_SSE2_INTRINSICS
    return Vector4D{ input.xy, _mm_unpacklo_pd(input.zw, _mm_set_sd(laneValue)) };
#elif GP_WASM128_INTRINSICS
    return Vector4D{ input.xy, wasm_f64x2_replace_lane(input.zw, 1, laneValue) };
#elif GP_NEON64_INTRINSICS
    return Vector4D{ input.xy, vsetq_lane_f64(laneValue, input.zw, 1) };
#else
    return Vector4D{ input.x, input.y, input.z, laneValue };
#endif
}

/// @brief Replicates lane `[x]` across all four lanes.
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL vectorDupX(Vector4DArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    const __m128d xx = _mm_shuffle_pd(input.xy, input.xy, 0);
    return Vector4D{ xx, xx };
#elif GP_WASM128_INTRINSICS
    const v128_t xx = wasm_i64x2_shuffle(input.xy, input.xy, 0, 0);
    return Vector4D{ xx, xx };
#elif GP_NEON64_INTRINSICS
    const float64x2_t xx = vdupq_laneq_f64(input.xy, 0);
    return Vector4D{ xx, xx };
#else
    return Vector4D{ input.x, input.x, input.x, input.x };
#endif
}

/// @brief Replicates lane `[y]` across all four lanes.
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL vectorDupY(Vector4DArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    const __m128d yy = _mm_shuffle_pd(input.xy, input.xy, 3);
    return Vector4D{ yy, yy };
#elif GP_WASM128_INTRINSICS
    const v128_t yy = wasm_i64x2_shuffle(input.xy, input.xy, 1, 1);
    return Vector4D{ yy, yy };
#elif GP_NEON64_INTRINSICS
    const float64x2_t yy = vdupq_laneq_f64(input.xy, 1);
    return Vector4D{ yy, yy };
#else
    return Vector4D{ input.y, input.y, input.y, input.y };
#endif
}

/// @brief Replicates lane `[z]` across all four lanes.
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL vectorDupZ(Vector4DArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    const __m128d zz = _mm_shuffle_pd(input.zw, input.zw, 0);
    return Vector4D{ zz, zz };
#elif GP_WASM128_INTRINSICS
    const v128_t zz = wasm_i64x2_shuffle(input.zw, input.zw, 0, 0);
    return Vector4D{ zz, zz };
#elif GP_NEON64_INTRINSICS
    const float64x2_t zz = vdupq_laneq_f64(input.zw, 0);
    return Vector4D{ zz, zz };
#else
    return Vector4D{ input.z, input.z, input.z, input.z };
#endif
}

/// @brief Replicates lane `[w]` across all four lanes.
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL vectorDupW(Vector4DArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    const __m128d ww = _mm_shuffle_pd(input.zw, input.zw, 3);
    return Vector4D{ ww, ww };
#elif GP_WASM128_INTRINSICS
    const v128_t ww = wasm_i64x2_shuffle(input.zw, input.zw, 1, 1);
    return Vector4D{ ww, ww };
#elif GP_NEON64_INTRINSICS
    const float64x2_t ww = vdupq_laneq_f64(input.zw, 1);
    return Vector4D{ ww, ww };
#else
    return Vector4D{ input.w, input.w, input.w, input.w };
#endif
}

namespace detail
{

#if GP_SSE2_INTRINSICS
template <Mix4 InLane>
[[nodiscard]] GP_FORCEINLINE __m128d GP_SIMD_CALL selectHalfD(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
    if constexpr (InLane == Mix4::X || InLane == Mix4::Y)
    {
        return lhs.xy;
    }
    else if constexpr (InLane == Mix4::Z || InLane == Mix4::W)
    {
        return lhs.zw;
    }
    else if constexpr (InLane == Mix4::A || InLane == Mix4::B)
    {
        return rhs.xy;
    }
    else
    {
        return rhs.zw;
    }
}
#endif

}   // namespace detail

/// @brief Permutes and mixes lanes from two `Vector4D` inputs at compile time.
template <Mix4 InComp0, Mix4 InComp1, Mix4 InComp2, Mix4 InComp3>
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL vectorMix(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    constexpr int sel0 = static_cast<int>(detail::mixToLaneIndex(InComp0) & 1u);
    constexpr int sel1 = static_cast<int>(detail::mixToLaneIndex(InComp1) & 1u);
    constexpr int sel2 = static_cast<int>(detail::mixToLaneIndex(InComp2) & 1u);
    constexpr int sel3 = static_cast<int>(detail::mixToLaneIndex(InComp3) & 1u);

    const __m128d outXY = _mm_shuffle_pd(
        detail::selectHalfD<InComp0>(lhs, rhs), detail::selectHalfD<InComp1>(lhs, rhs), (sel1 << 1) | sel0
    );
    const __m128d outZW = _mm_shuffle_pd(
        detail::selectHalfD<InComp2>(lhs, rhs), detail::selectHalfD<InComp3>(lhs, rhs), (sel3 << 1) | sel2
    );
    return Vector4D{ outXY, outZW };
#else
    const gp::Float64 x = detail::isMixXYZW(InComp0) ? vectorGetComponent<detail::mixToComponent(InComp0)>(lhs)
                                                     : vectorGetComponent<detail::mixToComponent(InComp0)>(rhs);
    const gp::Float64 y = detail::isMixXYZW(InComp1) ? vectorGetComponent<detail::mixToComponent(InComp1)>(lhs)
                                                     : vectorGetComponent<detail::mixToComponent(InComp1)>(rhs);
    const gp::Float64 z = detail::isMixXYZW(InComp2) ? vectorGetComponent<detail::mixToComponent(InComp2)>(lhs)
                                                     : vectorGetComponent<detail::mixToComponent(InComp2)>(rhs);
    const gp::Float64 w = detail::isMixXYZW(InComp3) ? vectorGetComponent<detail::mixToComponent(InComp3)>(lhs)
                                                     : vectorGetComponent<detail::mixToComponent(InComp3)>(rhs);
    return vectorSet(x, y, z, w);
#endif
}

/// @brief Component-wise addition (`lhs + rhs`).
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL vectorAdd(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    return Vector4D{ _mm_add_pd(lhs.xy, rhs.xy), _mm_add_pd(lhs.zw, rhs.zw) };
#elif GP_WASM128_INTRINSICS
    return Vector4D{ wasm_f64x2_add(lhs.xy, rhs.xy), wasm_f64x2_add(lhs.zw, rhs.zw) };
#elif GP_NEON64_INTRINSICS
    return Vector4D{ vaddq_f64(lhs.xy, rhs.xy), vaddq_f64(lhs.zw, rhs.zw) };
#else
    return Vector4D{ lhs.x + rhs.x, lhs.y + rhs.y, lhs.z + rhs.z, lhs.w + rhs.w };
#endif
}

/// @brief Component-wise subtraction (`lhs - rhs`).
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL vectorSub(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    return Vector4D{ _mm_sub_pd(lhs.xy, rhs.xy), _mm_sub_pd(lhs.zw, rhs.zw) };
#elif GP_WASM128_INTRINSICS
    return Vector4D{ wasm_f64x2_sub(lhs.xy, rhs.xy), wasm_f64x2_sub(lhs.zw, rhs.zw) };
#elif GP_NEON64_INTRINSICS
    return Vector4D{ vsubq_f64(lhs.xy, rhs.xy), vsubq_f64(lhs.zw, rhs.zw) };
#else
    return Vector4D{ lhs.x - rhs.x, lhs.y - rhs.y, lhs.z - rhs.z, lhs.w - rhs.w };
#endif
}

/// @brief Component-wise multiplication (`lhs * rhs`).
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL vectorMul(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    return Vector4D{ _mm_mul_pd(lhs.xy, rhs.xy), _mm_mul_pd(lhs.zw, rhs.zw) };
#elif GP_WASM128_INTRINSICS
    return Vector4D{ wasm_f64x2_mul(lhs.xy, rhs.xy), wasm_f64x2_mul(lhs.zw, rhs.zw) };
#elif GP_NEON64_INTRINSICS
    return Vector4D{ vmulq_f64(lhs.xy, rhs.xy), vmulq_f64(lhs.zw, rhs.zw) };
#else
    return Vector4D{ lhs.x * rhs.x, lhs.y * rhs.y, lhs.z * rhs.z, lhs.w * rhs.w };
#endif
}

/// @brief Multiplies all lanes of `lhs` by scalar `rhs`.
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL vectorMul(Vector4DArg lhs, const gp::Float64 rhs) noexcept
{
    return vectorMul(lhs, vectorSet(rhs));
}

#if GP_SSE2_INTRINSICS
/// @brief Multiplies all lanes of `lhs` by `ScalarD`.
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL vectorMul(Vector4DArg lhs, ScalarDArg rhs) noexcept
{
    return vectorMul(lhs, vectorSet(rhs));
}
#endif

/// @brief Component-wise multiply-add: `(v0 * v1) + v2`.
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL vectorMulAdd(Vector4DArg v0, Vector4DArg v1, Vector4DArg v2) noexcept
{
#if GP_FMA_INTRINSICS
    return Vector4D{ _mm_fmadd_pd(v0.xy, v1.xy, v2.xy), _mm_fmadd_pd(v0.zw, v1.zw, v2.zw) };
#elif GP_SSE2_INTRINSICS
    return Vector4D{ _mm_add_pd(_mm_mul_pd(v0.xy, v1.xy), v2.xy), _mm_add_pd(_mm_mul_pd(v0.zw, v1.zw), v2.zw) };
#elif GP_WASM128_INTRINSICS
    return Vector4D{ wasm_f64x2_add(wasm_f64x2_mul(v0.xy, v1.xy), v2.xy),
                     wasm_f64x2_add(wasm_f64x2_mul(v0.zw, v1.zw), v2.zw) };
#elif GP_NEON64_INTRINSICS
    return Vector4D{ vfmaq_f64(v2.xy, v0.xy, v1.xy), vfmaq_f64(v2.zw, v0.zw, v1.zw) };
#else
    return Vector4D{ (v0.x * v1.x) + v2.x, (v0.y * v1.y) + v2.y, (v0.z * v1.z) + v2.z, (v0.w * v1.w) + v2.w };
#endif
}

/// @brief Scalar multiply-add: `(v0 * s1) + v2`.
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL
    vectorMulAdd(Vector4DArg v0, const gp::Float64 s1, Vector4DArg v2) noexcept
{
    return vectorMulAdd(v0, vectorSet(s1), v2);
}

/// @brief Component-wise negative multiply-subtract: `v2 - (v0 * v1)`.
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL
    vectorNegMulSub(Vector4DArg v0, Vector4DArg v1, Vector4DArg v2) noexcept
{
#if GP_FMA_INTRINSICS
    return Vector4D{ _mm_fnmadd_pd(v0.xy, v1.xy, v2.xy), _mm_fnmadd_pd(v0.zw, v1.zw, v2.zw) };
#elif GP_SSE2_INTRINSICS
    return Vector4D{ _mm_sub_pd(v2.xy, _mm_mul_pd(v0.xy, v1.xy)), _mm_sub_pd(v2.zw, _mm_mul_pd(v0.zw, v1.zw)) };
#elif GP_WASM128_INTRINSICS
    return Vector4D{ wasm_f64x2_sub(v2.xy, wasm_f64x2_mul(v0.xy, v1.xy)),
                     wasm_f64x2_sub(v2.zw, wasm_f64x2_mul(v0.zw, v1.zw)) };
#elif GP_NEON64_INTRINSICS
    return Vector4D{ vfmsq_f64(v2.xy, v0.xy, v1.xy), vfmsq_f64(v2.zw, v0.zw, v1.zw) };
#else
    return Vector4D{ v2.x - (v0.x * v1.x), v2.y - (v0.y * v1.y), v2.z - (v0.z * v1.z), v2.w - (v0.w * v1.w) };
#endif
}

/// @brief Scalar negative multiply-subtract: `v2 - (v0 * s1)`.
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL
    vectorNegMulSub(Vector4DArg v0, const gp::Float64 s1, Vector4DArg v2) noexcept
{
    return vectorNegMulSub(v0, vectorSet(s1), v2);
}

/// @brief Component-wise division (`lhs / rhs`).
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL vectorDiv(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    return Vector4D{ _mm_div_pd(lhs.xy, rhs.xy), _mm_div_pd(lhs.zw, rhs.zw) };
#elif GP_WASM128_INTRINSICS
    return Vector4D{ wasm_f64x2_div(lhs.xy, rhs.xy), wasm_f64x2_div(lhs.zw, rhs.zw) };
#elif GP_NEON64_INTRINSICS
    return Vector4D{ vdivq_f64(lhs.xy, rhs.xy), vdivq_f64(lhs.zw, rhs.zw) };
#else
    return Vector4D{ lhs.x / rhs.x, lhs.y / rhs.y, lhs.z / rhs.z, lhs.w / rhs.w };
#endif
}

/// @brief Component-wise negation (`-input`).
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL vectorNeg(Vector4DArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    const __m128d signMask = _mm_set1_pd(-0.0);
    return Vector4D{ _mm_xor_pd(input.xy, signMask), _mm_xor_pd(input.zw, signMask) };
#elif GP_WASM128_INTRINSICS
    return Vector4D{ wasm_f64x2_neg(input.xy), wasm_f64x2_neg(input.zw) };
#elif GP_NEON64_INTRINSICS
    return Vector4D{ vnegq_f64(input.xy), vnegq_f64(input.zw) };
#else
    return Vector4D{ -input.x, -input.y, -input.z, -input.w };
#endif
}

/// @brief Component-wise absolute value (`abs(input)`).
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL vectorAbs(Vector4DArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    const __m128d absMask = _mm_castsi128_pd(_mm_set1_epi64x(static_cast<gp::Int64>(constants::kAbsMaskD)));
    return Vector4D{ _mm_and_pd(input.xy, absMask), _mm_and_pd(input.zw, absMask) };
#elif GP_WASM128_INTRINSICS
    return Vector4D{ wasm_f64x2_abs(input.xy), wasm_f64x2_abs(input.zw) };
#elif GP_NEON64_INTRINSICS
    return Vector4D{ vabsq_f64(input.xy), vabsq_f64(input.zw) };
#else
    return Vector4D{ scalarAbs(input.x), scalarAbs(input.y), scalarAbs(input.z), scalarAbs(input.w) };
#endif
}

/// @brief Component-wise reciprocal (`1.0 / input`).
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL vectorReciprocal(Vector4DArg input) noexcept
{
    return vectorDiv(vectorSet(1.0), input);
}

/// @brief Component-wise square root (`sqrt(input)`).
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL vectorSqrt(Vector4DArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return Vector4D{ _mm_sqrt_pd(input.xy), _mm_sqrt_pd(input.zw) };
#elif GP_WASM128_INTRINSICS
    return Vector4D{ wasm_f64x2_sqrt(input.xy), wasm_f64x2_sqrt(input.zw) };
#elif GP_NEON64_INTRINSICS
    return Vector4D{ vsqrtq_f64(input.xy), vsqrtq_f64(input.zw) };
#else
    return Vector4D{ scalarSqrt(input.x), scalarSqrt(input.y), scalarSqrt(input.z), scalarSqrt(input.w) };
#endif
}

/// @brief Component-wise reciprocal square root (`1.0 / sqrt(input)`).
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL vectorSqrtReciprocal(Vector4DArg input) noexcept
{
    return vectorDiv(vectorSet(1.0), vectorSqrt(input));
}

/// @brief Per-lane bitwise AND of a `Vector4D` and a `Mask4D`.
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL vectorAnd(Vector4DArg lhs, Mask4DArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    return Vector4D{ _mm_and_pd(lhs.xy, rhs.xy), _mm_and_pd(lhs.zw, rhs.zw) };
#elif GP_WASM128_INTRINSICS
    return Vector4D{ wasm_v128_and(lhs.xy, rhs.xy), wasm_v128_and(lhs.zw, rhs.zw) };
#elif GP_NEON64_INTRINSICS
    return Vector4D{ vreinterpretq_f64_u64(vandq_u64(vreinterpretq_u64_f64(lhs.xy), rhs.xy)),
                     vreinterpretq_f64_u64(vandq_u64(vreinterpretq_u64_f64(lhs.zw), rhs.zw)) };
#else
    return Vector4D{ bitCast<gp::Float64>(bitCast<gp::UInt64>(lhs.x) & rhs.x),
                     bitCast<gp::Float64>(bitCast<gp::UInt64>(lhs.y) & rhs.y),
                     bitCast<gp::Float64>(bitCast<gp::UInt64>(lhs.z) & rhs.z),
                     bitCast<gp::Float64>(bitCast<gp::UInt64>(lhs.w) & rhs.w) };
#endif
}

/// @brief Per-lane bitwise OR of a `Vector4D` and a `Mask4D`.
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL vectorOr(Vector4DArg lhs, Mask4DArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    return Vector4D{ _mm_or_pd(lhs.xy, rhs.xy), _mm_or_pd(lhs.zw, rhs.zw) };
#elif GP_WASM128_INTRINSICS
    return Vector4D{ wasm_v128_or(lhs.xy, rhs.xy), wasm_v128_or(lhs.zw, rhs.zw) };
#elif GP_NEON64_INTRINSICS
    return Vector4D{ vreinterpretq_f64_u64(vorrq_u64(vreinterpretq_u64_f64(lhs.xy), rhs.xy)),
                     vreinterpretq_f64_u64(vorrq_u64(vreinterpretq_u64_f64(lhs.zw), rhs.zw)) };
#else
    return Vector4D{ bitCast<gp::Float64>(bitCast<gp::UInt64>(lhs.x) | rhs.x),
                     bitCast<gp::Float64>(bitCast<gp::UInt64>(lhs.y) | rhs.y),
                     bitCast<gp::Float64>(bitCast<gp::UInt64>(lhs.z) | rhs.z),
                     bitCast<gp::Float64>(bitCast<gp::UInt64>(lhs.w) | rhs.w) };
#endif
}

/// @brief Per-lane bitwise XOR of a `Vector4D` and a `Mask4D`.
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL vectorXor(Vector4DArg lhs, Mask4DArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    return Vector4D{ _mm_xor_pd(lhs.xy, rhs.xy), _mm_xor_pd(lhs.zw, rhs.zw) };
#elif GP_WASM128_INTRINSICS
    return Vector4D{ wasm_v128_xor(lhs.xy, rhs.xy), wasm_v128_xor(lhs.zw, rhs.zw) };
#elif GP_NEON64_INTRINSICS
    return Vector4D{ vreinterpretq_f64_u64(veorq_u64(vreinterpretq_u64_f64(lhs.xy), rhs.xy)),
                     vreinterpretq_f64_u64(veorq_u64(vreinterpretq_u64_f64(lhs.zw), rhs.zw)) };
#else
    return Vector4D{ bitCast<gp::Float64>(bitCast<gp::UInt64>(lhs.x) ^ rhs.x),
                     bitCast<gp::Float64>(bitCast<gp::UInt64>(lhs.y) ^ rhs.y),
                     bitCast<gp::Float64>(bitCast<gp::UInt64>(lhs.z) ^ rhs.z),
                     bitCast<gp::Float64>(bitCast<gp::UInt64>(lhs.w) ^ rhs.w) };
#endif
}

/// @brief Per-lane selection: `mask != 0 ? ifTrue : ifFalse`.
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL
    vectorSelect(Mask4DArg mask, Vector4DArg ifTrue, Vector4DArg ifFalse) noexcept
{
#if GP_SSE2_INTRINSICS || GP_WASM128_INTRINSICS || GP_NEON64_INTRINSICS
    return Vector4D{ detail::selectF64x2(mask.xy, ifTrue.xy, ifFalse.xy),
                     detail::selectF64x2(mask.zw, ifTrue.zw, ifFalse.zw) };
#else
    return Vector4D{ mask.x != 0ull ? ifTrue.x : ifFalse.x,
                     mask.y != 0ull ? ifTrue.y : ifFalse.y,
                     mask.z != 0ull ? ifTrue.z : ifFalse.z,
                     mask.w != 0ull ? ifTrue.w : ifFalse.w };
#endif
}

/// @brief Returns `1.0` for non-negative lanes and `-1.0` for negative lanes.
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL vectorSign(Vector4DArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    const __m128d signMask = _mm_set1_pd(-0.0);
    const __m128d one = _mm_set1_pd(1.0);
    return Vector4D{ _mm_or_pd(_mm_and_pd(input.xy, signMask), one), _mm_or_pd(_mm_and_pd(input.zw, signMask), one) };
#else
    return vectorSet(
        std::copysign(1.0, vectorGetX(input)),
        std::copysign(1.0, vectorGetY(input)),
        std::copysign(1.0, vectorGetZ(input)),
        std::copysign(1.0, vectorGetW(input))
    );
#endif
}

/// @brief Copies the sign bit of `signSource` onto the magnitude of `magnitude`.
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL
    vectorCopySign(Vector4DArg magnitude, Vector4DArg signSource) noexcept
{
#if GP_SSE2_INTRINSICS
    const __m128d signMask = _mm_set1_pd(-0.0);
    return Vector4D{ _mm_or_pd(_mm_andnot_pd(signMask, magnitude.xy), _mm_and_pd(signMask, signSource.xy)),
                     _mm_or_pd(_mm_andnot_pd(signMask, magnitude.zw), _mm_and_pd(signMask, signSource.zw)) };
#else
    return vectorSet(
        std::copysign(vectorGetX(magnitude), vectorGetX(signSource)),
        std::copysign(vectorGetY(magnitude), vectorGetY(signSource)),
        std::copysign(vectorGetZ(magnitude), vectorGetZ(signSource)),
        std::copysign(vectorGetW(magnitude), vectorGetW(signSource))
    );
#endif
}

/// @brief Component-wise minimum (`rhs < lhs ? rhs : lhs`).
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL vectorMin(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    return Vector4D{ _mm_min_pd(rhs.xy, lhs.xy), _mm_min_pd(rhs.zw, lhs.zw) };
#elif GP_WASM128_INTRINSICS
    return Vector4D{ wasm_f64x2_pmin(lhs.xy, rhs.xy), wasm_f64x2_pmin(lhs.zw, rhs.zw) };
#elif GP_NEON64_INTRINSICS
    return Vector4D{ vbslq_f64(vcltq_f64(rhs.xy, lhs.xy), rhs.xy, lhs.xy),
                     vbslq_f64(vcltq_f64(rhs.zw, lhs.zw), rhs.zw, lhs.zw) };
#else
    return Vector4D{
        scalarMin(lhs.x, rhs.x), scalarMin(lhs.y, rhs.y), scalarMin(lhs.z, rhs.z), scalarMin(lhs.w, rhs.w)
    };
#endif
}

/// @brief Component-wise maximum (`lhs < rhs ? rhs : lhs`).
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL vectorMax(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    return Vector4D{ _mm_max_pd(rhs.xy, lhs.xy), _mm_max_pd(rhs.zw, lhs.zw) };
#elif GP_WASM128_INTRINSICS
    return Vector4D{ wasm_f64x2_pmax(lhs.xy, rhs.xy), wasm_f64x2_pmax(lhs.zw, rhs.zw) };
#elif GP_NEON64_INTRINSICS
    return Vector4D{ vbslq_f64(vcltq_f64(lhs.xy, rhs.xy), rhs.xy, lhs.xy),
                     vbslq_f64(vcltq_f64(lhs.zw, rhs.zw), rhs.zw, lhs.zw) };
#else
    return Vector4D{
        scalarMax(lhs.x, rhs.x), scalarMax(lhs.y, rhs.y), scalarMax(lhs.z, rhs.z), scalarMax(lhs.w, rhs.w)
    };
#endif
}

/// @brief Returns the smallest component across all 4 lanes.
[[nodiscard]] GP_FORCEINLINE gp::Float64 GP_SIMD_CALL vectorGetMinComponent(Vector4DArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    const __m128d xzYw = _mm_min_pd(input.zw, input.xy);
    const __m128d yw = _mm_shuffle_pd(xzYw, xzYw, 1);
    return _mm_cvtsd_f64(_mm_min_pd(yw, xzYw));
#else
    return scalarMin(scalarMin(vectorGetX(input), vectorGetZ(input)), scalarMin(vectorGetY(input), vectorGetW(input)));
#endif
}

/// @brief Returns the largest component across all 4 lanes.
[[nodiscard]] GP_FORCEINLINE gp::Float64 GP_SIMD_CALL vectorGetMaxComponent(Vector4DArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    const __m128d xzYw = _mm_max_pd(input.zw, input.xy);
    const __m128d yw = _mm_shuffle_pd(xzYw, xzYw, 1);
    return _mm_cvtsd_f64(_mm_max_pd(yw, xzYw));
#else
    return scalarMax(scalarMax(vectorGetX(input), vectorGetZ(input)), scalarMax(vectorGetY(input), vectorGetW(input)));
#endif
}

/// @brief Clamps each lane of `input` to `[minVal, maxVal]`.
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL
    vectorClamp(Vector4DArg input, Vector4DArg minVal, Vector4DArg maxVal) noexcept
{
    return vectorMin(vectorMax(input, minVal), maxVal);
}

/// @brief Component-wise floor.
[[nodiscard]] inline Vector4D GP_SIMD_CALL vectorFloor(Vector4DArg input) noexcept
{
#if GP_SSE4_INTRINSICS
    return Vector4D{ _mm_floor_pd(input.xy), _mm_floor_pd(input.zw) };
#elif GP_WASM128_INTRINSICS
    return Vector4D{ wasm_f64x2_floor(input.xy), wasm_f64x2_floor(input.zw) };
#elif GP_NEON64_INTRINSICS
    return Vector4D{ vrndmq_f64(input.xy), vrndmq_f64(input.zw) };
#else
    return vectorSet(
        scalarFloor(vectorGetX(input)),
        scalarFloor(vectorGetY(input)),
        scalarFloor(vectorGetZ(input)),
        scalarFloor(vectorGetW(input))
    );
#endif
}

/// @brief Component-wise ceil.
[[nodiscard]] inline Vector4D GP_SIMD_CALL vectorCeil(Vector4DArg input) noexcept
{
#if GP_SSE4_INTRINSICS
    return Vector4D{ _mm_ceil_pd(input.xy), _mm_ceil_pd(input.zw) };
#elif GP_WASM128_INTRINSICS
    return Vector4D{ wasm_f64x2_ceil(input.xy), wasm_f64x2_ceil(input.zw) };
#elif GP_NEON64_INTRINSICS
    return Vector4D{ vrndpq_f64(input.xy), vrndpq_f64(input.zw) };
#else
    return vectorSet(
        scalarCeil(vectorGetX(input)),
        scalarCeil(vectorGetY(input)),
        scalarCeil(vectorGetZ(input)),
        scalarCeil(vectorGetW(input))
    );
#endif
}

/// @brief Component-wise symmetric rounding (ties away from zero).
[[nodiscard]] inline Vector4D GP_SIMD_CALL vectorRoundSymmetric(Vector4DArg input) noexcept
{
#if GP_NEON64_INTRINSICS
    return Vector4D{ vrndaq_f64(input.xy), vrndaq_f64(input.zw) };
#else
    return vectorSet(
        scalarRoundSymmetric(vectorGetX(input)),
        scalarRoundSymmetric(vectorGetY(input)),
        scalarRoundSymmetric(vectorGetZ(input)),
        scalarRoundSymmetric(vectorGetW(input))
    );
#endif
}

/// @brief Component-wise banker's rounding (ties to even).
[[nodiscard]] inline Vector4D GP_SIMD_CALL vectorRoundBankers(Vector4DArg input) noexcept
{
#if GP_SSE4_INTRINSICS
    return Vector4D{ _mm_round_pd(input.xy, _MM_FROUND_TO_NEAREST_INT | _MM_FROUND_NO_EXC),
                     _mm_round_pd(input.zw, _MM_FROUND_TO_NEAREST_INT | _MM_FROUND_NO_EXC) };
#elif GP_WASM128_INTRINSICS
    return Vector4D{ wasm_f64x2_nearest(input.xy), wasm_f64x2_nearest(input.zw) };
#elif GP_NEON64_INTRINSICS
    return Vector4D{ vrndnq_f64(input.xy), vrndnq_f64(input.zw) };
#else
    return vectorSet(
        scalarRoundBankers(vectorGetX(input)),
        scalarRoundBankers(vectorGetY(input)),
        scalarRoundBankers(vectorGetZ(input)),
        scalarRoundBankers(vectorGetW(input))
    );
#endif
}

/// @brief Component-wise fractional part (`input - floor(input)`).
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL vectorFraction(Vector4DArg input) noexcept
{
    return vectorSub(input, vectorFloor(input));
}

/// @brief Component-wise linear interpolation.
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL
    vectorLerp(Vector4DArg start, Vector4DArg end, const gp::Float64 alpha) noexcept
{
    return vectorMulAdd(end, alpha, vectorNegMulSub(start, alpha, start));
}

/// @brief Per-lane linear interpolation with a vector `alpha`.
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL
    vectorLerp(Vector4DArg start, Vector4DArg end, Vector4DArg alpha) noexcept
{
    return vectorMulAdd(end, alpha, vectorNegMulSub(start, alpha, start));
}

/// @brief 4D dot product returned broadcast across all four lanes of a `Vector4D`.
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL vectorDotAsVector(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    const __m128d sum2 = _mm_add_pd(_mm_mul_pd(lhs.xy, rhs.xy), _mm_mul_pd(lhs.zw, rhs.zw));
    const __m128d res = _mm_add_pd(sum2, _mm_shuffle_pd(sum2, sum2, 1));
    return Vector4D{ res, res };
#elif GP_NEON64_INTRINSICS
    const float64x2_t sum2 = vfmaq_f64(vmulq_f64(lhs.xy, rhs.xy), lhs.zw, rhs.zw);
    const float64x2_t res = vdupq_n_f64(vaddvq_f64(sum2));
    return Vector4D{ res, res };
#else
    const gp::Float64 d = (vectorGetX(lhs) * vectorGetX(rhs)) + (vectorGetY(lhs) * vectorGetY(rhs)) +
                          (vectorGetZ(lhs) * vectorGetZ(rhs)) + (vectorGetW(lhs) * vectorGetW(rhs));
    return vectorSet(d);
#endif
}

/// @brief 4D dot product returned as `ScalarD`.
[[nodiscard]] GP_FORCEINLINE ScalarD GP_SIMD_CALL vectorDotAsScalar(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
    return vectorGetXAsScalar(vectorDotAsVector(lhs, rhs));
}

/// @brief 4D dot product returned as `Float64`.
[[nodiscard]] GP_FORCEINLINE gp::Float64 GP_SIMD_CALL vectorDot(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
    return vectorGetX(vectorDotAsVector(lhs, rhs));
}

/// @brief 3D dot product (`[xyz]` only) returned broadcast across all four lanes.
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL vectorDot3AsVector(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    const __m128d xy = _mm_mul_pd(lhs.xy, rhs.xy);
    const __m128d zz = _mm_mul_sd(lhs.zw, rhs.zw);
    const __m128d sum = _mm_add_sd(_mm_add_sd(xy, _mm_shuffle_pd(xy, xy, 1)), zz);
    const __m128d splat = _mm_shuffle_pd(sum, sum, 0);
    return Vector4D{ splat, splat };
#else
    const gp::Float64 d =
        (vectorGetX(lhs) * vectorGetX(rhs)) + (vectorGetY(lhs) * vectorGetY(rhs)) + (vectorGetZ(lhs) * vectorGetZ(rhs));
    return vectorSet(d);
#endif
}

/// @brief 3D dot product returned as `ScalarD`.
[[nodiscard]] GP_FORCEINLINE ScalarD GP_SIMD_CALL vectorDot3AsScalar(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
    return vectorGetXAsScalar(vectorDot3AsVector(lhs, rhs));
}

/// @brief 3D dot product returned as `Float64`.
[[nodiscard]] GP_FORCEINLINE gp::Float64 GP_SIMD_CALL vectorDot3(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
    return vectorGetX(vectorDot3AsVector(lhs, rhs));
}

/// @brief 2D dot product (`[xy]` only) returned broadcast across all four lanes.
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL vectorDot2AsVector(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    const __m128d xy = _mm_mul_pd(lhs.xy, rhs.xy);
    const __m128d res = _mm_add_pd(xy, _mm_shuffle_pd(xy, xy, 1));
    return Vector4D{ res, res };
#else
    const gp::Float64 d = (vectorGetX(lhs) * vectorGetX(rhs)) + (vectorGetY(lhs) * vectorGetY(rhs));
    return vectorSet(d);
#endif
}

/// @brief 2D dot product returned as `Float64`.
[[nodiscard]] GP_FORCEINLINE gp::Float64 GP_SIMD_CALL vectorDot2(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
    return vectorGetX(vectorDot2AsVector(lhs, rhs));
}

/// @brief 3D cross product of `[xyz]` (`[w] = 0.0`).
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL vectorCross3(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
    const Vector4D lhsYZX = vectorMix<Mix4::Y, Mix4::Z, Mix4::X, Mix4::W>(lhs, lhs);
    const Vector4D rhsYZX = vectorMix<Mix4::Y, Mix4::Z, Mix4::X, Mix4::W>(rhs, rhs);
    const Vector4D tmp = vectorSub(vectorMul(lhs, rhsYZX), vectorMul(lhsYZX, rhs));
    return vectorSetW(vectorMix<Mix4::Y, Mix4::Z, Mix4::X, Mix4::W>(tmp, tmp), 0.0);
}

/// @brief 4D squared length.
[[nodiscard]] GP_FORCEINLINE gp::Float64 GP_SIMD_CALL vectorLengthSquared(Vector4DArg input) noexcept
{
    return vectorDot(input, input);
}

/// @brief 3D squared length.
[[nodiscard]] GP_FORCEINLINE gp::Float64 GP_SIMD_CALL vectorLengthSquared3(Vector4DArg input) noexcept
{
    return vectorDot3(input, input);
}

/// @brief 2D squared length.
[[nodiscard]] GP_FORCEINLINE gp::Float64 GP_SIMD_CALL vectorLengthSquared2(Vector4DArg input) noexcept
{
    return vectorDot2(input, input);
}

/// @brief 4D length.
[[nodiscard]] GP_FORCEINLINE gp::Float64 GP_SIMD_CALL vectorLength(Vector4DArg input) noexcept
{
    return scalarSqrt(vectorLengthSquared(input));
}

/// @brief 3D length.
[[nodiscard]] GP_FORCEINLINE gp::Float64 GP_SIMD_CALL vectorLength3(Vector4DArg input) noexcept
{
    return scalarSqrt(vectorLengthSquared3(input));
}

/// @brief 4D reciprocal length.
[[nodiscard]] GP_FORCEINLINE gp::Float64 GP_SIMD_CALL vectorLengthReciprocal(Vector4DArg input) noexcept
{
    return scalarSqrtReciprocal(vectorLengthSquared(input));
}

/// @brief 3D reciprocal length.
[[nodiscard]] GP_FORCEINLINE gp::Float64 GP_SIMD_CALL vectorLengthReciprocal3(Vector4DArg input) noexcept
{
    return scalarSqrtReciprocal(vectorLengthSquared3(input));
}

/// @brief 2D reciprocal length.
[[nodiscard]] GP_FORCEINLINE gp::Float64 GP_SIMD_CALL vectorLengthReciprocal2(Vector4DArg input) noexcept
{
    return scalarSqrtReciprocal(vectorLengthSquared2(input));
}

/// @brief 3D Euclidean distance between two points.
[[nodiscard]] GP_FORCEINLINE gp::Float64 GP_SIMD_CALL vectorDistance3(Vector4DArg a, Vector4DArg b) noexcept
{
    return vectorLength3(vectorSub(a, b));
}

/// @brief 3D squared Euclidean distance between two points.
[[nodiscard]] GP_FORCEINLINE gp::Float64 GP_SIMD_CALL vectorDistanceSquared3(Vector4DArg a, Vector4DArg b) noexcept
{
    return vectorLengthSquared3(vectorSub(a, b));
}

/// @brief Normalizes a 4D vector (returns `fallback` if length squared is below `threshold`).
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL vectorNormalize(
    Vector4DArg input, Vector4DArg fallback = vectorZeroD(), const gp::Float64 threshold = 1.0e-12
) noexcept
{
    const Vector4D lenSq = vectorDotAsVector(input, input);
    if (vectorGetX(lenSq) >= threshold)
    {
        return vectorMul(input, vectorSqrtReciprocal(lenSq));
    }
    return fallback;
}

/// @brief Normalizes `[xyz]` of a vector (returns `fallback` if near zero).
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL vectorNormalize3(
    Vector4DArg input, Vector4DArg fallback = vectorZeroD(), const gp::Float64 threshold = 1.0e-12
) noexcept
{
    const Vector4D lenSq = vectorDot3AsVector(input, input);
    if (vectorGetX(lenSq) >= threshold)
    {
        return vectorMul(input, vectorSqrtReciprocal(lenSq));
    }
    return fallback;
}

/// @brief Normalizes `[xy]` of a vector (returns `fallback` if near zero).
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL vectorNormalize2(
    Vector4DArg input, Vector4DArg fallback = vectorZeroD(), const gp::Float64 threshold = 1.0e-12
) noexcept
{
    const Vector4D lenSq = vectorDot2AsVector(input, input);
    if (vectorGetX(lenSq) >= threshold)
    {
        return vectorMul(input, vectorSqrtReciprocal(lenSq));
    }
    return fallback;
}

/// @brief Returns true if the 4D vector has unit length within `threshold`.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorIsNormalized(
    Vector4DArg input, const gp::Float64 threshold = constants::kDefaultThreshold<gp::Float64>
) noexcept
{
    return scalarAbs(vectorLengthSquared(input) - 1.0) <= threshold;
}

/// @brief Returns true if `[xyz]` has unit length within `threshold`.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorIsNormalized3(
    Vector4DArg input, const gp::Float64 threshold = constants::kDefaultThreshold<gp::Float64>
) noexcept
{
    return scalarAbs(vectorLengthSquared3(input) - 1.0) <= threshold;
}

/// @brief Component-wise natural exponential (`e^input`).
[[nodiscard]] inline Vector4D GP_SIMD_CALL vectorExp(Vector4DArg input) noexcept
{
#if GP_SSE2_INTRINSICS || GP_WASM128_INTRINSICS || GP_NEON64_INTRINSICS
    return Vector4D{ detail::expF64x2(input.xy), detail::expF64x2(input.zw) };
#else
    return Vector4D{
        detail::expF64(input.x), detail::expF64(input.y), detail::expF64(input.z), detail::expF64(input.w)
    };
#endif
}

/// @brief Component-wise natural logarithm (`ln(input)`).
[[nodiscard]] inline Vector4D GP_SIMD_CALL vectorLog(Vector4DArg input) noexcept
{
#if GP_SSE2_INTRINSICS || GP_WASM128_INTRINSICS || GP_NEON64_INTRINSICS
    return Vector4D{ detail::logF64x2(input.xy), detail::logF64x2(input.zw) };
#else
    return Vector4D{
        detail::logF64(input.x), detail::logF64(input.y), detail::logF64(input.z), detail::logF64(input.w)
    };
#endif
}

/// @brief Component-wise power (`base^exponent`) for positive bases.
[[nodiscard]] inline Vector4D GP_SIMD_CALL vectorPow(Vector4DArg base, Vector4DArg exponent) noexcept
{
    return vectorExp(vectorMul(vectorLog(base), exponent));
}

/// @brief Component-wise exponential interpolation: `start * (end / start)^alpha`.
[[nodiscard]] inline Vector4D GP_SIMD_CALL
    vectorEerp(Vector4DArg start, Vector4DArg end, const gp::Float64 alpha) noexcept
{
    return vectorMul(start, vectorExp(vectorMul(vectorLog(vectorDiv(end, start)), alpha)));
}

/// @brief Component-wise sine (radians).
[[nodiscard]] inline Vector4D GP_SIMD_CALL vectorSin(Vector4DArg angle) noexcept
{
    return vectorSet(
        scalarSin(vectorGetX(angle)),
        scalarSin(vectorGetY(angle)),
        scalarSin(vectorGetZ(angle)),
        scalarSin(vectorGetW(angle))
    );
}

/// @brief Component-wise cosine (radians).
[[nodiscard]] inline Vector4D GP_SIMD_CALL vectorCos(Vector4DArg angle) noexcept
{
    return vectorSet(
        scalarCos(vectorGetX(angle)),
        scalarCos(vectorGetY(angle)),
        scalarCos(vectorGetZ(angle)),
        scalarCos(vectorGetW(angle))
    );
}

/// @brief Computes both sine and cosine for each lane of `angle`.
inline void GP_SIMD_CALL vectorSinCos(Vector4DArg angle, Vector4D& outSin, Vector4D& outCos) noexcept
{
    outSin = vectorSin(angle);
    outCos = vectorCos(angle);
}

/// @brief Component-wise tangent (radians).
[[nodiscard]] inline Vector4D GP_SIMD_CALL vectorTan(Vector4DArg angle) noexcept
{
    return vectorSet(
        scalarTan(vectorGetX(angle)),
        scalarTan(vectorGetY(angle)),
        scalarTan(vectorGetZ(angle)),
        scalarTan(vectorGetW(angle))
    );
}

/// @brief Component-wise arc-sine (`value` in `[-1, 1]`).
[[nodiscard]] inline Vector4D GP_SIMD_CALL vectorAsin(Vector4DArg value) noexcept
{
    return vectorSet(
        scalarAsin(vectorGetX(value)),
        scalarAsin(vectorGetY(value)),
        scalarAsin(vectorGetZ(value)),
        scalarAsin(vectorGetW(value))
    );
}

/// @brief Component-wise arc-cosine (`value` in `[-1, 1]`).
[[nodiscard]] inline Vector4D GP_SIMD_CALL vectorAcos(Vector4DArg value) noexcept
{
    return vectorSet(
        scalarAcos(vectorGetX(value)),
        scalarAcos(vectorGetY(value)),
        scalarAcos(vectorGetZ(value)),
        scalarAcos(vectorGetW(value))
    );
}

/// @brief Component-wise arc-tangent.
[[nodiscard]] inline Vector4D GP_SIMD_CALL vectorAtan(Vector4DArg value) noexcept
{
    return vectorSet(
        scalarAtan(vectorGetX(value)),
        scalarAtan(vectorGetY(value)),
        scalarAtan(vectorGetZ(value)),
        scalarAtan(vectorGetW(value))
    );
}

/// @brief Component-wise quadrant-aware arc-tangent (`atan2(y, x)`).
[[nodiscard]] inline Vector4D GP_SIMD_CALL vectorAtan2(Vector4DArg y, Vector4DArg x) noexcept
{
    return vectorSet(
        scalarAtan2(vectorGetX(y), vectorGetX(x)),
        scalarAtan2(vectorGetY(y), vectorGetY(x)),
        scalarAtan2(vectorGetZ(y), vectorGetZ(x)),
        scalarAtan2(vectorGetW(y), vectorGetW(x))
    );
}

/// @brief Per-lane equality (`lhs == rhs`).
[[nodiscard]] GP_FORCEINLINE Mask4D GP_SIMD_CALL vectorEqual(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    return Mask4D{ _mm_cmpeq_pd(lhs.xy, rhs.xy), _mm_cmpeq_pd(lhs.zw, rhs.zw) };
#elif GP_WASM128_INTRINSICS
    return Mask4D{ wasm_f64x2_eq(lhs.xy, rhs.xy), wasm_f64x2_eq(lhs.zw, rhs.zw) };
#elif GP_NEON64_INTRINSICS
    return Mask4D{ vceqq_f64(lhs.xy, rhs.xy), vceqq_f64(lhs.zw, rhs.zw) };
#else
    return maskSet(lhs.x == rhs.x, lhs.y == rhs.y, lhs.z == rhs.z, lhs.w == rhs.w);
#endif
}

/// @brief Per-lane inequality (`lhs != rhs`).
[[nodiscard]] GP_FORCEINLINE Mask4D GP_SIMD_CALL vectorNotEqual(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    return Mask4D{ _mm_cmpneq_pd(lhs.xy, rhs.xy), _mm_cmpneq_pd(lhs.zw, rhs.zw) };
#elif GP_WASM128_INTRINSICS
    return Mask4D{ wasm_f64x2_ne(lhs.xy, rhs.xy), wasm_f64x2_ne(lhs.zw, rhs.zw) };
#elif GP_NEON64_INTRINSICS
    return maskNot(vectorEqual(lhs, rhs));
#else
    return maskSet(lhs.x != rhs.x, lhs.y != rhs.y, lhs.z != rhs.z, lhs.w != rhs.w);
#endif
}

/// @brief Per-lane less-than (`lhs < rhs`).
[[nodiscard]] GP_FORCEINLINE Mask4D GP_SIMD_CALL vectorLessThan(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    return Mask4D{ _mm_cmplt_pd(lhs.xy, rhs.xy), _mm_cmplt_pd(lhs.zw, rhs.zw) };
#elif GP_WASM128_INTRINSICS
    return Mask4D{ wasm_f64x2_lt(lhs.xy, rhs.xy), wasm_f64x2_lt(lhs.zw, rhs.zw) };
#elif GP_NEON64_INTRINSICS
    return Mask4D{ vcltq_f64(lhs.xy, rhs.xy), vcltq_f64(lhs.zw, rhs.zw) };
#else
    return maskSet(lhs.x < rhs.x, lhs.y < rhs.y, lhs.z < rhs.z, lhs.w < rhs.w);
#endif
}

/// @brief Per-lane less-than-or-equal (`lhs <= rhs`).
[[nodiscard]] GP_FORCEINLINE Mask4D GP_SIMD_CALL vectorLessEqual(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    return Mask4D{ _mm_cmple_pd(lhs.xy, rhs.xy), _mm_cmple_pd(lhs.zw, rhs.zw) };
#elif GP_WASM128_INTRINSICS
    return Mask4D{ wasm_f64x2_le(lhs.xy, rhs.xy), wasm_f64x2_le(lhs.zw, rhs.zw) };
#elif GP_NEON64_INTRINSICS
    return Mask4D{ vcleq_f64(lhs.xy, rhs.xy), vcleq_f64(lhs.zw, rhs.zw) };
#else
    return maskSet(lhs.x <= rhs.x, lhs.y <= rhs.y, lhs.z <= rhs.z, lhs.w <= rhs.w);
#endif
}

/// @brief Per-lane greater-than (`lhs > rhs`).
[[nodiscard]] GP_FORCEINLINE Mask4D GP_SIMD_CALL vectorGreaterThan(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    return Mask4D{ _mm_cmpgt_pd(lhs.xy, rhs.xy), _mm_cmpgt_pd(lhs.zw, rhs.zw) };
#elif GP_WASM128_INTRINSICS
    return Mask4D{ wasm_f64x2_gt(lhs.xy, rhs.xy), wasm_f64x2_gt(lhs.zw, rhs.zw) };
#elif GP_NEON64_INTRINSICS
    return Mask4D{ vcgtq_f64(lhs.xy, rhs.xy), vcgtq_f64(lhs.zw, rhs.zw) };
#else
    return maskSet(lhs.x > rhs.x, lhs.y > rhs.y, lhs.z > rhs.z, lhs.w > rhs.w);
#endif
}

/// @brief Per-lane greater-than-or-equal (`lhs >= rhs`).
[[nodiscard]] GP_FORCEINLINE Mask4D GP_SIMD_CALL vectorGreaterEqual(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    return Mask4D{ _mm_cmpge_pd(lhs.xy, rhs.xy), _mm_cmpge_pd(lhs.zw, rhs.zw) };
#elif GP_WASM128_INTRINSICS
    return Mask4D{ wasm_f64x2_ge(lhs.xy, rhs.xy), wasm_f64x2_ge(lhs.zw, rhs.zw) };
#elif GP_NEON64_INTRINSICS
    return Mask4D{ vcgeq_f64(lhs.xy, rhs.xy), vcgeq_f64(lhs.zw, rhs.zw) };
#else
    return maskSet(lhs.x >= rhs.x, lhs.y >= rhs.y, lhs.z >= rhs.z, lhs.w >= rhs.w);
#endif
}

/// @brief Per-lane near-equality (`abs(lhs - rhs) <= threshold`).
[[nodiscard]] GP_FORCEINLINE Mask4D GP_SIMD_CALL vectorNearEqual(
    Vector4DArg lhs, Vector4DArg rhs, const gp::Float64 threshold = constants::kDefaultThreshold<gp::Float64>
) noexcept
{
    return vectorLessEqual(vectorAbs(vectorSub(lhs, rhs)), vectorSet(threshold));
}

/// @brief Per-lane finiteness check.
[[nodiscard]] GP_FORCEINLINE Mask4D GP_SIMD_CALL vectorFinite(Vector4DArg input) noexcept
{
    const Vector4D infinity = vectorSet(gp::NumericLimits<gp::Float64>::infinity());
    return vectorLessThan(vectorAbs(input), infinity);
}

/// @brief Returns true if all 4 lanes are finite.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorIsFinite(Vector4DArg input) noexcept
{
    return maskAllTrue(vectorFinite(input));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorIsFinite2(Vector4DArg input) noexcept
{
    return maskAllTrue2(vectorFinite(input));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorIsFinite3(Vector4DArg input) noexcept
{
    return maskAllTrue3(vectorFinite(input));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAllEqual(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
    return maskAllTrue(vectorEqual(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAllEqual2(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
    return maskAllTrue2(vectorEqual(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAllEqual3(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
    return maskAllTrue3(vectorEqual(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAnyEqual(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
    return maskAnyTrue(vectorEqual(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAnyEqual2(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
    return maskAnyTrue2(vectorEqual(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAnyEqual3(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
    return maskAnyTrue3(vectorEqual(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAllNotEqual(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
    return maskAllTrue(vectorNotEqual(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAllNotEqual2(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
    return maskAllTrue2(vectorNotEqual(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAllNotEqual3(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
    return maskAllTrue3(vectorNotEqual(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAnyNotEqual(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
    return maskAnyTrue(vectorNotEqual(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAnyNotEqual2(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
    return maskAnyTrue2(vectorNotEqual(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAnyNotEqual3(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
    return maskAnyTrue3(vectorNotEqual(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAllLessThan(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
    return maskAllTrue(vectorLessThan(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAllLessThan2(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
    return maskAllTrue2(vectorLessThan(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAllLessThan3(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
    return maskAllTrue3(vectorLessThan(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAnyLessThan(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
    return maskAnyTrue(vectorLessThan(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAnyLessThan2(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
    return maskAnyTrue2(vectorLessThan(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAnyLessThan3(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
    return maskAnyTrue3(vectorLessThan(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAllLessEqual(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
    return maskAllTrue(vectorLessEqual(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAllLessEqual2(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
    return maskAllTrue2(vectorLessEqual(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAllLessEqual3(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
    return maskAllTrue3(vectorLessEqual(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAnyLessEqual(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
    return maskAnyTrue(vectorLessEqual(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAnyLessEqual2(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
    return maskAnyTrue2(vectorLessEqual(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAnyLessEqual3(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
    return maskAnyTrue3(vectorLessEqual(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAllGreaterThan(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
    return maskAllTrue(vectorGreaterThan(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAllGreaterThan2(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
    return maskAllTrue2(vectorGreaterThan(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAllGreaterThan3(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
    return maskAllTrue3(vectorGreaterThan(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAnyGreaterThan(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
    return maskAnyTrue(vectorGreaterThan(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAnyGreaterThan2(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
    return maskAnyTrue2(vectorGreaterThan(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAnyGreaterThan3(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
    return maskAnyTrue3(vectorGreaterThan(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAllGreaterEqual(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
    return maskAllTrue(vectorGreaterEqual(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAllGreaterEqual2(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
    return maskAllTrue2(vectorGreaterEqual(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAllGreaterEqual3(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
    return maskAllTrue3(vectorGreaterEqual(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAnyGreaterEqual(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
    return maskAnyTrue(vectorGreaterEqual(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAnyGreaterEqual2(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
    return maskAnyTrue2(vectorGreaterEqual(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAnyGreaterEqual3(Vector4DArg lhs, Vector4DArg rhs) noexcept
{
    return maskAnyTrue3(vectorGreaterEqual(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAllNearEqual(
    Vector4DArg lhs, Vector4DArg rhs, const gp::Float64 threshold = constants::kDefaultThreshold<gp::Float64>
) noexcept
{
    return maskAllTrue(vectorNearEqual(lhs, rhs, threshold));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAllNearEqual2(
    Vector4DArg lhs, Vector4DArg rhs, const gp::Float64 threshold = constants::kDefaultThreshold<gp::Float64>
) noexcept
{
    return maskAllTrue2(vectorNearEqual(lhs, rhs, threshold));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAllNearEqual3(
    Vector4DArg lhs, Vector4DArg rhs, const gp::Float64 threshold = constants::kDefaultThreshold<gp::Float64>
) noexcept
{
    return maskAllTrue3(vectorNearEqual(lhs, rhs, threshold));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAnyNearEqual(
    Vector4DArg lhs, Vector4DArg rhs, const gp::Float64 threshold = constants::kDefaultThreshold<gp::Float64>
) noexcept
{
    return maskAnyTrue(vectorNearEqual(lhs, rhs, threshold));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAnyNearEqual2(
    Vector4DArg lhs, Vector4DArg rhs, const gp::Float64 threshold = constants::kDefaultThreshold<gp::Float64>
) noexcept
{
    return maskAnyTrue2(vectorNearEqual(lhs, rhs, threshold));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAnyNearEqual3(
    Vector4DArg lhs, Vector4DArg rhs, const gp::Float64 threshold = constants::kDefaultThreshold<gp::Float64>
) noexcept
{
    return maskAnyTrue3(vectorNearEqual(lhs, rhs, threshold));
}

}   // namespace gp::simd
