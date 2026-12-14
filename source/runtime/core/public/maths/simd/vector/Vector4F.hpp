// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "maths/simd/mask/Mask4F.hpp"
#include "maths/simd/scalar/ScalarF.hpp"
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

/// @brief Loads a `Vector4F` from an unaligned `Float4F` pointer.
/// @param[in] input Source packed 4D float vector.
/// @return Loaded `Vector4F`.
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL vectorLoad(const Float4F* const input) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_loadu_ps(&input->x);
#elif GP_WASM128_INTRINSICS
    return wasm_v128_load(input);
#elif GP_NEON_INTRINSICS
    return vld1q_f32(&input->x);
#else
    return Vector4F{ input->x, input->y, input->z, input->w };
#endif
}

/// @brief Loads a `Vector4F` from an unaligned `Float3F` pointer (`[w]` set to `0.0f`).
/// @param[in] input Source packed 3D float vector.
/// @return Loaded `Vector4F` with `[w] = 0.0f`.
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL vectorLoad(const Float3F* const input) noexcept
{
    return vectorSet(input->x, input->y, input->z, 0.0f);
}

/// @brief Loads a `Vector4F` from an unaligned `Float2F` pointer (`[zw]` set to `0.0f`).
/// @param[in] input Source packed 2D float vector.
/// @return Loaded `Vector4F` with `[zw] = 0.0f`.
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL vectorLoad(const Float2F* const input) noexcept
{
    return vectorSet(input->x, input->y, 0.0f, 0.0f);
}

/// @brief Loads 4 unaligned `Float32` values into a `Vector4F`.
/// @param[in] input Pointer to 4 readable `Float32` values.
/// @return Loaded `Vector4F`.
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL vectorLoad(const gp::Float32* const input) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_loadu_ps(input);
#elif GP_WASM128_INTRINSICS
    return wasm_v128_load(input);
#elif GP_NEON_INTRINSICS
    return vld1q_f32(input);
#else
    return Vector4F{ input[0], input[1], input[2], input[3] };
#endif
}

/// @brief Loads 1 `Float32` into lane `[x]`, setting `[yzw] = 0.0f`.
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL vectorLoad1(const gp::Float32* const input) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_load_ss(input);
#else
    return vectorSet(input[0], 0.0f, 0.0f, 0.0f);
#endif
}

/// @brief Loads 2 `Float32` values into `[xy]`, setting `[zw] = 0.0f`.
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL vectorLoad2(const gp::Float32* const input) noexcept
{
    return vectorSet(input[0], input[1], 0.0f, 0.0f);
}

/// @brief Loads 3 `Float32` values into `[xyz]`, setting `[w] = 0.0f`.
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL vectorLoad3(const gp::Float32* const input) noexcept
{
    return vectorSet(input[0], input[1], input[2], 0.0f);
}

/// @brief Stores all 4 lanes of a `Vector4F` to an unaligned `Float32` array.
/// @param[in] input Source vector.
/// @param[out] output Pointer to 4 writable `Float32` slots.
GP_FORCEINLINE void GP_SIMD_CALL vectorStore(Vector4FArg input, gp::Float32* const output) noexcept
{
#if GP_SSE2_INTRINSICS
    _mm_storeu_ps(output, input);
#elif GP_WASM128_INTRINSICS
    wasm_v128_store(output, input);
#elif GP_NEON_INTRINSICS
    vst1q_f32(output, input);
#else
    output[0] = input.x;
    output[1] = input.y;
    output[2] = input.z;
    output[3] = input.w;
#endif
}

/// @brief Stores all 4 lanes of a `Vector4F` into a packed `Float4F`.
GP_FORCEINLINE void GP_SIMD_CALL vectorStore(Vector4FArg input, Float4F* const output) noexcept
{
    vectorStore(input, &output->x);
}

/// @brief Stores `[x]` of a `Vector4F` to memory.
GP_FORCEINLINE void GP_SIMD_CALL vectorStore1(Vector4FArg input, gp::Float32* const output) noexcept
{
#if GP_SSE2_INTRINSICS
    _mm_store_ss(output, input);
#elif GP_WASM128_INTRINSICS
    *output = wasm_f32x4_extract_lane(input, 0);
#elif GP_NEON_INTRINSICS
    vst1q_lane_f32(output, input, 0);
#else
    output[0] = input.x;
#endif
}

/// @brief Stores `[xy]` of a `Vector4F` to memory.
GP_FORCEINLINE void GP_SIMD_CALL vectorStore2(Vector4FArg input, gp::Float32* const output) noexcept
{
#if GP_SSE2_INTRINSICS
    _mm_storel_pi(reinterpret_cast<__m64*>(output), input);
#elif GP_WASM128_INTRINSICS
    output[0] = wasm_f32x4_extract_lane(input, 0);
    output[1] = wasm_f32x4_extract_lane(input, 1);
#elif GP_NEON_INTRINSICS
    vst1_f32(output, vget_low_f32(input));
#else
    output[0] = input.x;
    output[1] = input.y;
#endif
}

/// @brief Stores `[xy]` of a `Vector4F` into a packed `Float2F`.
GP_FORCEINLINE void GP_SIMD_CALL vectorStore2(Vector4FArg input, Float2F* const output) noexcept
{
    vectorStore2(input, &output->x);
}

/// @brief Stores `[xyz]` of a `Vector4F` to memory.
GP_FORCEINLINE void GP_SIMD_CALL vectorStore3(Vector4FArg input, gp::Float32* const output) noexcept
{
#if GP_SSE2_INTRINSICS
    _mm_storel_pi(reinterpret_cast<__m64*>(output), input);
    _mm_store_ss(output + 2, _mm_movehl_ps(input, input));
#elif GP_WASM128_INTRINSICS
    output[0] = wasm_f32x4_extract_lane(input, 0);
    output[1] = wasm_f32x4_extract_lane(input, 1);
    output[2] = wasm_f32x4_extract_lane(input, 2);
#elif GP_NEON_INTRINSICS
    vst1_f32(output, vget_low_f32(input));
    vst1q_lane_f32(output + 2, input, 2);
#else
    output[0] = input.x;
    output[1] = input.y;
    output[2] = input.z;
#endif
}

/// @brief Stores `[xyz]` of a `Vector4F` into a packed `Float3F`.
GP_FORCEINLINE void GP_SIMD_CALL vectorStore3(Vector4FArg input, Float3F* const output) noexcept
{
    vectorStore3(input, &output->x);
}

/// @brief Narrowing cast from `Vector4D` to `Vector4F`.
/// @param[in] input Double-precision vector.
/// @return Single-precision vector.
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL vectorCast(Vector4DArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_movelh_ps(_mm_cvtpd_ps(input.xy), _mm_cvtpd_ps(input.zw));
#elif GP_WASM128_INTRINSICS
    const v128_t xy = wasm_f32x4_demote_f64x2_zero(input.xy);
    const v128_t zw = wasm_f32x4_demote_f64x2_zero(input.zw);
    return wasm_i32x4_shuffle(xy, zw, 0, 1, 4, 5);
#elif GP_NEON64_INTRINSICS
    return vcombine_f32(vcvt_f32_f64(input.xy), vcvt_f32_f64(input.zw));
#else
    return Vector4F{ static_cast<gp::Float32>(input.x),
                     static_cast<gp::Float32>(input.y),
                     static_cast<gp::Float32>(input.z),
                     static_cast<gp::Float32>(input.w) };
#endif
}

/// @brief Reinterprets a `QuatF` as a `Vector4F` with zero instruction cost.
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL quatToVector(QuatFArg input) noexcept
{
#if GP_SSE2_INTRINSICS || GP_NEON_INTRINSICS || GP_WASM128_INTRINSICS
    return input;
#else
    return Vector4F{ input.x, input.y, input.z, input.w };
#endif
}

/// @brief Returns the `[x]` lane of a `Vector4F`.
[[nodiscard]] GP_FORCEINLINE gp::Float32 GP_SIMD_CALL vectorGetX(Vector4FArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_cvtss_f32(input);
#elif GP_WASM128_INTRINSICS
    return wasm_f32x4_extract_lane(input, 0);
#elif GP_NEON_INTRINSICS
    return vgetq_lane_f32(input, 0);
#else
    return input.x;
#endif
}

/// @brief Returns the `[y]` lane of a `Vector4F`.
[[nodiscard]] GP_FORCEINLINE gp::Float32 GP_SIMD_CALL vectorGetY(Vector4FArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_cvtss_f32(_mm_shuffle_ps(input, input, _MM_SHUFFLE(1, 1, 1, 1)));
#elif GP_WASM128_INTRINSICS
    return wasm_f32x4_extract_lane(input, 1);
#elif GP_NEON_INTRINSICS
    return vgetq_lane_f32(input, 1);
#else
    return input.y;
#endif
}

/// @brief Returns the `[z]` lane of a `Vector4F`.
[[nodiscard]] GP_FORCEINLINE gp::Float32 GP_SIMD_CALL vectorGetZ(Vector4FArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_cvtss_f32(_mm_movehl_ps(input, input));
#elif GP_WASM128_INTRINSICS
    return wasm_f32x4_extract_lane(input, 2);
#elif GP_NEON_INTRINSICS
    return vgetq_lane_f32(input, 2);
#else
    return input.z;
#endif
}

/// @brief Returns the `[w]` lane of a `Vector4F`.
[[nodiscard]] GP_FORCEINLINE gp::Float32 GP_SIMD_CALL vectorGetW(Vector4FArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_cvtss_f32(_mm_shuffle_ps(input, input, _MM_SHUFFLE(3, 3, 3, 3)));
#elif GP_WASM128_INTRINSICS
    return wasm_f32x4_extract_lane(input, 3);
#elif GP_NEON_INTRINSICS
    return vgetq_lane_f32(input, 3);
#else
    return input.w;
#endif
}

/// @brief Returns the `[x]` lane of a `Vector4F` as a `ScalarF`.
[[nodiscard]] GP_FORCEINLINE ScalarF GP_SIMD_CALL vectorGetXAsScalar(Vector4FArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return ScalarF{ input };
#else
    return vectorGetX(input);
#endif
}

