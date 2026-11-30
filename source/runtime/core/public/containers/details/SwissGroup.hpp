// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "platforms/base/Platform.hpp"
#include <bit>
#include <cstring>

#if (GP_ARCHITECTURE_X64 || defined(__SSE2__) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)) && \
    !defined(GP_SWISS_FORCE_PORTABLE)
    #define GP_SWISS_USE_SSE2 GP_TRUE
    #include <emmintrin.h>
#else
    #define GP_SWISS_USE_SSE2 GP_FALSE
#endif

#if !GP_SWISS_USE_SSE2 && (GP_ARCHITECTURE_ARM64 || defined(__ARM_NEON)) && !defined(GP_SWISS_FORCE_PORTABLE)
    #define GP_SWISS_USE_NEON GP_TRUE
    #include <arm_neon.h>
#else
    #define GP_SWISS_USE_NEON GP_FALSE
#endif

namespace gp::container::detail
{

/// @brief Signed 8-bit SwissTable control byte encoding slot occupancy and 7-bit H2 hash fingerprints.
/// @details Using signed `gp::Int8` aligns the sign bit (bit 7) directly with SSE2 `_mm_movemask_epi8` and
///          signed comparison instructions:
///          - Occupied slot (`H2`): `0x00 .. 0x7F` (bit 7 == 0, `ctrl >= 0`)
///          - `kEmpty`:             `0x80` (`-128`, bit 7 == 1, bit 1 == 0, bit 0 == 0)
///          - `kDeleted`:           `0xFE` (`-2`,   bit 7 == 1, bit 1 == 1, bit 0 == 0)
///          - `kSentinel`:          `0xFF` (`-1`,   bit 7 == 1, bit 1 == 1, bit 0 == 1)
using SwissCtrl = gp::Int8;

/// @brief Control byte marking a slot that has never been occupied (terminates open-addressed probes).
inline constexpr SwissCtrl kSwissCtrlEmpty = static_cast<SwissCtrl>(-128);

/// @brief Control byte marking a tombstone left by erasure (skipped by probes, reusable by inserts).
inline constexpr SwissCtrl kSwissCtrlDeleted = static_cast<SwissCtrl>(-2);

/// @brief Control byte placed at `ctrl[capacity]` to terminate forward iterator scans in O(1).
inline constexpr SwissCtrl kSwissCtrlSentinel = static_cast<SwissCtrl>(-1);

/// @brief Checks whether a control byte represents an occupied slot (`0x00 .. 0x7F`).
/// @param[in] ctrl Control byte to inspect.
/// @return True if occupied, false if empty, deleted, or sentinel.
[[nodiscard]] GP_FORCEINLINE_HINT constexpr bool isSwissCtrlFull(const SwissCtrl ctrl) noexcept
{
    return ctrl >= static_cast<SwissCtrl>(0);
}

/// @brief Checks whether a control byte is `kSwissCtrlEmpty`.
/// @param[in] ctrl Control byte to inspect.
/// @return True if empty.
[[nodiscard]] GP_FORCEINLINE_HINT constexpr bool isSwissCtrlEmpty(const SwissCtrl ctrl) noexcept
{
    return ctrl == kSwissCtrlEmpty;
}

/// @brief Checks whether a control byte is `kSwissCtrlDeleted`.
/// @param[in] ctrl Control byte to inspect.
/// @return True if deleted (tombstone).
[[nodiscard]] GP_FORCEINLINE_HINT constexpr bool isSwissCtrlDeleted(const SwissCtrl ctrl) noexcept
{
    return ctrl == kSwissCtrlDeleted;
}

/// @brief Checks whether a control byte is either `kSwissCtrlEmpty` or `kSwissCtrlDeleted` (not full, not sentinel).
/// @param[in] ctrl Control byte to inspect.
/// @return True if the slot can accept a new entry.
[[nodiscard]] GP_FORCEINLINE_HINT constexpr bool isSwissCtrlEmptyOrDeleted(const SwissCtrl ctrl) noexcept
{
    return ctrl < kSwissCtrlSentinel;
}

/// @brief Extracts the 57-bit primary probe index (`H1`) from a 64-bit hash value.
/// @param[in] hash Full 64-bit key hash.
/// @return Top 57 bits used to pick the starting slot in the control array.
[[nodiscard]] GP_FORCEINLINE_HINT constexpr gp::USize swissH1(const gp::UInt64 hash) noexcept
{
    return static_cast<gp::USize>(hash >> 7u);
}

/// @brief Extracts the 7-bit secondary fingerprint (`H2`, in `0x00 .. 0x7F`) from a 64-bit hash value.
/// @param[in] hash Full 64-bit key hash.
/// @return 7-bit non-negative `SwissCtrl` tag.
[[nodiscard]] GP_FORCEINLINE_HINT constexpr SwissCtrl swissH2(const gp::UInt64 hash) noexcept
{
    return static_cast<SwissCtrl>(hash & 0x7FULL);
}

/// @brief Compact iterable bitmask over matched lanes inside a single `SwissGroup`.
/// @details Each set lane occupies `1 << InShift` bit positions (1 bit/lane for SSE2, 8 bits/lane for NEON/SWAR).
///          Iterating yields zero-based slot offsets within the group via hardware `tzcnt`/`ctz`.
/// @tparam InMaskType Backing unsigned integer (`gp::UInt32` for SSE2, `gp::UInt64` for NEON/SWAR).
/// @tparam InWidth Number of lanes in one control group (`16` for SSE2, `8` for NEON/SWAR).
/// @tparam InShift Log2 bit stride per lane (`0` for SSE2, `3` for NEON/SWAR).
template <typename InMaskType, gp::UInt32 InWidth, gp::UInt32 InShift>
class SwissBitMask
{
public:
    using MaskType = InMaskType;

