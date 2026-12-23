// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Array.hpp"
#include "CoreMinimal.hpp"
#include "maths/simd/SimdConfig.hpp"

#if GP_ARCHITECTURE_X64 && GP_SSE2_INTRINSICS

    #include <immintrin.h>

    // Clang and GCC only accept AVX2 intrinsics in functions compiled for AVX2. MSVC accepts them everywhere.
    #if GP_COMPILER_CLANG || GP_COMPILER_GCC
        #define GP_AVX2_FUNCTION __attribute__((target("avx2,bmi,popcnt,xsave")))
    #else
        #define GP_AVX2_FUNCTION
    #endif

namespace gp::simd::avx2
{

/// @brief Bytes in one AVX2 register.
inline constexpr gp::USize kWidth = 32u;

/// @brief Loads 32 bytes without alignment requirement.
/// @param[in] address Address to read.
/// @return The loaded register.
GP_AVX2_FUNCTION GP_FORCEINLINE __m256i load(const gp::UInt8* const address) noexcept
{
    return _mm256_loadu_si256(reinterpret_cast<const __m256i*>(address));
}

/// @brief Stores 32 bytes without alignment requirement.
/// @param[out] address Address to write.
/// @param[in] value Register to store.
GP_AVX2_FUNCTION GP_FORCEINLINE void store(gp::UInt8* const address, const __m256i value) noexcept
{
    _mm256_storeu_si256(reinterpret_cast<__m256i*>(address), value);
}

/// @brief Copies a word to every lane of a register.
/// @tparam InWord Lane type.
/// @param[in] value Word to copy.
/// @return The filled register.
template <typename InWord>
GP_AVX2_FUNCTION GP_FORCEINLINE __m256i broadcast(const InWord value) noexcept
{
    if constexpr (sizeof(InWord) == 1u)
    {
        return _mm256_set1_epi8(static_cast<char>(value));
    }
    else if constexpr (sizeof(InWord) == 2u)
    {
        return _mm256_set1_epi16(static_cast<short>(value));
    }
    else if constexpr (sizeof(InWord) == 4u)
    {
        return _mm256_set1_epi32(static_cast<int>(value));
    }
    else
    {
        return _mm256_set1_epi64x(static_cast<long long>(value));
    }
}

/// @brief Compares lanes for equality.
/// @tparam InWord Lane type.
/// @param[in] lhs Left operand.
/// @param[in] rhs Right operand.
/// @return All bits set (that is, -1) in the lanes that are equal, 0 in the others.
template <typename InWord>
GP_AVX2_FUNCTION GP_FORCEINLINE __m256i compareEqual(const __m256i lhs, const __m256i rhs) noexcept
{
    if constexpr (sizeof(InWord) == 1u)
    {
        return _mm256_cmpeq_epi8(lhs, rhs);
    }
    else if constexpr (sizeof(InWord) == 2u)
    {
        return _mm256_cmpeq_epi16(lhs, rhs);
    }
    else if constexpr (sizeof(InWord) == 4u)
    {
        return _mm256_cmpeq_epi32(lhs, rhs);
    }
    else
    {
        return _mm256_cmpeq_epi64(lhs, rhs);
    }
}

/// @brief Subtracts lanes. Subtracting a comparison result (-1 or 0) counts the matches.
/// @tparam InWord Lane type.
/// @param[in] lhs Left operand.
/// @param[in] rhs Right operand.
/// @return `lhs - rhs`.
template <typename InWord>
GP_AVX2_FUNCTION GP_FORCEINLINE __m256i subtract(const __m256i lhs, const __m256i rhs) noexcept
{
    if constexpr (sizeof(InWord) == 1u)
    {
        return _mm256_sub_epi8(lhs, rhs);
    }
    else if constexpr (sizeof(InWord) == 2u)
    {
        return _mm256_sub_epi16(lhs, rhs);
    }
    else if constexpr (sizeof(InWord) == 4u)
    {
        return _mm256_sub_epi32(lhs, rhs);
    }
    else
    {
        return _mm256_sub_epi64(lhs, rhs);
    }
}

/// @brief Adds the counters of a register into four 64-bit counters.
/// @tparam InWord Type of the counters to widen.
/// @param[in] counters Unsigned counters, one per lane.
/// @return Four 64-bit partial sums.
template <typename InWord>
GP_AVX2_FUNCTION GP_FORCEINLINE __m256i widenCounters(const __m256i counters) noexcept
{
    if constexpr (sizeof(InWord) == 1u)
    {
        return _mm256_sad_epu8(counters, _mm256_setzero_si256());
    }
    else if constexpr (sizeof(InWord) == 2u)
    {
        const __m256i pairs =
            _mm256_add_epi32(_mm256_and_si256(counters, _mm256_set1_epi32(0xFFFF)), _mm256_srli_epi32(counters, 16));
        return widenCounters<gp::UInt32>(pairs);
    }
    else if constexpr (sizeof(InWord) == 4u)
    {
        return _mm256_add_epi64(
            _mm256_and_si256(counters, _mm256_set1_epi64x(0xFFFFFFFFLL)), _mm256_srli_epi64(counters, 32)
        );
    }
    else
    {
        return counters;
    }
}

/// @brief Returns one bit per byte of a comparison result.
/// @param[in] comparison Result of `compareEqual`.
/// @return Mask of the bytes that are set.
GP_AVX2_FUNCTION GP_FORCEINLINE gp::UInt32 maskOf(const __m256i comparison) noexcept
{
    return static_cast<gp::UInt32>(_mm256_movemask_epi8(comparison));
}

/// @brief Compares two registers with a value.
/// @tparam InWord Lane type.
/// @param[in] first Address of the first register.
/// @param[in] second Address of the second register.
/// @param[in] needle Register filled with the value.
/// @return One bit per matching byte: `first` in the low half, `second` in the high half.
template <typename InWord>
GP_AVX2_FUNCTION GP_FORCEINLINE gp::UInt64
    findPair(const gp::UInt8* const first, const gp::UInt8* const second, const __m256i needle) noexcept
{
    const gp::UInt64 low = maskOf(compareEqual<InWord>(load(first), needle));
    const gp::UInt64 high = maskOf(compareEqual<InWord>(load(second), needle));
    return low | (high << 32u);
}

/// @brief Reverses the elements of a register.
/// @tparam InElementSize Size of an element in bytes.
/// @param[in] value Register to reverse.
/// @return The reversed register.
template <gp::USize InElementSize>
GP_AVX2_FUNCTION GP_FORCEINLINE __m256i reverseLanes(const __m256i value) noexcept
{
    if constexpr (InElementSize == 1u)
    {
        const __m256i order =
            _mm256_broadcastsi128_si256(_mm_set_epi8(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15));
        return _mm256_permute4x64_epi64(_mm256_shuffle_epi8(value, order), 0x4E);
    }
    else if constexpr (InElementSize == 2u)
    {
        const __m256i order =
            _mm256_broadcastsi128_si256(_mm_set_epi8(1, 0, 3, 2, 5, 4, 7, 6, 9, 8, 11, 10, 13, 12, 15, 14));
        return _mm256_permute4x64_epi64(_mm256_shuffle_epi8(value, order), 0x4E);
    }
    else if constexpr (InElementSize == 4u)
    {
        return _mm256_permutevar8x32_epi32(value, _mm256_set_epi32(0, 1, 2, 3, 4, 5, 6, 7));
    }
    else if constexpr (InElementSize == 8u)
    {
        return _mm256_permute4x64_epi64(value, 0x1B);
    }
    else
    {
        return _mm256_permute4x64_epi64(value, 0x4E);
    }
}

/// @brief Reverses the elements of a half register.
/// @tparam InElementSize Size of an element in bytes.
/// @param[in] value Half register to reverse.
/// @return The reversed half register.
template <gp::USize InElementSize>
GP_AVX2_FUNCTION GP_FORCEINLINE __m128i reverseHalf(const __m128i value) noexcept
{
    // Reversing the whole register moves its low half to the high half.
    return _mm256_extracti128_si256(reverseLanes<InElementSize>(_mm256_castsi128_si256(value)), 1);
}

/// @brief Creates the lookup table of `unique`: for each mask of 8 lanes, the indices of the set bits, in order.
/// @return 256 entries of 8 lane indices. The unused indices are 0.
consteval gp::Array<gp::UInt8, 256u * 8u> makePackTable() noexcept
{
    gp::Array<gp::UInt8, 256u * 8u> table{};
    for (gp::USize mask = 0u; mask < 256u; ++mask)
    {
        gp::USize packedCount = 0u;
        for (gp::USize lane = 0u; lane < 8u; ++lane)
        {
            if ((mask & (1u << lane)) != 0u)
            {
                table[mask * 8u + packedCount] = static_cast<gp::UInt8>(lane);
                ++packedCount;
            }
        }
    }
    return table;
}

/// @brief Lane indices that move the kept lanes to the front (2 KiB, shared by every element size).
alignas(64) inline constexpr gp::Array<gp::UInt8, 256u * 8u> kPackTable = makePackTable();

/// @brief Loads the lane indices for a mask.
/// @param[in] keptMask One bit per lane to keep.
/// @return Eight indices in the low half of the register.
GP_AVX2_FUNCTION GP_FORCEINLINE __m128i loadPackIndices(const gp::UInt32 keptMask) noexcept
{
    return _mm_loadl_epi64(reinterpret_cast<const __m128i*>(kPackTable.data() + keptMask * 8u));
}

}   // namespace gp::simd::avx2

#endif