/// @brief Returns the `[y]` lane of a `Vector4F` as a `ScalarF`.
[[nodiscard]] GP_FORCEINLINE ScalarF GP_SIMD_CALL vectorGetYAsScalar(Vector4FArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return ScalarF{ _mm_shuffle_ps(input, input, _MM_SHUFFLE(1, 1, 1, 1)) };
#else
    return vectorGetY(input);
#endif
}

/// @brief Returns the `[z]` lane of a `Vector4F` as a `ScalarF`.
[[nodiscard]] GP_FORCEINLINE ScalarF GP_SIMD_CALL vectorGetZAsScalar(Vector4FArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return ScalarF{ _mm_movehl_ps(input, input) };
#else
    return vectorGetZ(input);
#endif
}

/// @brief Returns the `[w]` lane of a `Vector4F` as a `ScalarF`.
[[nodiscard]] GP_FORCEINLINE ScalarF GP_SIMD_CALL vectorGetWAsScalar(Vector4FArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return ScalarF{ _mm_shuffle_ps(input, input, _MM_SHUFFLE(3, 3, 3, 3)) };
#else
    return vectorGetW(input);
#endif
}

/// @brief Extracts a compile-time selected component from a `Vector4F`.
template <Component4 InComponent>
[[nodiscard]] GP_FORCEINLINE gp::Float32 GP_SIMD_CALL vectorGetComponent(Vector4FArg input) noexcept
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

/// @brief Returns a copy of `input` with `[x]` replaced by `laneValue`.
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL vectorSetX(Vector4FArg input, const gp::Float32 laneValue) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_move_ss(input, _mm_set_ss(laneValue));
#elif GP_WASM128_INTRINSICS
    return wasm_f32x4_replace_lane(input, 0, laneValue);
#elif GP_NEON_INTRINSICS
    return vsetq_lane_f32(laneValue, input, 0);
#else
    return Vector4F{ laneValue, input.y, input.z, input.w };
#endif
}

/// @brief Returns a copy of `input` with `[y]` replaced by `laneValue`.
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL vectorSetY(Vector4FArg input, const gp::Float32 laneValue) noexcept
{
#if GP_SSE4_INTRINSICS
    return _mm_insert_ps(input, _mm_set_ss(laneValue), 0x10);
#elif GP_SSE2_INTRINSICS
    const __m128 xy = _mm_unpacklo_ps(input, _mm_set_ss(laneValue));
    return _mm_shuffle_ps(xy, input, _MM_SHUFFLE(3, 2, 1, 0));
#elif GP_WASM128_INTRINSICS
    return wasm_f32x4_replace_lane(input, 1, laneValue);
#elif GP_NEON_INTRINSICS
    return vsetq_lane_f32(laneValue, input, 1);
#else
    return Vector4F{ input.x, laneValue, input.z, input.w };
#endif
}

/// @brief Returns a copy of `input` with `[z]` replaced by `laneValue`.
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL vectorSetZ(Vector4FArg input, const gp::Float32 laneValue) noexcept
{
#if GP_SSE4_INTRINSICS
    return _mm_insert_ps(input, _mm_set_ss(laneValue), 0x20);
#elif GP_SSE2_INTRINSICS
    const __m128 zw = _mm_move_ss(_mm_movehl_ps(input, input), _mm_set_ss(laneValue));
    return _mm_movelh_ps(input, zw);
#elif GP_WASM128_INTRINSICS
    return wasm_f32x4_replace_lane(input, 2, laneValue);
#elif GP_NEON_INTRINSICS
    return vsetq_lane_f32(laneValue, input, 2);
#else
    return Vector4F{ input.x, input.y, laneValue, input.w };
#endif
}

/// @brief Returns a copy of `input` with `[w]` replaced by `laneValue`.
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL vectorSetW(Vector4FArg input, const gp::Float32 laneValue) noexcept
{
#if GP_SSE4_INTRINSICS
    return _mm_insert_ps(input, _mm_set_ss(laneValue), 0x30);
#elif GP_SSE2_INTRINSICS
    const __m128 zw = _mm_unpackhi_ps(input, _mm_set_ps1(laneValue));
    return _mm_shuffle_ps(input, zw, _MM_SHUFFLE(1, 0, 1, 0));
#elif GP_WASM128_INTRINSICS
    return wasm_f32x4_replace_lane(input, 3, laneValue);
#elif GP_NEON_INTRINSICS
    return vsetq_lane_f32(laneValue, input, 3);
#else
    return Vector4F{ input.x, input.y, input.z, laneValue };
#endif
}

/// @brief Replicates lane `[x]` across all four lanes.
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL vectorDupX(Vector4FArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_shuffle_ps(input, input, _MM_SHUFFLE(0, 0, 0, 0));
#elif GP_WASM128_INTRINSICS
    return wasm_i32x4_shuffle(input, input, 0, 0, 0, 0);
#elif GP_NEON_INTRINSICS
    return vdupq_lane_f32(vget_low_f32(input), 0);
#else
    return Vector4F{ input.x, input.x, input.x, input.x };
#endif
}

/// @brief Replicates lane `[y]` across all four lanes.
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL vectorDupY(Vector4FArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_shuffle_ps(input, input, _MM_SHUFFLE(1, 1, 1, 1));
#elif GP_WASM128_INTRINSICS
    return wasm_i32x4_shuffle(input, input, 1, 1, 1, 1);
#elif GP_NEON_INTRINSICS
    return vdupq_lane_f32(vget_low_f32(input), 1);
#else
    return Vector4F{ input.y, input.y, input.y, input.y };
#endif
}

/// @brief Replicates lane `[z]` across all four lanes.
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL vectorDupZ(Vector4FArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_shuffle_ps(input, input, _MM_SHUFFLE(2, 2, 2, 2));
#elif GP_WASM128_INTRINSICS
    return wasm_i32x4_shuffle(input, input, 2, 2, 2, 2);
#elif GP_NEON_INTRINSICS
    return vdupq_lane_f32(vget_high_f32(input), 0);
#else
    return Vector4F{ input.z, input.z, input.z, input.z };
#endif
}

/// @brief Replicates lane `[w]` across all four lanes.
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL vectorDupW(Vector4FArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_shuffle_ps(input, input, _MM_SHUFFLE(3, 3, 3, 3));
#elif GP_WASM128_INTRINSICS
    return wasm_i32x4_shuffle(input, input, 3, 3, 3, 3);
#elif GP_NEON_INTRINSICS
    return vdupq_lane_f32(vget_high_f32(input), 1);
#else
    return Vector4F{ input.w, input.w, input.w, input.w };
#endif
}

/// @brief Permutes and mixes lanes from two `Vector4F` inputs at compile time.
/// @tparam InComp0 Lane for output `[x]` (`Mix4::X..W` from `lhs`, `Mix4::A..D` from `rhs`).
/// @tparam InComp1 Lane for output `[y]`.
/// @tparam InComp2 Lane for output `[z]`.
/// @tparam InComp3 Lane for output `[w]`.
/// @param[in] lhs First vector (`X, Y, Z, W`).
/// @param[in] rhs Second vector (`A, B, C, D`).
/// @return Swizzled `Vector4F`.
template <Mix4 InComp0, Mix4 InComp1, Mix4 InComp2, Mix4 InComp3>
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL vectorMix(Vector4FArg lhs, Vector4FArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    constexpr gp::UInt32 i0 = detail::mixToLaneIndex(InComp0);
    constexpr gp::UInt32 i1 = detail::mixToLaneIndex(InComp1);
    constexpr gp::UInt32 i2 = detail::mixToLaneIndex(InComp2);
    constexpr gp::UInt32 i3 = detail::mixToLaneIndex(InComp3);

    if constexpr (
        detail::isMixXYZW(InComp0) && detail::isMixXYZW(InComp1) && detail::isMixXYZW(InComp2) &&
        detail::isMixXYZW(InComp3)
    )
    {
        return _mm_shuffle_ps(lhs, lhs, static_cast<int>(_MM_SHUFFLE(i3, i2, i1, i0)));
    }
    else if constexpr (
        detail::isMixABCD(InComp0) && detail::isMixABCD(InComp1) && detail::isMixABCD(InComp2) &&
        detail::isMixABCD(InComp3)
    )
    {
        return _mm_shuffle_ps(rhs, rhs, static_cast<int>(_MM_SHUFFLE(i3, i2, i1, i0)));
    }
    else if constexpr (
        detail::isMixXYZW(InComp0) && detail::isMixXYZW(InComp1) && detail::isMixABCD(InComp2) &&
        detail::isMixABCD(InComp3)
    )
    {
        return _mm_shuffle_ps(lhs, rhs, static_cast<int>(_MM_SHUFFLE(i3, i2, i1, i0)));
    }
    else if constexpr (
        detail::isMixABCD(InComp0) && detail::isMixABCD(InComp1) && detail::isMixXYZW(InComp2) &&
        detail::isMixXYZW(InComp3)
    )
    {
        return _mm_shuffle_ps(rhs, lhs, static_cast<int>(_MM_SHUFFLE(i3, i2, i1, i0)));
    }
    else
    {
        const __m128 ab = detail::isMixXYZW(InComp0) && detail::isMixXYZW(InComp1)
                              ? _mm_shuffle_ps(lhs, lhs, static_cast<int>(_MM_SHUFFLE(i1, i0, i1, i0)))
                          : detail::isMixABCD(InComp0) && detail::isMixABCD(InComp1)
                              ? _mm_shuffle_ps(rhs, rhs, static_cast<int>(_MM_SHUFFLE(i1, i0, i1, i0)))
                          : detail::isMixXYZW(InComp0)
                              ? _mm_shuffle_ps(lhs, rhs, static_cast<int>(_MM_SHUFFLE(i1, i1, i0, i0)))
                              : _mm_shuffle_ps(rhs, lhs, static_cast<int>(_MM_SHUFFLE(i1, i1, i0, i0)));

        const __m128 cd = detail::isMixXYZW(InComp2) && detail::isMixXYZW(InComp3)
                              ? _mm_shuffle_ps(lhs, lhs, static_cast<int>(_MM_SHUFFLE(i3, i2, i3, i2)))
                          : detail::isMixABCD(InComp2) && detail::isMixABCD(InComp3)
                              ? _mm_shuffle_ps(rhs, rhs, static_cast<int>(_MM_SHUFFLE(i3, i2, i3, i2)))
                          : detail::isMixXYZW(InComp2)
                              ? _mm_shuffle_ps(lhs, rhs, static_cast<int>(_MM_SHUFFLE(i3, i3, i2, i2)))
                              : _mm_shuffle_ps(rhs, lhs, static_cast<int>(_MM_SHUFFLE(i3, i3, i2, i2)));

        constexpr int abSel0 = 0;
        constexpr int abSel1 = (detail::isMixXYZW(InComp0) == detail::isMixXYZW(InComp1)) ? 1 : 2;
        constexpr int cdSel0 = 0;
        constexpr int cdSel1 = (detail::isMixXYZW(InComp2) == detail::isMixXYZW(InComp3)) ? 1 : 2;
        return _mm_shuffle_ps(ab, cd, static_cast<int>(_MM_SHUFFLE(cdSel1, cdSel0, abSel1, abSel0)));
    }
#elif GP_WASM128_INTRINSICS
    return wasm_i32x4_shuffle(
        lhs,
        rhs,
        static_cast<int>(std::to_underlying(InComp0)),
        static_cast<int>(std::to_underlying(InComp1)),
        static_cast<int>(std::to_underlying(InComp2)),
        static_cast<int>(std::to_underlying(InComp3))
    );
#else
    const gp::Float32 x = detail::isMixXYZW(InComp0) ? vectorGetComponent<detail::mixToComponent(InComp0)>(lhs)
                                                     : vectorGetComponent<detail::mixToComponent(InComp0)>(rhs);
    const gp::Float32 y = detail::isMixXYZW(InComp1) ? vectorGetComponent<detail::mixToComponent(InComp1)>(lhs)
                                                     : vectorGetComponent<detail::mixToComponent(InComp1)>(rhs);
    const gp::Float32 z = detail::isMixXYZW(InComp2) ? vectorGetComponent<detail::mixToComponent(InComp2)>(lhs)
                                                     : vectorGetComponent<detail::mixToComponent(InComp2)>(rhs);
    const gp::Float32 w = detail::isMixXYZW(InComp3) ? vectorGetComponent<detail::mixToComponent(InComp3)>(lhs)
                                                     : vectorGetComponent<detail::mixToComponent(InComp3)>(rhs);
    return vectorSet(x, y, z, w);
#endif
}