    static constexpr gp::UInt32 kWidth = InWidth;
    static constexpr gp::UInt32 kShift = InShift;

public:
    /// @brief Constructs a bitmask from raw matched lane bits.
    /// @param[in] mask Raw lane bitmask.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr explicit SwissBitMask(const InMaskType mask) noexcept
        : m_mask(mask)
    {}

    /// @brief Checks whether at least one lane is set in the mask.
    /// @return True if non-zero, false otherwise.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr explicit operator bool() const noexcept
    {
        return m_mask != static_cast<InMaskType>(0);
    }

    /// @brief Returns the zero-based index of the lowest set lane.
    /// @note Precondition: `*this` must be non-empty (`operator bool() == true`).
    /// @return Lane index in `[0, InWidth - 1]`.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr gp::UInt32 lowestBitSet() const noexcept
    {
        return static_cast<gp::UInt32>(std::countr_zero(m_mask)) >> InShift;
    }

    /// @brief Counts trailing zero lanes from lane 0 upward until the first set lane.
    /// @note Precondition: `*this` must be non-empty.
    /// @return Count of empty-mask lanes before the lowest set lane in `[0, InWidth - 1]`.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr gp::UInt32 trailingZeros() const noexcept
    {
        return lowestBitSet();
    }

    /// @brief Counts leading zero lanes from lane `InWidth - 1` downward until the highest set lane.
    /// @note Precondition: `*this` must be non-empty.
    /// @return Count of empty-mask lanes above the highest set lane in `[0, InWidth - 1]`.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr gp::UInt32 leadingZeros() const noexcept
    {
        constexpr gp::UInt32 kTotalBits = static_cast<gp::UInt32>(sizeof(InMaskType) * 8u);
        constexpr gp::UInt32 kActiveBits = InWidth << InShift;
        constexpr gp::UInt32 kUnusedHighBits = kTotalBits - kActiveBits;
        return static_cast<gp::UInt32>(std::countl_zero(m_mask) - kUnusedHighBits) >> InShift;
    }

    /// @brief Clears the lowest set bit and returns the lane index it represented.
    /// @note Precondition: `*this` must be non-empty.
    /// @return Lane index in `[0, InWidth - 1]`.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr gp::UInt32 popLowestBit() noexcept
    {
        const gp::UInt32 index = lowestBitSet();
        m_mask &= static_cast<InMaskType>(m_mask - static_cast<InMaskType>(1));
        return index;
    }

    /// @brief Returns the raw underlying integer mask.
    /// @return Raw bitmask value.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr InMaskType raw() const noexcept
    {
        return m_mask;
    }

private:
    InMaskType m_mask{ 0 };
};

#if GP_SWISS_USE_SSE2

/// @brief 16-byte SSE2 SwissTable control group kernel (x86-64 / SSE2).
/// @details Loads 16 control bytes with `_mm_loadu_si128` and executes tag matching, empty checks, and
///          tombstone-clearing conversions across all 16 slots in parallel using baseline SSE2 instructions.
class SwissGroupSse2
{
public:
    using BitMaskType = SwissBitMask<gp::UInt32, 16u, 0u>;

