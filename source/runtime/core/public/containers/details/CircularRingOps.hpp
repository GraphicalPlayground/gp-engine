// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "maths/base/Bitwise.hpp"
#include "memory/Memory.hpp"

namespace gp::container::detail
{

/// @brief Span lengths resulting from splitting a circular ring slice at the physical buffer boundary.
struct RingSpanSizes
{
    gp::USize firstCount{ 0u };
    gp::USize secondCount{ 0u };
};

/// @brief Splits a logical ring span of `count` elements starting at `startPhysical` across a buffer of `capacity`.
/// @param[in] startPhysical Starting physical index in `[0, capacity)`.
/// @param[in] count Number of elements to cover (`<= capacity`).
/// @param[in] capacity Total ring buffer slot capacity (`> 0` when `count > 0`).
/// @return First contiguous count at `[startPhysical, ...)` and wrapped count at `[0, ...)`.
[[nodiscard]] GP_FORCEINLINE_HINT constexpr RingSpanSizes
    splitRingCount(const gp::USize startPhysical, const gp::USize count, const gp::USize capacity) noexcept
{
    if (count == 0u || capacity == 0u)
    {
        return RingSpanSizes{};
    }

    const gp::USize untilEnd = capacity - startPhysical;
    const gp::USize firstCount = (count <= untilEnd) ? count : untilEnd;
    return RingSpanSizes{ .firstCount = firstCount, .secondCount = count - firstCount };
}

/// @brief Computes the largest power-of-two element capacity fitting inside an SBO allocator's inline buffer.
/// @tparam InAllocator Engine allocator type satisfying `gp::concepts::IsAllocator`.
/// @tparam InT Element type stored in the ring container.
/// @return Power-of-two inline element capacity, or `0` for non-SBO allocators.
template <typename InAllocator, typename InT>
[[nodiscard]] consteval gp::USize resolveRingInlineCapacity() noexcept
{
    gp::USize rawElements = 0u;
    if constexpr (requires { InAllocator::kInlineCapacityBytes; })
    {
        rawElements = (sizeof(InT) > 0u) ? (InAllocator::kInlineCapacityBytes / sizeof(InT)) : 0u;
    }
    else if constexpr (requires { InAllocator::kCapacityBytes; })
    {
        rawElements = (sizeof(InT) > 0u) ? (InAllocator::kCapacityBytes / sizeof(InT)) : 0u;
    }

    if (rawElements == 0u)
    {
        return 0u;
    }
    return gp::math::roundDownToPowerOfTwo(rawElements);
}

/// @brief Detects whether `InAllocator` is a fixed-capacity stack allocator with no heap fallback.
/// @tparam InAllocator Engine allocator type.
/// @return True for `FixedBufferAllocator`-style allocators exposing `kCapacityBytes` without `kInlineCapacityBytes`.
template <typename InAllocator>
[[nodiscard]] consteval bool isFixedRingAllocator() noexcept
{
    return (requires { InAllocator::kCapacityBytes; }) && !(requires { InAllocator::kInlineCapacityBytes; });
}

/// @brief Swaps two disjoint bitwise-relocatable `InT` elements through a 64-byte aligned stack scratch buffer.
/// @tparam InT Bitwise-relocatable element type.
/// @param[in,out] lhs Pointer to the first element.
/// @param[in,out] rhs Pointer to the second element.
template <typename InT>
inline void swapRelocatableElements(InT* const lhs, InT* const rhs) noexcept
{
    alignas(64) gp::Byte scratch[64];
    if constexpr (sizeof(InT) <= sizeof(scratch))
    {
        gp::memory::copyMemory(scratch, lhs, sizeof(InT));
        gp::memory::copyMemory(lhs, rhs, sizeof(InT));
        gp::memory::copyMemory(rhs, scratch, sizeof(InT));
    }
    else
    {
        gp::UInt8* bytesA = reinterpret_cast<gp::UInt8*>(lhs);
        gp::UInt8* bytesB = reinterpret_cast<gp::UInt8*>(rhs);
        gp::USize remaining = sizeof(InT);
        while (remaining > 0u)
        {
            const gp::USize chunk = (remaining < sizeof(scratch)) ? remaining : sizeof(scratch);
            gp::memory::copyMemory(scratch, bytesA, chunk);
            gp::memory::copyMemory(bytesA, bytesB, chunk);
            gp::memory::copyMemory(bytesB, scratch, chunk);
            bytesA += chunk;
            bytesB += chunk;
            remaining -= chunk;
        }
    }
}

/// @brief Reverses `count` contiguous bitwise-relocatable elements in place.
/// @tparam InT Bitwise-relocatable element type.
/// @param[in,out] data Pointer to the start of the contiguous range.
/// @param[in] count Number of elements to reverse.
template <typename InT>
inline void reverseRelocatableRange(InT* const data, const gp::USize count) noexcept
{
    gp::USize left = 0u;
    gp::USize right = count;
    while ((left + 1u) < right)
    {
        --right;
        swapRelocatableElements(data + left, data + right);
        ++left;
    }
}

/// @brief Rotates `count` contiguous bitwise-relocatable elements left by `pivot` with zero heap allocations.
/// @details Uses the classic 3-reversal algorithm over 64-byte stack scratch chunks so arbitrarily large relocatable
///          elements rotate without touching uninitialized ring gap slots.
/// @tparam InT Bitwise-relocatable element type.
/// @param[in,out] data Pointer to the start of the contiguous range.
/// @param[in] count Number of elements in the range.
/// @param[in] pivot Left-rotation offset in `[0, count)`.
template <typename InT>
inline void rotateRelocatableLeft(InT* const data, const gp::USize count, const gp::USize pivot) noexcept
{
    if (pivot == 0u || pivot >= count)
    {
        return;
    }

    reverseRelocatableRange(data, pivot);
    reverseRelocatableRange(data + pivot, count - pivot);
    reverseRelocatableRange(data, count);
}

/// @brief Linearizes a wrapped relocatable ring in place when the free gap `[secondCount, head)` holds at least `size`
///        slots.
/// @tparam InT Bitwise-relocatable element type.
/// @param[in,out] data Backing ring buffer pointer.
/// @param[in] head Current physical head offset.
/// @param[in] size Total active element count (`firstCount + secondCount`).
/// @param[in] firstCount Number of elements in `[head, capacity)`.
/// @param[in] secondCount Number of wrapped elements in `[0, secondCount)`.
template <typename InT>
inline void linearizeWrappedRelocatableLargeGap(
    InT* const data,
    const gp::USize head,
    const gp::USize size,
    const gp::USize firstCount,
    const gp::USize secondCount
) noexcept
{
    gp::memory::moveMemory(data + secondCount, data + head, firstCount * sizeof(InT));
    gp::memory::moveMemory(data + secondCount + firstCount, data, secondCount * sizeof(InT));
    gp::memory::moveMemory(data, data + secondCount, size * sizeof(InT));
}

}   // namespace gp::container::detail