/// @brief Component-wise addition (`lhs + rhs`).
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL vectorAdd(Vector4FArg lhs, Vector4FArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_add_ps(lhs, rhs);
#elif GP_WASM128_INTRINSICS
    return wasm_f32x4_add(lhs, rhs);
#elif GP_NEON_INTRINSICS
    return vaddq_f32(lhs, rhs);
#else
    return Vector4F{ lhs.x + rhs.x, lhs.y + rhs.y, lhs.z + rhs.z, lhs.w + rhs.w };
#endif
}

/// @brief Component-wise subtraction (`lhs - rhs`).
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL vectorSub(Vector4FArg lhs, Vector4FArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_sub_ps(lhs, rhs);
#elif GP_WASM128_INTRINSICS
    return wasm_f32x4_sub(lhs, rhs);
#elif GP_NEON_INTRINSICS
    return vsubq_f32(lhs, rhs);
#else
    return Vector4F{ lhs.x - rhs.x, lhs.y - rhs.y, lhs.z - rhs.z, lhs.w - rhs.w };
#endif
}

/// @brief Component-wise multiplication (`lhs * rhs`).
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL vectorMul(Vector4FArg lhs, Vector4FArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_mul_ps(lhs, rhs);
#elif GP_WASM128_INTRINSICS
    return wasm_f32x4_mul(lhs, rhs);
#elif GP_NEON_INTRINSICS
    return vmulq_f32(lhs, rhs);
#else
    return Vector4F{ lhs.x * rhs.x, lhs.y * rhs.y, lhs.z * rhs.z, lhs.w * rhs.w };
#endif
}

/// @brief Multiplies all lanes of `lhs` by a scalar `rhs`.
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL vectorMul(Vector4FArg lhs, const gp::Float32 rhs) noexcept
{
#if GP_NEON_INTRINSICS
    return vmulq_n_f32(lhs, rhs);
#else
    return vectorMul(lhs, vectorSet(rhs));
#endif
}

#if GP_SSE2_INTRINSICS
/// @brief Multiplies all lanes of `lhs` by a `ScalarF`.
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL vectorMul(Vector4FArg lhs, ScalarFArg rhs) noexcept
{
    return _mm_mul_ps(lhs, vectorSet(rhs));
}
#endif

/// @brief Component-wise multiply-add: `(v0 * v1) + v2`.
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL vectorMulAdd(Vector4FArg v0, Vector4FArg v1, Vector4FArg v2) noexcept
{
#if GP_FMA_INTRINSICS
    return _mm_fmadd_ps(v0, v1, v2);
#elif GP_SSE2_INTRINSICS
    return _mm_add_ps(_mm_mul_ps(v0, v1), v2);
#elif GP_WASM128_INTRINSICS
    return wasm_f32x4_add(wasm_f32x4_mul(v0, v1), v2);
#elif GP_NEON64_INTRINSICS
    return vfmaq_f32(v2, v0, v1);
#elif GP_NEON_INTRINSICS
    return vmlaq_f32(v2, v0, v1);
#else
    return Vector4F{ (v0.x * v1.x) + v2.x, (v0.y * v1.y) + v2.y, (v0.z * v1.z) + v2.z, (v0.w * v1.w) + v2.w };
#endif
}

/// @brief Scalar multiply-add: `(v0 * s1) + v2`.
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL
    vectorMulAdd(Vector4FArg v0, const gp::Float32 s1, Vector4FArg v2) noexcept
{
    return vectorMulAdd(v0, vectorSet(s1), v2);
}

/// @brief Component-wise negative multiply-subtract: `v2 - (v0 * v1)`.
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL
    vectorNegMulSub(Vector4FArg v0, Vector4FArg v1, Vector4FArg v2) noexcept
{
#if GP_FMA_INTRINSICS
    return _mm_fnmadd_ps(v0, v1, v2);
#elif GP_SSE2_INTRINSICS
    return _mm_sub_ps(v2, _mm_mul_ps(v0, v1));
#elif GP_WASM128_INTRINSICS
    return wasm_f32x4_sub(v2, wasm_f32x4_mul(v0, v1));
#elif GP_NEON64_INTRINSICS
    return vfmsq_f32(v2, v0, v1);
#elif GP_NEON_INTRINSICS
    return vmlsq_f32(v2, v0, v1);
#else
    return Vector4F{ v2.x - (v0.x * v1.x), v2.y - (v0.y * v1.y), v2.z - (v0.z * v1.z), v2.w - (v0.w * v1.w) };
#endif
}

/// @brief Scalar negative multiply-subtract: `v2 - (v0 * s1)`.
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL
    vectorNegMulSub(Vector4FArg v0, const gp::Float32 s1, Vector4FArg v2) noexcept
{
    return vectorNegMulSub(v0, vectorSet(s1), v2);
}

/// @brief Component-wise division (`lhs / rhs`).
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL vectorDiv(Vector4FArg lhs, Vector4FArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_div_ps(lhs, rhs);
#elif GP_WASM128_INTRINSICS
    return wasm_f32x4_div(lhs, rhs);
#elif GP_NEON64_INTRINSICS
    return vdivq_f32(lhs, rhs);
#elif GP_NEON_INTRINSICS
    float32x4_t rec = vrecpeq_f32(rhs);
    rec = vmulq_f32(vrecpsq_f32(rhs, rec), rec);
    rec = vmulq_f32(vrecpsq_f32(rhs, rec), rec);
    return vmulq_f32(lhs, rec);
#else
    return Vector4F{ lhs.x / rhs.x, lhs.y / rhs.y, lhs.z / rhs.z, lhs.w / rhs.w };
#endif
}

/// @brief Component-wise negation (`-input`).
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL vectorNeg(Vector4FArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_xor_ps(input, _mm_set_ps1(-0.0f));
#elif GP_WASM128_INTRINSICS
    return wasm_f32x4_neg(input);
#elif GP_NEON_INTRINSICS
    return vnegq_f32(input);
#else
    return Vector4F{ -input.x, -input.y, -input.z, -input.w };
#endif
}

/// @brief Component-wise absolute value (`abs(input)`).
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL vectorAbs(Vector4FArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    const __m128 absMask = _mm_castsi128_ps(_mm_set1_epi32(static_cast<gp::Int32>(constants::kAbsMaskF)));
    return _mm_and_ps(input, absMask);
#elif GP_WASM128_INTRINSICS
    return wasm_f32x4_abs(input);
#elif GP_NEON_INTRINSICS
    return vabsq_f32(input);
#else
    return Vector4F{ scalarAbs(input.x), scalarAbs(input.y), scalarAbs(input.z), scalarAbs(input.w) };
#endif
}

/// @brief Component-wise reciprocal (`1.0f / input`).
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL vectorReciprocal(Vector4FArg input) noexcept
{
    return vectorDiv(vectorSet(1.0f), input);
}

/// @brief Component-wise square root (`sqrt(input)`).
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL vectorSqrt(Vector4FArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_sqrt_ps(input);
#elif GP_WASM128_INTRINSICS
    return wasm_f32x4_sqrt(input);
#elif GP_NEON64_INTRINSICS
    return vsqrtq_f32(input);
#else
    return Vector4F{ scalarSqrt(input.x), scalarSqrt(input.y), scalarSqrt(input.z), scalarSqrt(input.w) };
#endif
}

/// @brief Component-wise reciprocal square root (`1.0f / sqrt(input)`).
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL vectorSqrtReciprocal(Vector4FArg input) noexcept
{
    return vectorDiv(vectorSet(1.0f), vectorSqrt(input));
}