    /// @brief Number of control bytes inspected simultaneously per probe step.
    static constexpr gp::USize kWidth = 16u;

    /// @brief Number of bytes converted per batch by `convertSpecialToEmptyAndFullToDeleted`.
    static constexpr gp::USize kConvertWidth = 16u;

public:
    /// @brief Loads 16 consecutive control bytes starting at @p pos.
    /// @param[in] pos Pointer to at least 16 valid control bytes.
    [[nodiscard]] GP_FORCEINLINE_HINT explicit SwissGroupSse2(const SwissCtrl* const pos) noexcept
        : m_ctrl(_mm_loadu_si128(reinterpret_cast<const __m128i*>(pos)))
    {}

    /// @brief Returns a bitmask of every lane whose control byte equals @p tag.
    /// @param[in] tag 7-bit H2 tag or special control byte.
    /// @return 16-bit lane mask.
    [[nodiscard]] GP_FORCEINLINE_HINT BitMaskType match(const SwissCtrl tag) const noexcept
    {
        const __m128i target = _mm_set1_epi8(static_cast<char>(tag));
        const __m128i cmp = _mm_cmpeq_epi8(m_ctrl, target);
        return BitMaskType(static_cast<gp::UInt32>(_mm_movemask_epi8(cmp)));
    }

    /// @brief Returns a bitmask of every lane containing `kSwissCtrlEmpty`.
    /// @return 16-bit lane mask of empty slots.
    [[nodiscard]] GP_FORCEINLINE_HINT BitMaskType matchEmpty() const noexcept
    {
        return match(kSwissCtrlEmpty);
    }

    /// @brief Returns a bitmask of every lane containing `kSwissCtrlEmpty` or `kSwissCtrlDeleted`.
    /// @return 16-bit lane mask of available (empty or deleted) slots.
    [[nodiscard]] GP_FORCEINLINE_HINT BitMaskType matchEmptyOrDeleted() const noexcept
    {
        const __m128i sentinel = _mm_set1_epi8(static_cast<char>(kSwissCtrlSentinel));
        const __m128i cmp = _mm_cmpgt_epi8(sentinel, m_ctrl);
        return BitMaskType(static_cast<gp::UInt32>(_mm_movemask_epi8(cmp)));
    }

    /// @brief Returns a bitmask of every lane containing an occupied H2 tag (`0x00 .. 0x7F`).
    /// @return 16-bit lane mask of full slots.
    [[nodiscard]] GP_FORCEINLINE_HINT BitMaskType matchFull() const noexcept
    {
        const gp::UInt32 highBits = static_cast<gp::UInt32>(_mm_movemask_epi8(m_ctrl));
        return BitMaskType((~highBits) & 0xFFFFu);
    }

    /// @brief Counts leading consecutive `Empty` or `Deleted` lanes starting from lane 0.
    /// @return Count in `[0, 16]`; stops at the first `Full` or `Sentinel` lane.
    [[nodiscard]] GP_FORCEINLINE_HINT gp::UInt32 countLeadingEmptyOrDeleted() const noexcept
    {
        const gp::UInt32 emptyOrDeletedMask = matchEmptyOrDeleted().raw();
        const gp::UInt32 stopMask = ((~emptyOrDeletedMask) & 0xFFFFu) | 0x10000u;
        return static_cast<gp::UInt32>(std::countr_zero(stopMask));
    }

    /// @brief Converts all special bytes (`Empty`/`Deleted`/`Sentinel`) to `Empty` and all full bytes to `Deleted`.
    /// @details Uses pure baseline SSE2 (no SSSE3 required) for zero-allocation in-place tombstone reclamation.
    /// @param[out] dst Destination pointer to 16 control bytes (may alias the source).
    GP_FORCEINLINE_HINT void convertSpecialToEmptyAndFullToDeleted(SwissCtrl* const dst) const noexcept
    {
        const __m128i zero = _mm_setzero_si128();
        const __m128i isSpecial = _mm_cmpgt_epi8(zero, m_ctrl);
        const __m128i deletedBits = _mm_andnot_si128(isSpecial, _mm_set1_epi8(static_cast<char>(0x7E)));
        const __m128i result = _mm_or_si128(_mm_set1_epi8(static_cast<char>(kSwissCtrlEmpty)), deletedBits);
        _mm_storeu_si128(reinterpret_cast<__m128i*>(dst), result);
    }

private:
    __m128i m_ctrl;
};

using SwissGroup = SwissGroupSse2;

#elif GP_SWISS_USE_NEON

/// @brief 8-byte ARM NEON SwissTable control group kernel (ARM64).
/// @details Uses 8-byte `int8x8_t` loads so lane comparisons map directly into a 64-bit register without expensive
///          16-byte `movemask` emulation.
class SwissGroupNeon
{
public:
    using BitMaskType = SwissBitMask<gp::UInt64, 8u, 3u>;

