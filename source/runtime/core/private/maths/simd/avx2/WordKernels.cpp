// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "maths/simd/avx2/WordKernels.hpp"
#include "maths/simd/SimdConfig.hpp"
#include "memory/Memory.hpp"
#include "Register256.hpp"

namespace gp::simd::avx2
{

#if GP_ARCHITECTURE_X64 && GP_SSE2_INTRINSICS

namespace
{

/// @brief Vector part of `unique` for 32-bit and 64-bit words.
/// @tparam InWord Word type.
/// @param[in,out] words Range to compact.
/// @param[in] count Number of words in the range.
/// @param[out] outReadCount Receives the number of words processed, at least one.
/// @return Number of words kept among them.
template <typename InWord>
GP_AVX2_FUNCTION gp::USize uniqueWide(InWord* const words, const gp::USize count, gp::USize& outReadCount) noexcept
{
    constexpr gp::USize kLaneCount = kWidth / sizeof(InWord);
    gp::UInt8* const bytes = reinterpret_cast<gp::UInt8*>(words);
    gp::USize keptCount = 1u;
    gp::USize i = 1u;
    // The stores below may overwrite the last word of a block, which the next block compares against: carry it over.
    __m256i carry = broadcast<InWord>(words[0]);
    for (; i + kLaneCount <= count; i += kLaneCount)
    {
        const __m256i current = load(bytes + i * sizeof(InWord));
        const __m256i previous = _mm256_alignr_epi8(
            current, _mm256_permute2x128_si256(carry, current, 0x21), static_cast<int>(16u - sizeof(InWord))
        );
        carry = current;

        // One bit per 32-bit lane: 64-bit words give pairs of bits, and share the table.
        const __m256 isDuplicate = _mm256_castsi256_ps(compareEqual<InWord>(current, previous));
        const gp::UInt32 keptMask = static_cast<gp::UInt32>(_mm256_movemask_ps(isDuplicate)) ^ 0xFFu;
        const __m256i indices = _mm256_cvtepu8_epi32(loadPackIndices(keptMask));
        store(bytes + keptCount * sizeof(InWord), _mm256_permutevar8x32_epi32(current, indices));
        keptCount += static_cast<gp::USize>(_mm_popcnt_u32(keptMask)) / (sizeof(InWord) / 4u);
    }
    outReadCount = i;
    return keptCount;
}

/// @brief Vector part of `unique` for 8-bit and 16-bit words.
/// @tparam InWord Word type.
/// @param[in,out] words Range to compact.
/// @param[in] count Number of words in the range.
/// @param[out] outReadCount Receives the number of words processed, at least one.
/// @return Number of words kept among them.
template <typename InWord>
GP_AVX2_FUNCTION gp::USize uniqueNarrow(InWord* const words, const gp::USize count, gp::USize& outReadCount) noexcept
{
    constexpr gp::USize kLaneCount = 16u / sizeof(InWord);
    gp::USize keptCount = 1u;
    gp::USize i = 1u;
    __m128i carry = _mm256_castsi256_si128(broadcast<InWord>(words[0]));
    for (; i + kLaneCount <= count; i += kLaneCount)
    {
        const __m128i current = _mm_loadu_si128(reinterpret_cast<const __m128i*>(words + i));
        const __m128i previous = _mm_alignr_epi8(current, carry, static_cast<int>(16u - sizeof(InWord)));
        carry = current;

        if constexpr (sizeof(InWord) == 1u)
        {
            // The table has 8 lanes: pack each half of the register on its own.
            const gp::UInt32 keptMask =
                static_cast<gp::UInt32>(_mm_movemask_epi8(_mm_cmpeq_epi8(current, previous))) ^ 0xFFFFu;
            const gp::UInt32 lowMask = keptMask & 0xFFu;
            const gp::UInt32 highMask = keptMask >> 8u;
            const __m128i low = _mm_shuffle_epi8(current, loadPackIndices(lowMask));
            const __m128i high = _mm_shuffle_epi8(_mm_srli_si128(current, 8), loadPackIndices(highMask));
            _mm_storel_epi64(reinterpret_cast<__m128i*>(words + keptCount), low);
            keptCount += static_cast<gp::USize>(_mm_popcnt_u32(lowMask));
            _mm_storel_epi64(reinterpret_cast<__m128i*>(words + keptCount), high);
            keptCount += static_cast<gp::USize>(_mm_popcnt_u32(highMask));
        }
        else
        {
            const __m128i isDuplicate = _mm_packs_epi16(_mm_cmpeq_epi16(current, previous), _mm_setzero_si128());
            const gp::UInt32 keptMask = static_cast<gp::UInt32>(_mm_movemask_epi8(isDuplicate)) ^ 0xFFu;
            // Lane index n becomes the byte indices 2n and 2n + 1.
            const __m128i lanes = loadPackIndices(keptMask);
            const __m128i firstBytes = _mm_unpacklo_epi8(_mm_add_epi8(lanes, lanes), _mm_add_epi8(lanes, lanes));
            const __m128i indices = _mm_or_si128(firstBytes, _mm_set1_epi16(0x0100));
            _mm_storeu_si128(reinterpret_cast<__m128i*>(words + keptCount), _mm_shuffle_epi8(current, indices));
            keptCount += static_cast<gp::USize>(_mm_popcnt_u32(keptMask));
        }
    }
    outReadCount = i;
    return keptCount;
}

}   // namespace

template <typename InWord>
GP_AVX2_FUNCTION gp::USize find(const void* data, const gp::USize count, const InWord value) noexcept
{
    const gp::UInt8* const bytes = static_cast<const gp::UInt8*>(data);
    const gp::USize size = count * sizeof(InWord);
    const __m256i needle = broadcast<InWord>(value);
    gp::USize offset = 0u;
    for (; size - offset >= 4u * kWidth; offset += 4u * kWidth)
    {
        const __m256i match0 = compareEqual<InWord>(load(bytes + offset), needle);
        const __m256i match1 = compareEqual<InWord>(load(bytes + offset + kWidth), needle);
        const __m256i match2 = compareEqual<InWord>(load(bytes + offset + 2u * kWidth), needle);
        const __m256i match3 = compareEqual<InWord>(load(bytes + offset + 3u * kWidth), needle);
        const __m256i anyMatch = _mm256_or_si256(_mm256_or_si256(match0, match1), _mm256_or_si256(match2, match3));
        if (maskOf(anyMatch) != 0u)
        {
            const gp::UInt64 low = maskOf(match0) | (static_cast<gp::UInt64>(maskOf(match1)) << 32u);
            const gp::UInt64 high = maskOf(match2) | (static_cast<gp::UInt64>(maskOf(match3)) << 32u);
            const gp::USize firstByte =
                (low != 0u) ? static_cast<gp::USize>(_tzcnt_u64(low)) : 64u + static_cast<gp::USize>(_tzcnt_u64(high));
            return (offset + firstByte) / sizeof(InWord);
        }
    }

    // Fewer than 128 bytes left: test 64 bytes per branch. The last test overlaps words already rejected, instead of
    // leaving a scalar tail.
    if (size < 2u * kWidth)
    {
        const gp::UInt64 mask = findPair<InWord>(bytes, bytes + size - kWidth, needle);
        if (mask == 0u)
        {
            return count;
        }
        const gp::USize byte = static_cast<gp::USize>(_tzcnt_u64(mask));
        return ((byte < kWidth) ? byte : byte + size - 2u * kWidth) / sizeof(InWord);
    }
    while (offset < size)
    {
        offset = (size - offset >= 2u * kWidth) ? offset : size - 2u * kWidth;
        const gp::UInt64 mask = findPair<InWord>(bytes + offset, bytes + offset + kWidth, needle);
        if (mask != 0u)
        {
            return (offset + static_cast<gp::USize>(_tzcnt_u64(mask))) / sizeof(InWord);
        }
        offset += 2u * kWidth;
    }
    return count;
}

template <typename InWord>
GP_AVX2_FUNCTION gp::USize count(const void* data, const gp::USize count, const InWord value) noexcept
{
    // Rounds before a counter as wide as the words could overflow.
    constexpr gp::USize kMaxRounds = (sizeof(InWord) == 1u) ? 0xFFu : ((sizeof(InWord) == 2u) ? 0xFFFFu : 0x7FFFFFFFu);

    const gp::UInt8* const bytes = static_cast<const gp::UInt8*>(data);
    const gp::USize size = count * sizeof(InWord);
    const __m256i needle = broadcast<InWord>(value);
    __m256i total = _mm256_setzero_si256();
    gp::USize offset = 0u;
    while (size - offset >= 4u * kWidth)
    {
        const gp::USize availableRounds = (size - offset) / (4u * kWidth);
        const gp::USize rounds = (availableRounds < kMaxRounds) ? availableRounds : kMaxRounds;
        __m256i counters0 = _mm256_setzero_si256();
        __m256i counters1 = _mm256_setzero_si256();
        __m256i counters2 = _mm256_setzero_si256();
        __m256i counters3 = _mm256_setzero_si256();
        for (gp::USize round = 0u; round < rounds; ++round, offset += 4u * kWidth)
        {
            const gp::UInt8* const block = bytes + offset;
            counters0 = subtract<InWord>(counters0, compareEqual<InWord>(load(block), needle));
            counters1 = subtract<InWord>(counters1, compareEqual<InWord>(load(block + kWidth), needle));
            counters2 = subtract<InWord>(counters2, compareEqual<InWord>(load(block + 2u * kWidth), needle));
            counters3 = subtract<InWord>(counters3, compareEqual<InWord>(load(block + 3u * kWidth), needle));
        }
        const __m256i sum01 = _mm256_add_epi64(widenCounters<InWord>(counters0), widenCounters<InWord>(counters1));
        const __m256i sum23 = _mm256_add_epi64(widenCounters<InWord>(counters2), widenCounters<InWord>(counters3));
        total = _mm256_add_epi64(total, _mm256_add_epi64(sum01, sum23));
    }

    __m256i counters = _mm256_setzero_si256();
    for (; size - offset >= kWidth; offset += kWidth)
    {
        counters = subtract<InWord>(counters, compareEqual<InWord>(load(bytes + offset), needle));
    }
    if (offset < size)
    {
        // The last register overlaps words already counted: keep only the matches of its last `size - offset` bytes.
        alignas(64) static constexpr gp::UInt8 kTailMasks[2u * kWidth]{
            0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,
            0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,
            255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
            255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255
        };
        const __m256i matches = compareEqual<InWord>(load(bytes + size - kWidth), needle);
        counters = subtract<InWord>(counters, _mm256_and_si256(matches, load(kTailMasks + (size - offset))));
    }
    total = _mm256_add_epi64(total, widenCounters<InWord>(counters));

    const __m128i halves = _mm_add_epi64(_mm256_castsi256_si128(total), _mm256_extracti128_si256(total, 1));
    return static_cast<gp::USize>(_mm_cvtsi128_si64(_mm_add_epi64(halves, _mm_unpackhi_epi64(halves, halves))));
}

template <gp::USize InElementSize>
GP_AVX2_FUNCTION void reverse(void* data, const gp::USize count) noexcept
{
    gp::UInt8* front = static_cast<gp::UInt8*>(data);
    gp::UInt8* back = front + count * InElementSize;
    // The steps get narrower toward the middle and never overlap: reading back bytes that two different stores just
    // wrote stalls the CPU, which costs more than the extra instructions.
    for (; back - front >= static_cast<gp::PtrDiff>(2u * kWidth); front += kWidth)
    {
        back -= kWidth;
        const __m256i head = load(front);
        const __m256i tail = load(back);
        store(front, reverseLanes<InElementSize>(tail));
        store(back, reverseLanes<InElementSize>(head));
    }
    if (back - front >= 32)
    {
        back -= 16;
        const __m128i head = _mm_loadu_si128(reinterpret_cast<const __m128i*>(front));
        const __m128i tail = _mm_loadu_si128(reinterpret_cast<const __m128i*>(back));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(front), reverseHalf<InElementSize>(tail));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(back), reverseHalf<InElementSize>(head));
        front += 16;
    }
    if constexpr (InElementSize < 16u)
    {
        if (back - front >= 16)
        {
            back -= 8;
            const __m128i head = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(front));
            const __m128i tail = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(back));
            // The 8 loaded bytes end up in the high half.
            _mm_storeh_pd(reinterpret_cast<double*>(front), _mm_castsi128_pd(reverseHalf<InElementSize>(tail)));
            _mm_storeh_pd(reinterpret_cast<double*>(back), _mm_castsi128_pd(reverseHalf<InElementSize>(head)));
            front += 8;
        }
        while (back - front >= static_cast<gp::PtrDiff>(2u * InElementSize))
        {
            back -= InElementSize;
            gp::UInt8 element[InElementSize];
            gp::memory::copyMemory(element, front, InElementSize);
            gp::memory::copyMemory(front, back, InElementSize);
            gp::memory::copyMemory(back, element, InElementSize);
            front += InElementSize;
        }
    }
}