/// @brief Per-lane bitwise AND of a `Vector4F` and a `Mask4F`.
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL vectorAnd(Vector4FArg lhs, Mask4FArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_and_ps(lhs, rhs);
#elif GP_WASM128_INTRINSICS
    return wasm_v128_and(lhs, rhs);
#elif GP_NEON_INTRINSICS
    return vreinterpretq_f32_u32(vandq_u32(vreinterpretq_u32_f32(lhs), rhs));
#else
    return Vector4F{ bitCast<gp::Float32>(bitCast<gp::UInt32>(lhs.x) & rhs.x),
                     bitCast<gp::Float32>(bitCast<gp::UInt32>(lhs.y) & rhs.y),
                     bitCast<gp::Float32>(bitCast<gp::UInt32>(lhs.z) & rhs.z),
                     bitCast<gp::Float32>(bitCast<gp::UInt32>(lhs.w) & rhs.w) };
#endif
}

/// @brief Per-lane bitwise OR of a `Vector4F` and a `Mask4F`.
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL vectorOr(Vector4FArg lhs, Mask4FArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_or_ps(lhs, rhs);
#elif GP_WASM128_INTRINSICS
    return wasm_v128_or(lhs, rhs);
#elif GP_NEON_INTRINSICS
    return vreinterpretq_f32_u32(vorrq_u32(vreinterpretq_u32_f32(lhs), rhs));
#else
    return Vector4F{ bitCast<gp::Float32>(bitCast<gp::UInt32>(lhs.x) | rhs.x),
                     bitCast<gp::Float32>(bitCast<gp::UInt32>(lhs.y) | rhs.y),
                     bitCast<gp::Float32>(bitCast<gp::UInt32>(lhs.z) | rhs.z),
                     bitCast<gp::Float32>(bitCast<gp::UInt32>(lhs.w) | rhs.w) };
#endif
}

/// @brief Per-lane bitwise XOR of a `Vector4F` and a `Mask4F`.
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL vectorXor(Vector4FArg lhs, Mask4FArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_xor_ps(lhs, rhs);
#elif GP_WASM128_INTRINSICS
    return wasm_v128_xor(lhs, rhs);
#elif GP_NEON_INTRINSICS
    return vreinterpretq_f32_u32(veorq_u32(vreinterpretq_u32_f32(lhs), rhs));
#else
    return Vector4F{ bitCast<gp::Float32>(bitCast<gp::UInt32>(lhs.x) ^ rhs.x),
                     bitCast<gp::Float32>(bitCast<gp::UInt32>(lhs.y) ^ rhs.y),
                     bitCast<gp::Float32>(bitCast<gp::UInt32>(lhs.z) ^ rhs.z),
                     bitCast<gp::Float32>(bitCast<gp::UInt32>(lhs.w) ^ rhs.w) };
#endif
}

/// @brief Per-lane selection: `mask != 0 ? ifTrue : ifFalse`.
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL
    vectorSelect(Mask4FArg mask, Vector4FArg ifTrue, Vector4FArg ifFalse) noexcept
{
#if GP_SSE2_INTRINSICS || GP_WASM128_INTRINSICS || GP_NEON_INTRINSICS
    return detail::selectF32x4(mask, ifTrue, ifFalse);
#else
    return Vector4F{ mask.x != 0u ? ifTrue.x : ifFalse.x,
                     mask.y != 0u ? ifTrue.y : ifFalse.y,
                     mask.z != 0u ? ifTrue.z : ifFalse.z,
                     mask.w != 0u ? ifTrue.w : ifFalse.w };
#endif
}

/// @brief Returns `1.0f` for non-negative lanes and `-1.0f` for negative lanes (including `-0.0f`).
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL vectorSign(Vector4FArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    const __m128 signBit = _mm_and_ps(input, _mm_set_ps1(-0.0f));
    return _mm_or_ps(signBit, _mm_set_ps1(1.0f));
#elif GP_WASM128_INTRINSICS
    const v128_t signBit = wasm_v128_and(input, wasm_f32x4_splat(-0.0f));
    return wasm_v128_or(signBit, wasm_f32x4_splat(1.0f));
#elif GP_NEON_INTRINSICS
    const uint32x4_t signBit = vandq_u32(vreinterpretq_u32_f32(input), vdupq_n_u32(constants::kSignBitF));
    return vreinterpretq_f32_u32(vorrq_u32(signBit, vreinterpretq_u32_f32(vdupq_n_f32(1.0f))));
#else
    return Vector4F{ std::copysign(1.0f, input.x),
                     std::copysign(1.0f, input.y),
                     std::copysign(1.0f, input.z),
                     std::copysign(1.0f, input.w) };
#endif
}

/// @brief Copies the sign bit of `signSource` onto the magnitude of `magnitude`.
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL
    vectorCopySign(Vector4FArg magnitude, Vector4FArg signSource) noexcept
{
#if GP_SSE2_INTRINSICS
    const __m128 signMask = _mm_set_ps1(-0.0f);
    return _mm_or_ps(_mm_andnot_ps(signMask, magnitude), _mm_and_ps(signMask, signSource));
#elif GP_WASM128_INTRINSICS
    const v128_t signMask = wasm_f32x4_splat(-0.0f);
    return wasm_v128_bitselect(signSource, magnitude, signMask);
#elif GP_NEON_INTRINSICS
    return vbslq_f32(vdupq_n_u32(constants::kSignBitF), signSource, magnitude);
#else
    return Vector4F{ std::copysign(magnitude.x, signSource.x),
                     std::copysign(magnitude.y, signSource.y),
                     std::copysign(magnitude.z, signSource.z),
                     std::copysign(magnitude.w, signSource.w) };
#endif
}

/// @brief Component-wise minimum (`rhs < lhs ? rhs : lhs`).
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL vectorMin(Vector4FArg lhs, Vector4FArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_min_ps(rhs, lhs);
#elif GP_WASM128_INTRINSICS
    return wasm_f32x4_pmin(lhs, rhs);
#elif GP_NEON_INTRINSICS
    return vbslq_f32(vcltq_f32(rhs, lhs), rhs, lhs);
#else
    return Vector4F{
        scalarMin(lhs.x, rhs.x), scalarMin(lhs.y, rhs.y), scalarMin(lhs.z, rhs.z), scalarMin(lhs.w, rhs.w)
    };
#endif
}

/// @brief Component-wise maximum (`lhs < rhs ? rhs : lhs`).
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL vectorMax(Vector4FArg lhs, Vector4FArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_max_ps(rhs, lhs);
#elif GP_WASM128_INTRINSICS
    return wasm_f32x4_pmax(lhs, rhs);
#elif GP_NEON_INTRINSICS
    return vbslq_f32(vcltq_f32(lhs, rhs), rhs, lhs);
#else
    return Vector4F{
        scalarMax(lhs.x, rhs.x), scalarMax(lhs.y, rhs.y), scalarMax(lhs.z, rhs.z), scalarMax(lhs.w, rhs.w)
    };
#endif
}

/// @brief Returns the smallest component across all 4 lanes.
[[nodiscard]] GP_FORCEINLINE gp::Float32 GP_SIMD_CALL vectorGetMinComponent(Vector4FArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    const __m128 zwzw = _mm_movehl_ps(input, input);
    const __m128 xzYw = _mm_min_ps(zwzw, input);
    const __m128 yw = _mm_shuffle_ps(xzYw, xzYw, _MM_SHUFFLE(1, 1, 1, 1));
    return _mm_cvtss_f32(_mm_min_ps(yw, xzYw));
#else
    return scalarMin(scalarMin(vectorGetX(input), vectorGetZ(input)), scalarMin(vectorGetY(input), vectorGetW(input)));
#endif
}

/// @brief Returns the largest component across all 4 lanes.
[[nodiscard]] GP_FORCEINLINE gp::Float32 GP_SIMD_CALL vectorGetMaxComponent(Vector4FArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    const __m128 zwzw = _mm_movehl_ps(input, input);
    const __m128 xzYw = _mm_max_ps(zwzw, input);
    const __m128 yw = _mm_shuffle_ps(xzYw, xzYw, _MM_SHUFFLE(1, 1, 1, 1));
    return _mm_cvtss_f32(_mm_max_ps(yw, xzYw));
#else
    return scalarMax(scalarMax(vectorGetX(input), vectorGetZ(input)), scalarMax(vectorGetY(input), vectorGetW(input)));
#endif
}

/// @brief Clamps each lane of `input` to `[minVal, maxVal]`.
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL
    vectorClamp(Vector4FArg input, Vector4FArg minVal, Vector4FArg maxVal) noexcept
{
    return vectorMin(vectorMax(input, minVal), maxVal);
}

/// @brief Component-wise floor (round towards negative infinity).
[[nodiscard]] inline Vector4F GP_SIMD_CALL vectorFloor(Vector4FArg input) noexcept
{
#if GP_SSE4_INTRINSICS
    return _mm_floor_ps(input);
#elif GP_SSE2_INTRINSICS
    const __m128 absMask = _mm_castsi128_ps(_mm_set1_epi32(static_cast<gp::Int32>(constants::kAbsMaskF)));
    const __m128 fractionalLimit = _mm_set_ps1(constants::kNoFractionLimitF);
    const __m128 useOriginal =
        _mm_or_ps(_mm_cmpge_ps(_mm_and_ps(input, absMask), fractionalLimit), _mm_cmpneq_ps(input, input));
    __m128 integerPart = _mm_cvtepi32_ps(_mm_cvtps_epi32(input));
    const __m128 bias = _mm_cvtepi32_ps(_mm_castps_si128(_mm_cmpgt_ps(integerPart, input)));
    integerPart = _mm_or_ps(_mm_add_ps(integerPart, bias), _mm_and_ps(input, _mm_set_ps1(-0.0f)));
    return detail::selectF32x4(useOriginal, input, integerPart);
#elif GP_WASM128_INTRINSICS
    return wasm_f32x4_floor(input);
#elif GP_NEON64_INTRINSICS
    return vrndmq_f32(input);
#else
    return Vector4F{ scalarFloor(vectorGetX(input)),
                     scalarFloor(vectorGetY(input)),
                     scalarFloor(vectorGetZ(input)),
                     scalarFloor(vectorGetW(input)) };
#endif
}