    static constexpr gp::USize kWidth = 8u;
    static constexpr gp::USize kConvertWidth = 8u;

private:
    static constexpr gp::UInt64 kMsbs = 0x8080808080808080ULL;

public:
    /// @brief Loads 8 consecutive control bytes starting at @p pos.
    /// @param[in] pos Pointer to at least 8 valid control bytes.
    [[nodiscard]] GP_FORCEINLINE_HINT explicit SwissGroupNeon(const SwissCtrl* const pos) noexcept
        : m_ctrl(vld1_s8(reinterpret_cast<const int8_t*>(pos)))
    {}

    /// @brief Returns a bitmask of every lane whose control byte equals @p tag.
    /// @param[in] tag 7-bit H2 tag or special control byte.
    /// @return 64-bit lane mask (bit `8*i + 7` set for each matching lane `i`).
    [[nodiscard]] GP_FORCEINLINE_HINT BitMaskType match(const SwissCtrl tag) const noexcept
    {
        const uint8x8_t cmp = vceq_s8(m_ctrl, vdup_n_s8(static_cast<int8_t>(tag)));
        return BitMaskType(vget_lane_u64(vreinterpret_u64_u8(cmp), 0) & kMsbs);
    }

    /// @brief Returns a bitmask of every lane containing `kSwissCtrlEmpty`.
    /// @return 64-bit lane mask of empty slots.
    [[nodiscard]] GP_FORCEINLINE_HINT BitMaskType matchEmpty() const noexcept
    {
        return match(kSwissCtrlEmpty);
    }

    /// @brief Returns a bitmask of every lane containing `kSwissCtrlEmpty` or `kSwissCtrlDeleted`.
    /// @return 64-bit lane mask of available slots.
    [[nodiscard]] GP_FORCEINLINE_HINT BitMaskType matchEmptyOrDeleted() const noexcept
    {
        const uint8x8_t cmp = vclt_s8(m_ctrl, vdup_n_s8(static_cast<int8_t>(kSwissCtrlSentinel)));
        return BitMaskType(vget_lane_u64(vreinterpret_u64_u8(cmp), 0) & kMsbs);
    }

    /// @brief Returns a bitmask of every lane containing an occupied H2 tag (`0x00 .. 0x7F`).
    /// @return 64-bit lane mask of full slots.
    [[nodiscard]] GP_FORCEINLINE_HINT BitMaskType matchFull() const noexcept
    {
        const uint8x8_t cmp = vcge_s8(m_ctrl, vdup_n_s8(0));
        return BitMaskType(vget_lane_u64(vreinterpret_u64_u8(cmp), 0) & kMsbs);
    }

    /// @brief Counts leading consecutive `Empty` or `Deleted` lanes starting from lane 0.
    /// @return Count in `[0, 8]`; stops at the first `Full` or `Sentinel` lane.
    [[nodiscard]] GP_FORCEINLINE_HINT gp::UInt32 countLeadingEmptyOrDeleted() const noexcept
    {
        const gp::UInt64 stopMask = (~matchEmptyOrDeleted().raw()) & kMsbs;
        if (stopMask == 0ULL)
        {
            return 8u;
        }
        return static_cast<gp::UInt32>(std::countr_zero(stopMask)) >> 3u;
    }

