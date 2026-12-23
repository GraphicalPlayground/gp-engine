// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "concepts/Concepts.hpp"
#include "CoreMinimal.hpp"
#include "memory/Memory.hpp"
#include <type_traits>

namespace gp::algorithm
{

/// @brief Sorts by an unsigned integer key in O(n), keeping equal keys in their original order.
/// @details Least-significant-digit radix sort over 8-bit digits. All histograms are built in one pass, and digits that
///          are identical for every key are skipped, so small key ranges cost fewer passes. It never compares elements,
///          so there is no branch to mispredict: the usual choice for draw-call and particle sort keys.
/// @note Uses 1 KiB of stack per key byte. Below roughly a hundred elements, `sort` is faster.
/// @tparam InT Element type.
/// @tparam InKeyOf Projection `(const InT&) -> unsigned integer`.
/// @param[in,out] data Range to sort.
/// @param[in] count Number of elements in the range (must fit in 32 bits).
/// @param[out] scratch Storage for `count` elements that does not overlap `data`.
/// @param[in] keyOf Projection returning the sort key.
template <concepts::IsBitwiseCopyable InT, typename InKeyOf>
requires std::is_unsigned_v<std::invoke_result_t<InKeyOf&, const InT&>>
void radixSort(InT* const data, const gp::USize count, InT* const scratch, InKeyOf&& keyOf) noexcept
{
    using KeyType = std::invoke_result_t<InKeyOf&, const InT&>;
    constexpr gp::USize kDigitCount = sizeof(KeyType);
    constexpr gp::USize kBucketCount = 256u;

    GP_ASSERT(count <= 0xFFFFFFFFu, "algorithm::radixSort supports at most 2^32 - 1 elements.");
    if (count < 2u)
    {
        return;
    }

    gp::UInt32 histograms[kDigitCount][kBucketCount]{};
    for (gp::USize i = 0u; i < count; ++i)
    {
        const KeyType key = keyOf(data[i]);
        for (gp::USize digit = 0u; digit < kDigitCount; ++digit)
        {
            ++histograms[digit][(key >> (digit * 8u)) & 0xFFu];
        }
    }

    InT* source = data;
    InT* destination = scratch;
    for (gp::USize digit = 0u; digit < kDigitCount; ++digit)
    {
        gp::UInt32* const offsets = histograms[digit];
        if (offsets[(keyOf(source[0u]) >> (digit * 8u)) & 0xFFu] == count)
        {
            continue;
        }

        gp::UInt32 nextOffset = 0u;
        for (gp::USize bucket = 0u; bucket < kBucketCount; ++bucket)
        {
            const gp::UInt32 bucketSize = offsets[bucket];
            offsets[bucket] = nextOffset;
            nextOffset += bucketSize;
        }
        for (gp::USize i = 0u; i < count; ++i)
        {
            const gp::USize bucket = static_cast<gp::USize>((keyOf(source[i]) >> (digit * 8u)) & 0xFFu);
            destination[offsets[bucket]++] = source[i];
        }

        InT* const sorted = destination;
        destination = source;
        source = sorted;
    }

    if (source != data)
    {
        gp::memory::copyMemory(data, source, count * sizeof(InT));
    }
}

}   // namespace gp::algorithm