/// @brief Component-wise ceil (round towards positive infinity).
[[nodiscard]] inline Vector4F GP_SIMD_CALL vectorCeil(Vector4FArg input) noexcept
{
#if GP_SSE4_INTRINSICS
    return _mm_ceil_ps(input);
#elif GP_SSE2_INTRINSICS
    const __m128 absMask = _mm_castsi128_ps(_mm_set1_epi32(static_cast<gp::Int32>(constants::kAbsMaskF)));
    const __m128 fractionalLimit = _mm_set_ps1(constants::kNoFractionLimitF);
    const __m128 useOriginal =
        _mm_or_ps(_mm_cmpge_ps(_mm_and_ps(input, absMask), fractionalLimit), _mm_cmpneq_ps(input, input));
    __m128 integerPart = _mm_cvtepi32_ps(_mm_cvtps_epi32(input));
    const __m128 bias = _mm_cvtepi32_ps(_mm_castps_si128(_mm_cmplt_ps(integerPart, input)));
    integerPart = _mm_or_ps(_mm_sub_ps(integerPart, bias), _mm_and_ps(input, _mm_set_ps1(-0.0f)));
    return detail::selectF32x4(useOriginal, input, integerPart);
#elif GP_WASM128_INTRINSICS
    return wasm_f32x4_ceil(input);
#elif GP_NEON64_INTRINSICS
    return vrndpq_f32(input);
#else
    return Vector4F{ scalarCeil(vectorGetX(input)),
                     scalarCeil(vectorGetY(input)),
                     scalarCeil(vectorGetZ(input)),
                     scalarCeil(vectorGetW(input)) };
#endif
}

/// @brief Component-wise symmetric rounding (ties away from zero).
[[nodiscard]] inline Vector4F GP_SIMD_CALL vectorRoundSymmetric(Vector4FArg input) noexcept
{
#if GP_SSE4_INTRINSICS
    const __m128 signMask = _mm_set_ps1(-0.0f);
    const __m128 sign = _mm_and_ps(input, signMask);
    const __m128 integerPart = _mm_round_ps(input, _MM_FROUND_TO_ZERO | _MM_FROUND_NO_EXC);
    const __m128 absFraction = _mm_andnot_ps(signMask, _mm_sub_ps(input, integerPart));
    const __m128 isHalfOrMore = _mm_cmpge_ps(absFraction, _mm_set_ps1(0.5f));
    const __m128 bias = _mm_and_ps(isHalfOrMore, _mm_or_ps(sign, _mm_set_ps1(1.0f)));
    return _mm_or_ps(_mm_add_ps(integerPart, bias), sign);
#elif GP_SSE2_INTRINSICS
    const __m128 absMask = _mm_castsi128_ps(_mm_set1_epi32(static_cast<gp::Int32>(constants::kAbsMaskF)));
    const __m128 fractionalLimit = _mm_set_ps1(constants::kNoFractionLimitF);
    const __m128 isInputSmall = _mm_cmplt_ps(_mm_and_ps(input, absMask), fractionalLimit);
    const __m128 signMask = _mm_set_ps1(-0.0f);
    const __m128 sign = _mm_and_ps(input, signMask);

    __m128 integerPart = _mm_cvtepi32_ps(_mm_cvttps_epi32(input));
    const __m128 absFraction = _mm_and_ps(_mm_sub_ps(input, integerPart), absMask);
    const __m128 isHalfOrMore = _mm_cmpge_ps(absFraction, _mm_set_ps1(0.5f));
    const __m128 bias = _mm_and_ps(isHalfOrMore, _mm_or_ps(sign, _mm_set_ps1(1.0f)));
    integerPart = _mm_or_ps(_mm_add_ps(integerPart, bias), sign);
    return detail::selectF32x4(isInputSmall, integerPart, input);
#elif GP_NEON64_INTRINSICS
    return vrndaq_f32(input);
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
[[nodiscard]] inline Vector4F GP_SIMD_CALL vectorRoundBankers(Vector4FArg input) noexcept
{
#if GP_SSE4_INTRINSICS
    return _mm_round_ps(input, _MM_FROUND_TO_NEAREST_INT | _MM_FROUND_NO_EXC);
#elif GP_SSE2_INTRINSICS
    const __m128 signMask = _mm_set_ps1(-0.0f);
    const __m128 sign = _mm_and_ps(input, signMask);
    const __m128 fractionalLimit = _mm_set_ps1(constants::kNoFractionLimitF);
    const __m128 truncatingOffset = _mm_or_ps(sign, fractionalLimit);
    __m128 integerPart = _mm_sub_ps(_mm_add_ps(input, truncatingOffset), truncatingOffset);
    integerPart = _mm_or_ps(integerPart, sign);

    const __m128 absMask = _mm_castsi128_ps(_mm_set1_epi32(static_cast<gp::Int32>(constants::kAbsMaskF)));
    const __m128 isInputLarge = _mm_cmpge_ps(_mm_and_ps(input, absMask), fractionalLimit);
    return detail::selectF32x4(isInputLarge, input, integerPart);
#elif GP_WASM128_INTRINSICS
    return wasm_f32x4_nearest(input);
#elif GP_NEON64_INTRINSICS
    return vrndnq_f32(input);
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
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL vectorFraction(Vector4FArg input) noexcept
{
    return vectorSub(input, vectorFloor(input));
}

/// @brief Component-wise linear interpolation: `((1 - alpha) * start) + (alpha * end)`.
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL
    vectorLerp(Vector4FArg start, Vector4FArg end, const gp::Float32 alpha) noexcept
{
    return vectorMulAdd(end, alpha, vectorNegMulSub(start, alpha, start));
}

/// @brief Per-lane linear interpolation with a vector `alpha`.
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL
    vectorLerp(Vector4FArg start, Vector4FArg end, Vector4FArg alpha) noexcept
{
    return vectorMulAdd(end, alpha, vectorNegMulSub(start, alpha, start));
}

/// @brief 4D dot product returned broadcast across all four lanes of a `Vector4F`.
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL vectorDotAsVector(Vector4FArg lhs, Vector4FArg rhs) noexcept
{
#if GP_SSE4_INTRINSICS
    return _mm_dp_ps(lhs, rhs, 0xFF);
#elif GP_SSE2_INTRINSICS
    const __m128 mul = _mm_mul_ps(lhs, rhs);
    const __m128 shuf = _mm_shuffle_ps(mul, mul, _MM_SHUFFLE(2, 3, 0, 1));
    const __m128 sums = _mm_add_ps(mul, shuf);
    const __m128 shuf2 = _mm_shuffle_ps(sums, sums, _MM_SHUFFLE(1, 0, 3, 2));
    return _mm_add_ps(sums, shuf2);
#elif GP_NEON64_INTRINSICS
    return vdupq_n_f32(vaddvq_f32(vmulq_f32(lhs, rhs)));
#elif GP_NEON_INTRINSICS
    const float32x4_t mul = vmulq_f32(lhs, rhs);
    const float32x2_t sum = vadd_f32(vget_low_f32(mul), vget_high_f32(mul));
    const float32x2_t res = vpadd_f32(sum, sum);
    return vcombine_f32(res, res);
#else
    const gp::Float32 d = (vectorGetX(lhs) * vectorGetX(rhs)) + (vectorGetY(lhs) * vectorGetY(rhs)) +
                          (vectorGetZ(lhs) * vectorGetZ(rhs)) + (vectorGetW(lhs) * vectorGetW(rhs));
    return vectorSet(d);
#endif
}

/// @brief 4D dot product returned as `ScalarF`.
[[nodiscard]] GP_FORCEINLINE ScalarF GP_SIMD_CALL vectorDotAsScalar(Vector4FArg lhs, Vector4FArg rhs) noexcept
{
    return vectorGetXAsScalar(vectorDotAsVector(lhs, rhs));
}

/// @brief 4D dot product returned as `Float32`.
[[nodiscard]] GP_FORCEINLINE gp::Float32 GP_SIMD_CALL vectorDot(Vector4FArg lhs, Vector4FArg rhs) noexcept
{
    return vectorGetX(vectorDotAsVector(lhs, rhs));
}

/// @brief 3D dot product (`[xyz]` only) returned broadcast across all four lanes.
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL vectorDot3AsVector(Vector4FArg lhs, Vector4FArg rhs) noexcept
{
#if GP_SSE4_INTRINSICS
    return _mm_dp_ps(lhs, rhs, 0x7F);
#elif GP_SSE2_INTRINSICS
    const __m128 mul = _mm_mul_ps(lhs, rhs);
    const __m128 x = _mm_shuffle_ps(mul, mul, _MM_SHUFFLE(0, 0, 0, 0));
    const __m128 y = _mm_shuffle_ps(mul, mul, _MM_SHUFFLE(1, 1, 1, 1));
    const __m128 z = _mm_shuffle_ps(mul, mul, _MM_SHUFFLE(2, 2, 2, 2));
    return _mm_add_ps(_mm_add_ps(x, y), z);
#else
    const gp::Float32 d =
        (vectorGetX(lhs) * vectorGetX(rhs)) + (vectorGetY(lhs) * vectorGetY(rhs)) + (vectorGetZ(lhs) * vectorGetZ(rhs));
    return vectorSet(d);
#endif
}

/// @brief 3D dot product (`[xyz]` only) returned as `ScalarF`.
[[nodiscard]] GP_FORCEINLINE ScalarF GP_SIMD_CALL vectorDot3AsScalar(Vector4FArg lhs, Vector4FArg rhs) noexcept
{
    return vectorGetXAsScalar(vectorDot3AsVector(lhs, rhs));
}

/// @brief 3D dot product (`[xyz]` only) returned as `Float32`.
[[nodiscard]] GP_FORCEINLINE gp::Float32 GP_SIMD_CALL vectorDot3(Vector4FArg lhs, Vector4FArg rhs) noexcept
{
    return vectorGetX(vectorDot3AsVector(lhs, rhs));
}

/// @brief 2D dot product (`[xy]` only) returned broadcast across all four lanes.
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL vectorDot2AsVector(Vector4FArg lhs, Vector4FArg rhs) noexcept
{
#if GP_SSE4_INTRINSICS
    return _mm_dp_ps(lhs, rhs, 0x3F);
#elif GP_SSE2_INTRINSICS
    const __m128 mul = _mm_mul_ps(lhs, rhs);
    const __m128 x = _mm_shuffle_ps(mul, mul, _MM_SHUFFLE(0, 0, 0, 0));
    const __m128 y = _mm_shuffle_ps(mul, mul, _MM_SHUFFLE(1, 1, 1, 1));
    return _mm_add_ps(x, y);
#else
    const gp::Float32 d = (vectorGetX(lhs) * vectorGetX(rhs)) + (vectorGetY(lhs) * vectorGetY(rhs));
    return vectorSet(d);
#endif
}

/// @brief 2D dot product (`[xy]` only) returned as `Float32`.
[[nodiscard]] GP_FORCEINLINE gp::Float32 GP_SIMD_CALL vectorDot2(Vector4FArg lhs, Vector4FArg rhs) noexcept
{
    return vectorGetX(vectorDot2AsVector(lhs, rhs));
}

/// @brief 3D cross product of `[xyz]` (`[w]` is undefined).
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL vectorCross3(Vector4FArg lhs, Vector4FArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    const __m128 lhsYZX = _mm_shuffle_ps(lhs, lhs, _MM_SHUFFLE(3, 0, 2, 1));
    const __m128 rhsYZX = _mm_shuffle_ps(rhs, rhs, _MM_SHUFFLE(3, 0, 2, 1));
    const __m128 tmp = _mm_sub_ps(_mm_mul_ps(lhs, rhsYZX), _mm_mul_ps(lhsYZX, rhs));
    return _mm_shuffle_ps(tmp, tmp, _MM_SHUFFLE(3, 0, 2, 1));
#else
    const gp::Float32 lx = vectorGetX(lhs);
    const gp::Float32 ly = vectorGetY(lhs);
    const gp::Float32 lz = vectorGetZ(lhs);
    const gp::Float32 rx = vectorGetX(rhs);
    const gp::Float32 ry = vectorGetY(rhs);
    const gp::Float32 rz = vectorGetZ(rhs);
    return vectorSet((ly * rz) - (lz * ry), (lz * rx) - (lx * rz), (lx * ry) - (ly * rx), 0.0f);
#endif
}

/// @brief 4D squared length.
[[nodiscard]] GP_FORCEINLINE gp::Float32 GP_SIMD_CALL vectorLengthSquared(Vector4FArg input) noexcept
{
    return vectorDot(input, input);
}

/// @brief 3D squared length.
[[nodiscard]] GP_FORCEINLINE gp::Float32 GP_SIMD_CALL vectorLengthSquared3(Vector4FArg input) noexcept
{
    return vectorDot3(input, input);
}

/// @brief 2D squared length.
[[nodiscard]] GP_FORCEINLINE gp::Float32 GP_SIMD_CALL vectorLengthSquared2(Vector4FArg input) noexcept
{
    return vectorDot2(input, input);
}

/// @brief 4D length.
[[nodiscard]] GP_FORCEINLINE gp::Float32 GP_SIMD_CALL vectorLength(Vector4FArg input) noexcept
{
    return scalarSqrt(vectorLengthSquared(input));
}

/// @brief 3D length.
[[nodiscard]] GP_FORCEINLINE gp::Float32 GP_SIMD_CALL vectorLength3(Vector4FArg input) noexcept
{
    return scalarSqrt(vectorLengthSquared3(input));
}

/// @brief 4D reciprocal length (`1 / length`).
[[nodiscard]] GP_FORCEINLINE gp::Float32 GP_SIMD_CALL vectorLengthReciprocal(Vector4FArg input) noexcept
{
    return scalarSqrtReciprocal(vectorLengthSquared(input));
}

/// @brief 3D reciprocal length (`1 / length3`).
[[nodiscard]] GP_FORCEINLINE gp::Float32 GP_SIMD_CALL vectorLengthReciprocal3(Vector4FArg input) noexcept
{
    return scalarSqrtReciprocal(vectorLengthSquared3(input));
}

/// @brief 2D reciprocal length (`1 / length2`).
[[nodiscard]] GP_FORCEINLINE gp::Float32 GP_SIMD_CALL vectorLengthReciprocal2(Vector4FArg input) noexcept
{
    return scalarSqrtReciprocal(vectorLengthSquared2(input));
}

/// @brief 3D Euclidean distance between two points.
[[nodiscard]] GP_FORCEINLINE gp::Float32 GP_SIMD_CALL vectorDistance3(Vector4FArg a, Vector4FArg b) noexcept
{
    return vectorLength3(vectorSub(a, b));
}

/// @brief 3D squared Euclidean distance between two points.
[[nodiscard]] GP_FORCEINLINE gp::Float32 GP_SIMD_CALL vectorDistanceSquared3(Vector4FArg a, Vector4FArg b) noexcept
{
    return vectorLengthSquared3(vectorSub(a, b));
}

/// @brief Normalizes a 4D vector (returns `fallback` if length squared is below `threshold`).
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL vectorNormalize(
    Vector4FArg input, Vector4FArg fallback = vectorZeroF(), const gp::Float32 threshold = 1.0e-8f
) noexcept
{
    const Vector4F lenSq = vectorDotAsVector(input, input);
    if (vectorGetX(lenSq) >= threshold)
    {
        return vectorMul(input, vectorSqrtReciprocal(lenSq));
    }
    return fallback;
}

/// @brief Normalizes `[xyz]` of a vector (`[w]` is undefined; returns `fallback` if near zero).
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL vectorNormalize3(
    Vector4FArg input, Vector4FArg fallback = vectorZeroF(), const gp::Float32 threshold = 1.0e-8f
) noexcept
{
    const Vector4F lenSq = vectorDot3AsVector(input, input);
    if (vectorGetX(lenSq) >= threshold)
    {
        return vectorMul(input, vectorSqrtReciprocal(lenSq));
    }
    return fallback;
}

/// @brief Normalizes `[xy]` of a vector (`[zw]` undefined; returns `fallback` if near zero).
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL vectorNormalize2(
    Vector4FArg input, Vector4FArg fallback = vectorZeroF(), const gp::Float32 threshold = 1.0e-8f
) noexcept
{
    const Vector4F lenSq = vectorDot2AsVector(input, input);
    if (vectorGetX(lenSq) >= threshold)
    {
        return vectorMul(input, vectorSqrtReciprocal(lenSq));
    }
    return fallback;
}

/// @brief Returns true if the 4D vector has unit length within `threshold`.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorIsNormalized(
    Vector4FArg input, const gp::Float32 threshold = constants::kDefaultThreshold<gp::Float32>
) noexcept
{
    return scalarAbs(vectorLengthSquared(input) - 1.0f) <= threshold;
}

/// @brief Returns true if `[xyz]` has unit length within `threshold`.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorIsNormalized3(
    Vector4FArg input, const gp::Float32 threshold = constants::kDefaultThreshold<gp::Float32>
) noexcept
{
    return scalarAbs(vectorLengthSquared3(input) - 1.0f) <= threshold;
}