    /// @brief Converts all special bytes to `Empty` and all full bytes to `Deleted`.
    /// @param[out] dst Destination pointer to 8 control bytes.
    GP_FORCEINLINE_HINT void convertSpecialToEmptyAndFullToDeleted(SwissCtrl* const dst) const noexcept
    {
        const uint8x8_t isFull = vcge_s8(m_ctrl, vdup_n_s8(0));
        const int8x8_t result = vbsl_s8(
            isFull, vdup_n_s8(static_cast<int8_t>(kSwissCtrlDeleted)), vdup_n_s8(static_cast<int8_t>(kSwissCtrlEmpty))
        );
        vst1_s8(reinterpret_cast<int8_t*>(dst), result);
    }

private:
    int8x8_t m_ctrl;
};

using SwissGroup = SwissGroupNeon;

#endif

/// @brief Portable 8-byte SWAR (SIMD Within A Register) SwissTable control group kernel.
/// @details Evaluates exact, zero-false-positive byte-parallel comparisons inside a single `gp::UInt64` word.
///          Used automatically as the fallback when neither SSE2 nor NEON is available, and testable directly on
///          every platform.
class SwissGroupPortable
{
public:
    using BitMaskType = SwissBitMask<gp::UInt64, 8u, 3u>;

    static constexpr gp::USize kWidth = 8u;
    static constexpr gp::USize kConvertWidth = 8u;

private:
    static constexpr gp::UInt64 kMsbs = 0x8080808080808080ULL;
    static constexpr gp::UInt64 kLow7 = 0x7F7F7F7F7F7F7F7FULL;
    static constexpr gp::UInt64 kLsbs = 0x0101010101010101ULL;

public:
    /// @brief Loads 8 consecutive control bytes in little-endian lane order starting at @p pos.
    /// @param[in] pos Pointer to at least 8 valid control bytes.
    [[nodiscard]] GP_FORCEINLINE_HINT explicit SwissGroupPortable(const SwissCtrl* const pos) noexcept
    {
        gp::UInt64 word = 0ULL;
        std::memcpy(&word, pos, sizeof(word));
        m_ctrl = word;
    }

    /// @brief Returns an exact, zero-false-positive bitmask of lanes matching @p tag.
    /// @details Masks bit 7 before adding `0x7F` per byte so carries never cross byte boundaries.
    /// @param[in] tag 7-bit H2 tag or special control byte.
    /// @return 64-bit lane mask (bit `8*i + 7` set for each matching lane `i`).
    [[nodiscard]] GP_FORCEINLINE_HINT BitMaskType match(const SwissCtrl tag) const noexcept
    {
        const gp::UInt64 broadcast = kLsbs * static_cast<gp::UInt8>(tag);
        const gp::UInt64 diff = m_ctrl ^ broadcast;
        const gp::UInt64 low7Sum = (diff & kLow7) + kLow7;
        const gp::UInt64 mask = ~(low7Sum | diff | kLow7);
        return BitMaskType(mask);
    }

    /// @brief Returns a bitmask of every lane containing `kSwissCtrlEmpty` (`0x80`).
    /// @return 64-bit lane mask of empty slots.
    [[nodiscard]] GP_FORCEINLINE_HINT BitMaskType matchEmpty() const noexcept
    {
        return BitMaskType((m_ctrl & (~m_ctrl << 6u)) & kMsbs);
    }

    /// @brief Returns a bitmask of every lane containing `kSwissCtrlEmpty` (`0x80`) or `kSwissCtrlDeleted` (`0xFE`).
    /// @return 64-bit lane mask of available slots.
    [[nodiscard]] GP_FORCEINLINE_HINT BitMaskType matchEmptyOrDeleted() const noexcept
    {
        return BitMaskType((m_ctrl & (~m_ctrl << 7u)) & kMsbs);
    }

    /// @brief Returns a bitmask of every lane containing an occupied H2 tag (`0x00 .. 0x7F`).
    /// @return 64-bit lane mask of full slots.
    [[nodiscard]] GP_FORCEINLINE_HINT BitMaskType matchFull() const noexcept
    {
        return BitMaskType((~m_ctrl) & kMsbs);
    }

    /// @brief Counts leading consecutive `Empty` or `Deleted` lanes starting from lane 0.
    /// @return Count in `[0, 8]`; stops at the first `Full` or `Sentinel` lane.
    [[nodiscard]] GP_FORCEINLINE_HINT gp::UInt32 countLeadingEmptyOrDeleted() const noexcept
    {
        const gp::UInt64 stopMask = (~matchEmptyOrDeleted().raw()) & kMsbs;
        if (stopMask == 0ULL)
        {
            return 8u;
        }
        return static_cast<gp::UInt32>(std::countr_zero(stopMask)) >> 3u;
    }

