// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "concepts/Concepts.hpp"
#include "CoreMinimal.hpp"   // IWYU pragma: keep
#include <bit>

namespace gp::math
{

/// @brief Checks whether an integral value is a power of two.
/// @tparam T Integral type.
/// @param[in] value The value to test.
/// @return @c true if @p value is a strictly positive power of two, @c false otherwise.
template <concepts::IsIntegral T>
[[nodiscard]] constexpr bool isPowerOfTwo(const T value) noexcept
{
    return value > 0 && (value & (value - 1)) == 0;
}

/// @brief Returns the smallest power of two greater than or equal to @p value.
/// @tparam T Integral type.
/// @param[in] value The value to round up.
/// @return Smallest power of two >= @p value, or 1 if @p value is 0.
template <concepts::IsIntegral T>
[[nodiscard]] constexpr T nextPowerOfTwo(T value) noexcept
{
    if (value == 0)
    {
        return 1;
    }
    --value;
    for (USize i = 1; i < sizeof(T) * 8; i *= 2)
    {
        value = static_cast<T>(value | (value >> i));
    }
    return static_cast<T>(value + 1);
}

/// @brief Computes the base 2 logarithm for an unsigned integer value.
/// @tparam T An unsigned integer type.
/// @param[in] value The value to compute the logarithm for.
/// @return The base 2 logarithm of @p value, rounded down to the nearest integer. Returns 0 if @p value is 0.
template <concepts::IsUnsignedIntegral T>
[[nodiscard]] constexpr T floorLog2(const T value) noexcept
{
    if (value == 0)
    {
        return 0;
    }
    return static_cast<T>(std::bit_width(value) - 1);
}

/// @brief Returns the smallest N such that (1 << N) >= value.
/// @tparam T An unsigned integer type.
/// @param[in] value The value to compute the ceiling log2 for.
/// @return The ceiling base 2 logarithm. Returns 0 if @p value is 0 or 1.
template <concepts::IsUnsignedIntegral T>
[[nodiscard]] constexpr T ceilLog2(const T value) noexcept
{
    if (value <= 1)
    {
        return 0;
    }
    return static_cast<T>(std::bit_width(static_cast<T>(value - 1)));
}

/// @brief Counts the number of leading zeros in an unsigned integer value.
/// @tparam T An unsigned integer type.
/// @param[in] value The value to count leading zeros for.
/// @return The number of leading zero bits in @p value. Returns the bit width of T if @p value is 0.
template <concepts::IsUnsignedIntegral T>
[[nodiscard]] constexpr T countLeadingZeros(const T value) noexcept
{
    return static_cast<T>(std::countl_zero(value));
}

/// @brief Counts the number of trailing zeros in an unsigned integer value.
/// @details Uses C++20 `std::countr_zero`, guaranteeing well-defined bit-width results even when @p value is 0.
/// @tparam T An unsigned integer type.
/// @param[in] value The value to count trailing zeros for.
/// @return The number of trailing zero bits starting from bit 0, or the bit width of @c T if @p value is 0.
template <concepts::IsUnsignedIntegral T>
[[nodiscard]] constexpr T countTrailingZeros(const T value) noexcept
{
    return static_cast<T>(std::countr_zero(value));
}

/// @brief Counts the number of set bits (population count) in an unsigned integer value.
/// @tparam T An unsigned integer type.
/// @param[in] value The value whose set bits are counted.
/// @return Number of bits set to 1 in @p value.
template <concepts::IsUnsignedIntegral T>
[[nodiscard]] constexpr T countBits(const T value) noexcept
{
    return static_cast<T>(std::popcount(value));
}

/// @brief Rounds the given number up to the next highest power of two.
/// @tparam T An unsigned integer type.
/// @param[in] value The value to round up.
/// @return The next power of two. Returns 1 if @p value is 0.
template <concepts::IsUnsignedIntegral T>
[[nodiscard]] constexpr T roundUpToPowerOfTwo(const T value) noexcept
{
    return std::bit_ceil(value);
}

/// @brief Rounds the given number down to the nearest power of two.
/// @tparam T An unsigned integer type.
/// @param[in] value The value to round down.
/// @return The nearest power of two below the value. Returns 0 if @p value is 0.
template <concepts::IsUnsignedIntegral T>
[[nodiscard]] constexpr T roundDownToPowerOfTwo(const T value) noexcept
{
    return std::bit_floor(value);
}

/// @brief Isolates the lowest set bit in @p value.
/// @details Uses two's-complement negation (`x & -x`) to mask off every bit except the least significant `1` bit.
/// @tparam T Unsigned integral type.
/// @param[in] value Input bitmask word.
/// @return Word containing only the least significant set bit of @p value, or 0 if @p value is 0.
template <concepts::IsUnsignedIntegral T>
[[nodiscard]] GP_FORCEINLINE_HINT constexpr T isolateLowestSetBit(const T value) noexcept
{
    return static_cast<T>(value & static_cast<T>(T{ 0 } - value));
}

/// @brief Clears the lowest set bit in @p value and returns the updated mask.
/// @details Evaluates `x & (x - 1)` (single `blsr` instruction on x64 BMI1) to strip the lowest `1` bit branchlessly.
/// @tparam T Unsigned integral type.
/// @param[in] value Input bitmask word.
/// @return Copy of @p value with its least significant set bit cleared, or 0 if @p value is 0.
template <concepts::IsUnsignedIntegral T>
[[nodiscard]] GP_FORCEINLINE_HINT constexpr T clearLowestSetBit(const T value) noexcept
{
    return static_cast<T>(value & static_cast<T>(value - T{ 1 }));
}

/// @brief Returns a single-bit mask for @p bitIndex.
/// @tparam T Unsigned integral type.
/// @param[in] bitIndex Zero-based bit position (must be less than the bit width of @c T).
/// @return Value with only bit @p bitIndex set.
template <concepts::IsUnsignedIntegral T>
[[nodiscard]] GP_FORCEINLINE_HINT constexpr T bitMask(const UInt32 bitIndex) noexcept
{
    GP_ASSERT(bitIndex < static_cast<UInt32>(sizeof(T) * 8u) && "Bit index exceeds word width.");
    return static_cast<T>(T{ 1 } << bitIndex);
}

/// @brief Builds a bitmask with the lowest @p bitCount bits set.
/// @tparam T Unsigned integral type.
/// @param[in] bitCount Number of low bits to set (clamped to the bit width of @c T).
/// @return Mask containing @p bitCount trailing one bits.
template <concepts::IsUnsignedIntegral T>
[[nodiscard]] GP_FORCEINLINE_HINT constexpr T trailingBitMask(const UInt32 bitCount) noexcept
{
    constexpr UInt32 kWordBits = static_cast<UInt32>(sizeof(T) * 8u);
    if (bitCount == 0u)
    {
        return T{ 0 };
    }
    if (bitCount >= kWordBits)
    {
        return static_cast<T>(~T{ 0 });
    }
    return static_cast<T>((T{ 1 } << bitCount) - T{ 1 });
}

/// @brief Extracts and clears the lowest set bit index from @p inOutWord.
/// @details Lowers to `tzcnt` + `blsr` on modern x64 targets and `rbit` + `clz` on ARM64, allowing sparse bit loops
///          such as `SparseSet` or dirty-mask sweeps to skip all zero bits in constant time.
/// @note Requires @p inOutWord to be non-zero; use `tryGetAndClearNextBit()` when an empty word is possible.
/// @tparam T Unsigned integral type.
/// @param[in,out] inOutWord Non-zero word whose lowest set bit is extracted and cleared.
/// @return Zero-based index of the extracted bit (`[0, sizeof(T) * 8)`).
template <concepts::IsUnsignedIntegral T>
[[nodiscard]] GP_FORCEINLINE_HINT constexpr UInt32 getAndClearNextBit(T& inOutWord) noexcept
{
    GP_ASSERT(inOutWord != T{ 0 } && "getAndClearNextBit() requires a non-zero word.");
    const UInt32 bitIndex = static_cast<UInt32>(countTrailingZeros(inOutWord));
    inOutWord = static_cast<T>(inOutWord & static_cast<T>(inOutWord - T{ 1 }));
    return bitIndex;
}

/// @brief Extracts and clears the lowest set bit index from @p inOutWord if any bit is set.
/// @tparam T Unsigned integral type.
/// @param[in,out] inOutWord Word whose lowest set bit is extracted and cleared when non-zero.
/// @param[out] outBitIndex Receives the extracted zero-based bit index on success; left untouched if empty.
/// @return True if a set bit was extracted, false when @p inOutWord was zero.
template <concepts::IsUnsignedIntegral T>
[[nodiscard]] GP_FORCEINLINE_HINT constexpr bool tryGetAndClearNextBit(T& inOutWord, UInt32& outBitIndex) noexcept
{
    if (inOutWord == T{ 0 })
    {
        return false;
    }
    outBitIndex = static_cast<UInt32>(countTrailingZeros(inOutWord));
    inOutWord = static_cast<T>(inOutWord & static_cast<T>(inOutWord - T{ 1 }));
    return true;
}

/// @brief Extracts and clears the highest set bit index from @p inOutWord.
/// @note Requires @p inOutWord to be non-zero; use `tryGetAndClearHighestBit()` when an empty word is possible.
/// @tparam T Unsigned integral type.
/// @param[in,out] inOutWord Non-zero word whose most significant set bit is extracted and cleared.
/// @return Zero-based index of the extracted highest set bit (`[0, sizeof(T) * 8)`).
template <concepts::IsUnsignedIntegral T>
[[nodiscard]] GP_FORCEINLINE_HINT constexpr UInt32 getAndClearHighestBit(T& inOutWord) noexcept
{
    GP_ASSERT(inOutWord != T{ 0 } && "getAndClearHighestBit() requires a non-zero word.");
    constexpr UInt32 kMaxBit = static_cast<UInt32>(sizeof(T) * 8u - 1u);
    const UInt32 bitIndex = kMaxBit - static_cast<UInt32>(countLeadingZeros(inOutWord));
    inOutWord = static_cast<T>(inOutWord ^ static_cast<T>(T{ 1 } << bitIndex));
    return bitIndex;
}

/// @brief Extracts and clears the highest set bit index from @p inOutWord if any bit is set.
/// @tparam T Unsigned integral type.
/// @param[in,out] inOutWord Word whose highest set bit is extracted and cleared when non-zero.
/// @param[out] outBitIndex Receives the extracted zero-based bit index on success; left untouched if empty.
/// @return True if a set bit was extracted, false when @p inOutWord was zero.
template <concepts::IsUnsignedIntegral T>
[[nodiscard]] GP_FORCEINLINE_HINT constexpr bool tryGetAndClearHighestBit(T& inOutWord, UInt32& outBitIndex) noexcept
{
    if (inOutWord == T{ 0 })
    {
        return false;
    }
    constexpr UInt32 kMaxBit = static_cast<UInt32>(sizeof(T) * 8u - 1u);
    outBitIndex = kMaxBit - static_cast<UInt32>(countLeadingZeros(inOutWord));
    inOutWord = static_cast<T>(inOutWord ^ static_cast<T>(T{ 1 } << outBitIndex));
    return true;
}

namespace detail
{

/// @brief Spreads the low 16 bits of @p value so one zero bit separates each (`...dcba -> ...0d0c0b0a`).
/// @param[in] value Source bits; bits above 15 are discarded.
/// @return The spread bits, occupying the even positions of the result.
[[nodiscard]] constexpr UInt32 spreadBitsBy1(UInt32 value) noexcept
{
    value &= 0x0000FFFFu;
    value = (value | (value << 8u)) & 0x00FF00FFu;
    value = (value | (value << 4u)) & 0x0F0F0F0Fu;
    value = (value | (value << 2u)) & 0x33333333u;
    value = (value | (value << 1u)) & 0x55555555u;
    return value;
}

/// @brief Inverse of `spreadBitsBy1()`: gathers the even bits of @p value into its low 16 bits.
/// @param[in] value Spread bits; odd bits are discarded.
/// @return The compacted 16-bit value.
[[nodiscard]] constexpr UInt32 compactBitsBy1(UInt32 value) noexcept
{
    value &= 0x55555555u;
    value = (value ^ (value >> 1u)) & 0x33333333u;
    value = (value ^ (value >> 2u)) & 0x0F0F0F0Fu;
    value = (value ^ (value >> 4u)) & 0x00FF00FFu;
    value = (value ^ (value >> 8u)) & 0x0000FFFFu;
    return value;
}

/// @brief Spreads the low 10 bits of @p value so two zero bits separate each (`...cba -> ...00c00b00a`).
/// @param[in] value Source bits; bits above 9 are discarded.
/// @return The spread bits, occupying every third position of the result (bits 0, 3, ..., 27).
[[nodiscard]] constexpr UInt32 spreadBitsBy2(UInt32 value) noexcept
{
    value &= 0x000003FFu;
    value = (value | (value << 16u)) & 0x030000FFu;
    value = (value | (value << 8u)) & 0x0300F00Fu;
    value = (value | (value << 4u)) & 0x030C30C3u;
    value = (value | (value << 2u)) & 0x09249249u;
    return value;
}

/// @brief Inverse of `spreadBitsBy2()`: gathers every third bit of @p value into its low 10 bits.
/// @param[in] value Spread bits; bits outside positions 0, 3, ..., 27 are discarded.
/// @return The compacted 10-bit value.
[[nodiscard]] constexpr UInt32 compactBitsBy2(UInt32 value) noexcept
{
    value &= 0x09249249u;
    value = (value ^ (value >> 2u)) & 0x030C30C3u;
    value = (value ^ (value >> 4u)) & 0x0300F00Fu;
    value = (value ^ (value >> 8u)) & 0xFF0000FFu;
    value = (value ^ (value >> 16u)) & 0x000003FFu;
    return value;
}

}   // namespace detail

/// @brief Interleaves two 16-bit coordinates into a 32-bit Morton (Z-order) code.
/// @details Bit `i` of @p x lands at bit `2i`, bit `i` of @p y at bit `2i + 1`. Sorting by the code walks a 2D grid
///          along a Z-shaped space-filling curve, so cells close in the sort order are close in space: the property
///          spatial hashes and screen-tile orderings rely on for cache locality.
/// @note Pure shift-and-mask (no BMI2 `pdep`): `constexpr`, portable, and transcribable to HLSL unchanged.
/// @param[in] x X coordinate; bits above 15 are discarded.
/// @param[in] y Y coordinate; bits above 15 are discarded.
/// @return The 32-bit Morton code.
[[nodiscard]] constexpr UInt32 morton2D(const UInt32 x, const UInt32 y) noexcept
{
    return detail::spreadBitsBy1(x) | (detail::spreadBitsBy1(y) << 1u);
}

/// @brief Interleaves three 10-bit coordinates into a 30-bit Morton (Z-order) code.
/// @details Bit `i` of @p x lands at bit `3i`, of @p y at `3i + 1`, of @p z at `3i + 2`. Used to order clusters,
///          light BVH leaves, and spatial-hash cells so that neighbors in memory are neighbors in space.
/// @param[in] x X coordinate; bits above 9 are discarded.
/// @param[in] y Y coordinate; bits above 9 are discarded.
/// @param[in] z Z coordinate; bits above 9 are discarded.
/// @return The 30-bit Morton code (bits 30 and 31 are always zero).
[[nodiscard]] constexpr UInt32 morton3D(const UInt32 x, const UInt32 y, const UInt32 z) noexcept
{
    return detail::spreadBitsBy2(x) | (detail::spreadBitsBy2(y) << 1u) | (detail::spreadBitsBy2(z) << 2u);
}

/// @brief Recovers the two coordinates interleaved by `morton2D()`.
/// @param[in] code 32-bit Morton code.
/// @param[out] outX Receives the X coordinate (`[0, 65535]`).
/// @param[out] outY Receives the Y coordinate (`[0, 65535]`).
constexpr void decodeMorton2D(const UInt32 code, UInt32& outX, UInt32& outY) noexcept
{
    outX = detail::compactBitsBy1(code);
    outY = detail::compactBitsBy1(code >> 1u);
}

/// @brief Recovers the three coordinates interleaved by `morton3D()`.
/// @param[in] code 30-bit Morton code; bits 30 and 31 are ignored.
/// @param[out] outX Receives the X coordinate (`[0, 1023]`).
/// @param[out] outY Receives the Y coordinate (`[0, 1023]`).
/// @param[out] outZ Receives the Z coordinate (`[0, 1023]`).
constexpr void decodeMorton3D(const UInt32 code, UInt32& outX, UInt32& outY, UInt32& outZ) noexcept
{
    outX = detail::compactBitsBy2(code);
    outY = detail::compactBitsBy2(code >> 1u);
    outZ = detail::compactBitsBy2(code >> 2u);
}

}   // namespace gp::math