/// @brief Component-wise natural exponential (`e^input`).
[[nodiscard]] inline Vector4F GP_SIMD_CALL vectorExp(Vector4FArg input) noexcept
{
#if GP_SSE2_INTRINSICS || GP_WASM128_INTRINSICS || GP_NEON_INTRINSICS
    return detail::expF32x4(input);
#else
    return Vector4F{
        detail::expF32(input.x), detail::expF32(input.y), detail::expF32(input.z), detail::expF32(input.w)
    };
#endif
}

/// @brief Component-wise natural logarithm (`ln(input)`).
[[nodiscard]] inline Vector4F GP_SIMD_CALL vectorLog(Vector4FArg input) noexcept
{
#if GP_SSE2_INTRINSICS || GP_WASM128_INTRINSICS || GP_NEON_INTRINSICS
    return detail::logF32x4(input);
#else
    return Vector4F{
        detail::logF32(input.x), detail::logF32(input.y), detail::logF32(input.z), detail::logF32(input.w)
    };
#endif
}

/// @brief Component-wise power (`base^exponent`) for positive bases.
[[nodiscard]] inline Vector4F GP_SIMD_CALL vectorPow(Vector4FArg base, Vector4FArg exponent) noexcept
{
    return vectorExp(vectorMul(vectorLog(base), exponent));
}

/// @brief Component-wise exponential interpolation: `start * (end / start)^alpha`.
[[nodiscard]] inline Vector4F GP_SIMD_CALL
    vectorEerp(Vector4FArg start, Vector4FArg end, const gp::Float32 alpha) noexcept
{
    return vectorMul(start, vectorExp(vectorMul(vectorLog(vectorDiv(end, start)), alpha)));
}

/// @brief Component-wise sine (radians).
[[nodiscard]] inline Vector4F GP_SIMD_CALL vectorSin(Vector4FArg angle) noexcept
{
    Vector4F quotient = vectorMul(angle, constants::kOneDivTwoPi<gp::Float32>);
    quotient = vectorRoundBankers(quotient);
    const Vector4F x0 = vectorNegMulSub(quotient, constants::kTwoPi<gp::Float32>, angle);

    const Vector4F reference = vectorCopySign(vectorSet(constants::kPi<gp::Float32>), x0);
    const Vector4F reflection = vectorSub(reference, x0);
    const Vector4F xAbs = vectorAbs(x0);
#if GP_SSE2_INTRINSICS
    const Mask4F isSmall = _mm_cmple_ps(xAbs, _mm_set_ps1(constants::kHalfPi<gp::Float32>));
#elif GP_WASM128_INTRINSICS
    const Mask4F isSmall = wasm_f32x4_le(xAbs, wasm_f32x4_splat(constants::kHalfPi<gp::Float32>));
#elif GP_NEON_INTRINSICS
    const Mask4F isSmall = vcleq_f32(xAbs, vdupq_n_f32(constants::kHalfPi<gp::Float32>));
#else
    const Mask4F isSmall = maskSet(
        xAbs.x <= constants::kHalfPi<gp::Float32>,
        xAbs.y <= constants::kHalfPi<gp::Float32>,
        xAbs.z <= constants::kHalfPi<gp::Float32>,
        xAbs.w <= constants::kHalfPi<gp::Float32>
    );
#endif
    const Vector4F x = vectorSelect(isSmall, x0, reflection);
    const Vector4F x2 = vectorMul(x, x);

    Vector4F result = vectorMulAdd(x2, -2.3828544692960918e-8f, vectorSet(2.7521557770526783e-6f));
    result = vectorMulAdd(result, x2, vectorSet(-1.9840782426250314e-4f));
    result = vectorMulAdd(result, x2, vectorSet(8.3333303183525942e-3f));
    result = vectorMulAdd(result, x2, vectorSet(-1.6666666601721269e-1f));
    result = vectorMulAdd(result, x2, vectorSet(1.0f));
    return vectorMul(result, x);
}