    /// @brief Converts all special bytes (`Empty`/`Deleted`/`Sentinel`) to `Empty` and all full bytes to `Deleted`.
    /// @param[out] dst Destination pointer to 8 control bytes.
    GP_FORCEINLINE_HINT void convertSpecialToEmptyAndFullToDeleted(SwissCtrl* const dst) const noexcept
    {
        const gp::UInt64 fullMsbs = (~m_ctrl) & kMsbs;
        const gp::UInt64 deletedFill = (fullMsbs >> 7u) * 0x7EULL;
        const gp::UInt64 result = kMsbs | deletedFill;
        std::memcpy(dst, &result, sizeof(result));
    }

private:
    gp::UInt64 m_ctrl{ 0ULL };
};

#if !GP_SWISS_USE_SSE2 && !GP_SWISS_USE_NEON
using SwissGroup = SwissGroupPortable;
#endif

/// @brief Shared static sentinel control group pointed to by all default-constructed (empty) SwissTables.
/// @details Eliminates heap allocations for empty maps while letting `find()` and `begin()` read a valid
///          `kSwissCtrlSentinel` / `kSwissCtrlEmpty` group without branching on `m_ctrl == nullptr`.
alignas(SwissGroup::kWidth) inline constexpr SwissCtrl kSwissEmptyGroup[SwissGroup::kWidth + 1u] = {
    kSwissCtrlSentinel, kSwissCtrlEmpty, kSwissCtrlEmpty, kSwissCtrlEmpty,
    kSwissCtrlEmpty,    kSwissCtrlEmpty, kSwissCtrlEmpty, kSwissCtrlEmpty,
#if GP_SWISS_USE_SSE2
    kSwissCtrlEmpty,    kSwissCtrlEmpty, kSwissCtrlEmpty, kSwissCtrlEmpty,
    kSwissCtrlEmpty,    kSwissCtrlEmpty, kSwissCtrlEmpty, kSwissCtrlEmpty,
#endif
    kSwissCtrlEmpty
};

/// @brief Returns a mutable pointer view to the read-only empty sentinel control array.
/// @note Callers MUST NEVER write through this pointer; capacity `0` guards all mutating paths.
/// @return Pointer to the sentinel byte at the head of `kSwissEmptyGroup`.
[[nodiscard]] GP_FORCEINLINE_HINT SwissCtrl* swissEmptyGroupCtrl() noexcept
{
    return const_cast<SwissCtrl*>(kSwissEmptyGroup);
}

/// @brief Computes the maximum live + tombstone insertions (`7/8` load factor) allowed for SwissTable @p capacity.
/// @details For `capacity == 7` (minimum 8-wide SWAR/NEON table), reserves 1 empty slot (`growth = 6`).
///          For all `capacity = 2^k - 1 >= 15`, returns `capacity - capacity / 8`, guaranteeing at least one
///          `kSwissCtrlEmpty` slot at all times so open-addressed probes always terminate.
/// @param[in] capacity Power-of-two minus one slot count (`2^k - 1`, or `0` for an empty table).
/// @return Maximum growth threshold before rehash or tombstone reclamation.
[[nodiscard]] GP_FORCEINLINE_HINT constexpr gp::USize swissCapacityToGrowth(const gp::USize capacity) noexcept
{
    if (capacity == 0u)
    {
        return 0u;
    }
    if (capacity == 7u)
    {
        return 6u;
    }
    return capacity - (capacity / 8u);
}

/// @brief Computes the smallest valid SwissTable capacity (`2^k - 1 >= SwissGroup::kWidth - 1`) holding @p minGrowth.
/// @param[in] minGrowth Minimum number of live entries to accommodate without rehashing.
/// @return Power-of-two minus one capacity, or `0` when `minGrowth == 0`.
[[nodiscard]] GP_FORCEINLINE_HINT constexpr gp::USize swissNormalizeCapacity(const gp::USize minGrowth) noexcept
{
    if (minGrowth == 0u)
    {
        return 0u;
    }

    gp::USize capacity = SwissGroup::kWidth - 1u;
    constexpr gp::USize kMaxCapacity = (static_cast<gp::USize>(1u) << (sizeof(gp::USize) * 8u - 1u)) - 1u;
    while (swissCapacityToGrowth(capacity) < minGrowth)
    {
        if (capacity >= kMaxCapacity) [[unlikely]]
        {
            return kMaxCapacity;
        }
        capacity = (capacity * 2u) + 1u;
    }
    return capacity;
}

}   // namespace gp::container::detail