template <typename InWord>
GP_AVX2_FUNCTION gp::USize unique(void* data, const gp::USize count) noexcept
{
    InWord* const words = static_cast<InWord*>(data);
    gp::USize i = 0u;
    gp::USize keptCount = 0u;
    if constexpr (sizeof(InWord) >= 4u)
    {
        keptCount = uniqueWide(words, count, i);
    }
    else
    {
        keptCount = uniqueNarrow(words, count, i);
    }

    for (; i < count; ++i)
    {
        const InWord word = words[i];
        const bool isKept = word != words[keptCount - 1u];
        words[keptCount] = word;
        keptCount += static_cast<gp::USize>(isKept);
    }
    return keptCount;
}

#else

template <typename InWord>
gp::USize find(const void*, const gp::USize count, const InWord) noexcept
{
    return count;
}

template <typename InWord>
gp::USize count(const void*, const gp::USize, const InWord) noexcept
{
    return 0u;
}

template <gp::USize InElementSize>
void reverse(void*, const gp::USize) noexcept
{}

template <typename InWord>
gp::USize unique(void*, const gp::USize count) noexcept
{
    return count;
}

#endif

template GP_CORE_API gp::USize find<gp::UInt8>(const void*, gp::USize, gp::UInt8) noexcept;
template GP_CORE_API gp::USize find<gp::UInt16>(const void*, gp::USize, gp::UInt16) noexcept;
template GP_CORE_API gp::USize find<gp::UInt32>(const void*, gp::USize, gp::UInt32) noexcept;
template GP_CORE_API gp::USize find<gp::UInt64>(const void*, gp::USize, gp::UInt64) noexcept;
template GP_CORE_API gp::USize count<gp::UInt8>(const void*, gp::USize, gp::UInt8) noexcept;
template GP_CORE_API gp::USize count<gp::UInt16>(const void*, gp::USize, gp::UInt16) noexcept;
template GP_CORE_API gp::USize count<gp::UInt32>(const void*, gp::USize, gp::UInt32) noexcept;
template GP_CORE_API gp::USize count<gp::UInt64>(const void*, gp::USize, gp::UInt64) noexcept;
template GP_CORE_API void reverse<1>(void*, gp::USize) noexcept;
template GP_CORE_API void reverse<2>(void*, gp::USize) noexcept;
template GP_CORE_API void reverse<4>(void*, gp::USize) noexcept;
template GP_CORE_API void reverse<8>(void*, gp::USize) noexcept;
template GP_CORE_API void reverse<16>(void*, gp::USize) noexcept;
template GP_CORE_API gp::USize unique<gp::UInt8>(void*, gp::USize) noexcept;
template GP_CORE_API gp::USize unique<gp::UInt16>(void*, gp::USize) noexcept;
template GP_CORE_API gp::USize unique<gp::UInt32>(void*, gp::USize) noexcept;
template GP_CORE_API gp::USize unique<gp::UInt64>(void*, gp::USize) noexcept;

}   // namespace gp::simd::avx2