/// @brief Component-wise cosine (radians).
[[nodiscard]] inline Vector4F GP_SIMD_CALL vectorCos(Vector4FArg angle) noexcept
{
    Vector4F quotient = vectorMul(angle, constants::kOneDivTwoPi<gp::Float32>);
    quotient = vectorRoundBankers(quotient);
    const Vector4F x0 = vectorNegMulSub(quotient, constants::kTwoPi<gp::Float32>, angle);

    const Vector4F reference = vectorCopySign(vectorSet(constants::kPi<gp::Float32>), x0);
    const Vector4F reflection = vectorSub(reference, x0);
    const Vector4F xAbs = vectorAbs(x0);
#if GP_SSE2_INTRINSICS
    const Mask4F isSmall = _mm_cmple_ps(xAbs, _mm_set_ps1(constants::kHalfPi<gp::Float32>));
#elif GP_WASM128_INTRINSICS
    const Mask4F isSmall = wasm_f32x4_le(xAbs, wasm_f32x4_splat(constants::kHalfPi<gp::Float32>));
#elif GP_NEON_INTRINSICS
    const Mask4F isSmall = vcleq_f32(xAbs, vdupq_n_f32(constants::kHalfPi<gp::Float32>));
#else
    const Mask4F isSmall = maskSet(
        xAbs.x <= constants::kHalfPi<gp::Float32>,
        xAbs.y <= constants::kHalfPi<gp::Float32>,
        xAbs.z <= constants::kHalfPi<gp::Float32>,
        xAbs.w <= constants::kHalfPi<gp::Float32>
    );
#endif
    const Vector4F x = vectorSelect(isSmall, x0, reflection);
    const Vector4F x2 = vectorMul(x, x);

    Vector4F result = vectorMulAdd(x2, -2.6051615464872668e-7f, vectorSet(2.4760495088926859e-5f));
    result = vectorMulAdd(result, x2, vectorSet(-1.3888377661039897e-3f));
    result = vectorMulAdd(result, x2, vectorSet(4.1666638865338612e-2f));
    result = vectorMulAdd(result, x2, vectorSet(-4.9999999508695869e-1f));
    result = vectorMulAdd(result, x2, vectorSet(1.0f));

    return vectorSelect(isSmall, result, vectorNeg(result));
}

/// @brief Computes both sine and cosine of each lane of `angle`.
inline void GP_SIMD_CALL vectorSinCos(Vector4FArg angle, Vector4F& outSin, Vector4F& outCos) noexcept
{
    outSin = vectorSin(angle);
    outCos = vectorCos(angle);
}

/// @brief Component-wise tangent (radians).
[[nodiscard]] inline Vector4F GP_SIMD_CALL vectorTan(Vector4FArg angle) noexcept
{
    return vectorDiv(vectorSin(angle), vectorCos(angle));
}

/// @brief Component-wise arc-sine (`value` in `[-1, 1]`).
[[nodiscard]] inline Vector4F GP_SIMD_CALL vectorAsin(Vector4FArg value) noexcept
{
    const Vector4F absVal = vectorAbs(value);
    Vector4F result = vectorMulAdd(absVal, -1.2690614339589956e-3f, vectorSet(6.7072304676685235e-3f));
    result = vectorMulAdd(result, absVal, vectorSet(-1.7162031184398074e-2f));
    result = vectorMulAdd(result, absVal, vectorSet(3.0961594977611639e-2f));
    result = vectorMulAdd(result, absVal, vectorSet(-5.0207843052845647e-2f));
    result = vectorMulAdd(result, absVal, vectorSet(8.8986946573346160e-2f));
    result = vectorMulAdd(result, absVal, vectorSet(-2.1459960076929829e-1f));
    result = vectorMulAdd(result, absVal, vectorSet(1.5707963267948966f));

    result = vectorMul(result, vectorSqrt(vectorSub(vectorSet(1.0f), absVal)));
    result = vectorSub(vectorSet(constants::kHalfPi<gp::Float32>), result);
    return vectorCopySign(result, value);
}

/// @brief Component-wise arc-cosine (`value` in `[-1, 1]`).
[[nodiscard]] inline Vector4F GP_SIMD_CALL vectorAcos(Vector4FArg value) noexcept
{
    return vectorSub(vectorSet(constants::kHalfPi<gp::Float32>), vectorAsin(value));
}

/// @brief Component-wise arc-tangent.
[[nodiscard]] inline Vector4F GP_SIMD_CALL vectorAtan(Vector4FArg value) noexcept
{
    const Vector4F absVal = vectorAbs(value);
    const Vector4F one = vectorSet(1.0f);
#if GP_SSE2_INTRINSICS
    const Mask4F isLarger = _mm_cmpgt_ps(absVal, one);
#elif GP_WASM128_INTRINSICS
    const Mask4F isLarger = wasm_f32x4_gt(absVal, one);
#elif GP_NEON_INTRINSICS
    const Mask4F isLarger = vcgtq_f32(absVal, one);
#else
    const Mask4F isLarger = maskSet(absVal.x > 1.0f, absVal.y > 1.0f, absVal.z > 1.0f, absVal.w > 1.0f);
#endif
    const Vector4F x = vectorSelect(isLarger, vectorDiv(one, absVal), absVal);
    const Vector4F x2 = vectorMul(x, x);

    Vector4F result = vectorMulAdd(x2, 7.2128853633444123e-3f, vectorSet(-3.5059680836411644e-2f));
    result = vectorMulAdd(result, x2, vectorSet(8.1675882859940430e-2f));
    result = vectorMulAdd(result, x2, vectorSet(-1.3374657325451267e-1f));
    result = vectorMulAdd(result, x2, vectorSet(1.9856563505717162e-1f));
    result = vectorMulAdd(result, x2, vectorSet(-3.3324998579202170e-1f));
    result = vectorMulAdd(result, x2, one);
    result = vectorMul(result, x);

    result = vectorSelect(isLarger, vectorSub(vectorSet(constants::kHalfPi<gp::Float32>), result), result);
    return vectorCopySign(result, value);
}

/// @brief Component-wise quadrant-aware arc-tangent (`atan2(y, x)`).
[[nodiscard]] inline Vector4F GP_SIMD_CALL vectorAtan2(Vector4FArg y, Vector4FArg x) noexcept
{
    const Vector4F zero = vectorZeroF();
#if GP_SSE2_INTRINSICS
    const Mask4F isXZero = _mm_cmpeq_ps(x, zero);
    const Mask4F isYZero = _mm_cmpeq_ps(y, zero);
    const Mask4F isXPos = _mm_cmpgt_ps(x, zero);
#elif GP_WASM128_INTRINSICS
    const Mask4F isXZero = wasm_f32x4_eq(x, zero);
    const Mask4F isYZero = wasm_f32x4_eq(y, zero);
    const Mask4F isXPos = wasm_f32x4_gt(x, zero);
#elif GP_NEON_INTRINSICS
    const Mask4F isXZero = vceqq_f32(x, zero);
    const Mask4F isYZero = vceqq_f32(y, zero);
    const Mask4F isXPos = vcgtq_f32(x, zero);
#else
    const Mask4F isXZero = maskSet(x.x == 0.0f, x.y == 0.0f, x.z == 0.0f, x.w == 0.0f);
    const Mask4F isYZero = maskSet(y.x == 0.0f, y.y == 0.0f, y.z == 0.0f, y.w == 0.0f);
    const Mask4F isXPos = maskSet(x.x > 0.0f, x.y > 0.0f, x.z > 0.0f, x.w > 0.0f);
#endif
    const Mask4F bothZero = maskAnd(isXZero, isYZero);
    const Vector4F halfPi = vectorSet(constants::kHalfPi<gp::Float32>);
    const Vector4F pi = vectorSet(constants::kPi<gp::Float32>);

    Vector4F offset = vectorCopySign(vectorSelect(isXZero, halfPi, pi), y);
    offset = vectorSelect(isXPos, zero, offset);
    offset = vectorSelect(bothZero, zero, offset);

    Vector4F value = vectorAtan(vectorDiv(y, x));
    value = vectorSelect(isXZero, zero, value);
    value = vectorSelect(bothZero, zero, value);
    return vectorAdd(value, offset);
}

/// @brief Per-lane equality (`lhs == rhs`).
[[nodiscard]] GP_FORCEINLINE Mask4F GP_SIMD_CALL vectorEqual(Vector4FArg lhs, Vector4FArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_cmpeq_ps(lhs, rhs);
#elif GP_WASM128_INTRINSICS
    return wasm_f32x4_eq(lhs, rhs);
#elif GP_NEON_INTRINSICS
    return vceqq_f32(lhs, rhs);
#else
    return maskSet(lhs.x == rhs.x, lhs.y == rhs.y, lhs.z == rhs.z, lhs.w == rhs.w);
#endif
}

/// @brief Per-lane inequality (`lhs != rhs`).
[[nodiscard]] GP_FORCEINLINE Mask4F GP_SIMD_CALL vectorNotEqual(Vector4FArg lhs, Vector4FArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_cmpneq_ps(lhs, rhs);
#elif GP_WASM128_INTRINSICS
    return wasm_f32x4_ne(lhs, rhs);
#elif GP_NEON_INTRINSICS
    return vmvnq_u32(vceqq_f32(lhs, rhs));
#else
    return maskSet(lhs.x != rhs.x, lhs.y != rhs.y, lhs.z != rhs.z, lhs.w != rhs.w);
#endif
}

/// @brief Per-lane less-than (`lhs < rhs`).
[[nodiscard]] GP_FORCEINLINE Mask4F GP_SIMD_CALL vectorLessThan(Vector4FArg lhs, Vector4FArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_cmplt_ps(lhs, rhs);
#elif GP_WASM128_INTRINSICS
    return wasm_f32x4_lt(lhs, rhs);
#elif GP_NEON_INTRINSICS
    return vcltq_f32(lhs, rhs);
#else
    return maskSet(lhs.x < rhs.x, lhs.y < rhs.y, lhs.z < rhs.z, lhs.w < rhs.w);
#endif
}

/// @brief Per-lane less-than-or-equal (`lhs <= rhs`).
[[nodiscard]] GP_FORCEINLINE Mask4F GP_SIMD_CALL vectorLessEqual(Vector4FArg lhs, Vector4FArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_cmple_ps(lhs, rhs);
#elif GP_WASM128_INTRINSICS
    return wasm_f32x4_le(lhs, rhs);
#elif GP_NEON_INTRINSICS
    return vcleq_f32(lhs, rhs);
#else
    return maskSet(lhs.x <= rhs.x, lhs.y <= rhs.y, lhs.z <= rhs.z, lhs.w <= rhs.w);
#endif
}

/// @brief Per-lane greater-than (`lhs > rhs`).
[[nodiscard]] GP_FORCEINLINE Mask4F GP_SIMD_CALL vectorGreaterThan(Vector4FArg lhs, Vector4FArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_cmpgt_ps(lhs, rhs);
#elif GP_WASM128_INTRINSICS
    return wasm_f32x4_gt(lhs, rhs);
#elif GP_NEON_INTRINSICS
    return vcgtq_f32(lhs, rhs);
#else
    return maskSet(lhs.x > rhs.x, lhs.y > rhs.y, lhs.z > rhs.z, lhs.w > rhs.w);
#endif
}

/// @brief Per-lane greater-than-or-equal (`lhs >= rhs`).
[[nodiscard]] GP_FORCEINLINE Mask4F GP_SIMD_CALL vectorGreaterEqual(Vector4FArg lhs, Vector4FArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_cmpge_ps(lhs, rhs);
#elif GP_WASM128_INTRINSICS
    return wasm_f32x4_ge(lhs, rhs);
#elif GP_NEON_INTRINSICS
    return vcgeq_f32(lhs, rhs);
#else
    return maskSet(lhs.x >= rhs.x, lhs.y >= rhs.y, lhs.z >= rhs.z, lhs.w >= rhs.w);
#endif
}

/// @brief Per-lane near-equality (`abs(lhs - rhs) <= threshold`).
[[nodiscard]] GP_FORCEINLINE Mask4F GP_SIMD_CALL vectorNearEqual(
    Vector4FArg lhs, Vector4FArg rhs, const gp::Float32 threshold = constants::kDefaultThreshold<gp::Float32>
) noexcept
{
    return vectorLessEqual(vectorAbs(vectorSub(lhs, rhs)), vectorSet(threshold));
}

/// @brief Per-lane finiteness check (true when lane is neither NaN nor Inf).
[[nodiscard]] GP_FORCEINLINE Mask4F GP_SIMD_CALL vectorFinite(Vector4FArg input) noexcept
{
    const Vector4F infinity = vectorSet(gp::NumericLimits<gp::Float32>::infinity());
    return vectorLessThan(vectorAbs(input), infinity);
}

/// @brief Returns true if all 4 lanes are finite.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorIsFinite(Vector4FArg input) noexcept
{
    return maskAllTrue(vectorFinite(input));
}

/// @brief Returns true if `[xy]` lanes are finite.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorIsFinite2(Vector4FArg input) noexcept
{
    return maskAllTrue2(vectorFinite(input));
}

/// @brief Returns true if `[xyz]` lanes are finite.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorIsFinite3(Vector4FArg input) noexcept
{
    return maskAllTrue3(vectorFinite(input));
}

/// @brief Reduction predicates (all/any for 4, 3, and 2 lanes).
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAllEqual(Vector4FArg lhs, Vector4FArg rhs) noexcept
{
    return maskAllTrue(vectorEqual(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAllEqual2(Vector4FArg lhs, Vector4FArg rhs) noexcept
{
    return maskAllTrue2(vectorEqual(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAllEqual3(Vector4FArg lhs, Vector4FArg rhs) noexcept
{
    return maskAllTrue3(vectorEqual(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAnyEqual(Vector4FArg lhs, Vector4FArg rhs) noexcept
{
    return maskAnyTrue(vectorEqual(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAnyEqual2(Vector4FArg lhs, Vector4FArg rhs) noexcept
{
    return maskAnyTrue2(vectorEqual(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAnyEqual3(Vector4FArg lhs, Vector4FArg rhs) noexcept
{
    return maskAnyTrue3(vectorEqual(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAllNotEqual(Vector4FArg lhs, Vector4FArg rhs) noexcept
{
    return maskAllTrue(vectorNotEqual(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAllNotEqual2(Vector4FArg lhs, Vector4FArg rhs) noexcept
{
    return maskAllTrue2(vectorNotEqual(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAllNotEqual3(Vector4FArg lhs, Vector4FArg rhs) noexcept
{
    return maskAllTrue3(vectorNotEqual(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAnyNotEqual(Vector4FArg lhs, Vector4FArg rhs) noexcept
{
    return maskAnyTrue(vectorNotEqual(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAnyNotEqual2(Vector4FArg lhs, Vector4FArg rhs) noexcept
{
    return maskAnyTrue2(vectorNotEqual(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAnyNotEqual3(Vector4FArg lhs, Vector4FArg rhs) noexcept
{
    return maskAnyTrue3(vectorNotEqual(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAllLessThan(Vector4FArg lhs, Vector4FArg rhs) noexcept
{
    return maskAllTrue(vectorLessThan(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAllLessThan2(Vector4FArg lhs, Vector4FArg rhs) noexcept
{
    return maskAllTrue2(vectorLessThan(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAllLessThan3(Vector4FArg lhs, Vector4FArg rhs) noexcept
{
    return maskAllTrue3(vectorLessThan(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAnyLessThan(Vector4FArg lhs, Vector4FArg rhs) noexcept
{
    return maskAnyTrue(vectorLessThan(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAnyLessThan2(Vector4FArg lhs, Vector4FArg rhs) noexcept
{
    return maskAnyTrue2(vectorLessThan(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAnyLessThan3(Vector4FArg lhs, Vector4FArg rhs) noexcept
{
    return maskAnyTrue3(vectorLessThan(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAllLessEqual(Vector4FArg lhs, Vector4FArg rhs) noexcept
{
    return maskAllTrue(vectorLessEqual(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAllLessEqual2(Vector4FArg lhs, Vector4FArg rhs) noexcept
{
    return maskAllTrue2(vectorLessEqual(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAllLessEqual3(Vector4FArg lhs, Vector4FArg rhs) noexcept
{
    return maskAllTrue3(vectorLessEqual(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAnyLessEqual(Vector4FArg lhs, Vector4FArg rhs) noexcept
{
    return maskAnyTrue(vectorLessEqual(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAnyLessEqual2(Vector4FArg lhs, Vector4FArg rhs) noexcept
{
    return maskAnyTrue2(vectorLessEqual(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAnyLessEqual3(Vector4FArg lhs, Vector4FArg rhs) noexcept
{
    return maskAnyTrue3(vectorLessEqual(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAllGreaterThan(Vector4FArg lhs, Vector4FArg rhs) noexcept
{
    return maskAllTrue(vectorGreaterThan(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAllGreaterThan2(Vector4FArg lhs, Vector4FArg rhs) noexcept
{
    return maskAllTrue2(vectorGreaterThan(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAllGreaterThan3(Vector4FArg lhs, Vector4FArg rhs) noexcept
{
    return maskAllTrue3(vectorGreaterThan(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAnyGreaterThan(Vector4FArg lhs, Vector4FArg rhs) noexcept
{
    return maskAnyTrue(vectorGreaterThan(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAnyGreaterThan2(Vector4FArg lhs, Vector4FArg rhs) noexcept
{
    return maskAnyTrue2(vectorGreaterThan(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAnyGreaterThan3(Vector4FArg lhs, Vector4FArg rhs) noexcept
{
    return maskAnyTrue3(vectorGreaterThan(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAllGreaterEqual(Vector4FArg lhs, Vector4FArg rhs) noexcept
{
    return maskAllTrue(vectorGreaterEqual(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAllGreaterEqual2(Vector4FArg lhs, Vector4FArg rhs) noexcept
{
    return maskAllTrue2(vectorGreaterEqual(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAllGreaterEqual3(Vector4FArg lhs, Vector4FArg rhs) noexcept
{
    return maskAllTrue3(vectorGreaterEqual(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAnyGreaterEqual(Vector4FArg lhs, Vector4FArg rhs) noexcept
{
    return maskAnyTrue(vectorGreaterEqual(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAnyGreaterEqual2(Vector4FArg lhs, Vector4FArg rhs) noexcept
{
    return maskAnyTrue2(vectorGreaterEqual(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAnyGreaterEqual3(Vector4FArg lhs, Vector4FArg rhs) noexcept
{
    return maskAnyTrue3(vectorGreaterEqual(lhs, rhs));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAllNearEqual(
    Vector4FArg lhs, Vector4FArg rhs, const gp::Float32 threshold = constants::kDefaultThreshold<gp::Float32>
) noexcept
{
    return maskAllTrue(vectorNearEqual(lhs, rhs, threshold));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAllNearEqual2(
    Vector4FArg lhs, Vector4FArg rhs, const gp::Float32 threshold = constants::kDefaultThreshold<gp::Float32>
) noexcept
{
    return maskAllTrue2(vectorNearEqual(lhs, rhs, threshold));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAllNearEqual3(
    Vector4FArg lhs, Vector4FArg rhs, const gp::Float32 threshold = constants::kDefaultThreshold<gp::Float32>
) noexcept
{
    return maskAllTrue3(vectorNearEqual(lhs, rhs, threshold));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAnyNearEqual(
    Vector4FArg lhs, Vector4FArg rhs, const gp::Float32 threshold = constants::kDefaultThreshold<gp::Float32>
) noexcept
{
    return maskAnyTrue(vectorNearEqual(lhs, rhs, threshold));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAnyNearEqual2(
    Vector4FArg lhs, Vector4FArg rhs, const gp::Float32 threshold = constants::kDefaultThreshold<gp::Float32>
) noexcept
{
    return maskAnyTrue2(vectorNearEqual(lhs, rhs, threshold));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vectorAnyNearEqual3(
    Vector4FArg lhs, Vector4FArg rhs, const gp::Float32 threshold = constants::kDefaultThreshold<gp::Float32>
) noexcept
{
    return maskAnyTrue3(vectorNearEqual(lhs, rhs, threshold));
}

}   // namespace gp::simd
