// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "concepts/Concepts.hpp"
#include "CoreMinimal.hpp"
#include "maths/simd/SimdConfig.hpp"   // IWYU pragma: keep
#include "memory/Memory.hpp"
#include "templates/NumericLimits.hpp"
#include <bit>
#include <cstring>
#include <type_traits>

namespace gp::simd
{

/// @brief Reinterprets the object representation of a trivially copyable value as another type of identical size.
/// @tparam InDestType Destination type; must be trivially copyable and match `sizeof(InSrcType)`.
/// @tparam InSrcType Source type; must be trivially copyable.
/// @param[in] value Source value to bit-cast.
/// @return Value of type `InDestType` with the exact bit pattern of `value`.
template <typename InDestType, typename InSrcType>
requires(
    concepts::IsTriviallyCopyable<InDestType> && concepts::IsTriviallyCopyable<InSrcType> &&
    sizeof(InDestType) == sizeof(InSrcType)
)
[[nodiscard]] GP_FORCEINLINE constexpr InDestType bitCast(const InSrcType& value) noexcept
{
    return std::bit_cast<InDestType>(value);
}

/// @brief Checks whether an unsigned size value is a non-zero power of two.
/// @param[in] value Value to test.
/// @return True if `value` is a power of two; false otherwise.
[[nodiscard]] GP_FORCEINLINE constexpr bool isPowerOfTwo(const gp::USize value) noexcept
{
    return value != 0u && (value & (value - 1u)) == 0u;
}

/// @brief Checks whether a requested byte alignment satisfies the alignment requirements of `InType`.
/// @tparam InType Target type whose natural alignment must be met.
/// @param[in] alignment Candidate byte alignment.
/// @return True if `alignment` is a power of two and at least `alignof(InType)`.
template <typename InType>
[[nodiscard]] GP_FORCEINLINE constexpr bool isAlignmentValid(const gp::USize alignment) noexcept
{
    return isPowerOfTwo(alignment) && alignment >= alignof(InType);
}

/// @brief Checks whether a pointer address is aligned to a power-of-two byte boundary.
/// @param[in] ptr Pointer to inspect.
/// @param[in] alignment Power-of-two byte alignment.
/// @return True if `ptr` is aligned to `alignment`; false otherwise.
[[nodiscard]] GP_FORCEINLINE bool isAlignedTo(const void* const ptr, const gp::USize alignment) noexcept
{
    GP_ASSERT(isPowerOfTwo(alignment), "Alignment value must be a power of two.");
    const gp::UIntPtr address = std::bit_cast<gp::UIntPtr>(ptr);
    return (address & static_cast<gp::UIntPtr>(alignment - 1u)) == 0u;
}

/// @brief Checks whether an unsigned integer offset or size is aligned to a power-of-two boundary.
/// @tparam InIntegralType Integral type of the value.
/// @param[in] value Integral value to inspect.
/// @param[in] alignment Power-of-two alignment.
/// @return True if `value` is a multiple of `alignment`; false otherwise.
template <concepts::IsIntegral InIntegralType>
[[nodiscard]] GP_FORCEINLINE constexpr bool isAlignedTo(const InIntegralType value, const gp::USize alignment) noexcept
{
    return (static_cast<gp::USize>(value) & (alignment - 1u)) == 0u;
}

/// @brief Checks whether a typed pointer satisfies the natural alignment of its pointee type.
/// @tparam InType Pointee type.
/// @param[in] ptr Pointer to inspect.
/// @return True if `ptr` is aligned to `alignof(InType)`; false otherwise.
template <typename InType>
[[nodiscard]] GP_FORCEINLINE bool isAligned(const InType* const ptr) noexcept
{
    return isAlignedTo(ptr, alignof(InType));
}

/// @brief Rounds a pointer address up to the next multiple of a power-of-two alignment.
/// @tparam InPtrType Pointee type.
/// @param[in] ptr Input pointer.
/// @param[in] alignment Power-of-two byte alignment.
/// @return Pointer rounded up to `alignment`.
template <typename InPtrType>
[[nodiscard]] GP_FORCEINLINE InPtrType* alignTo(InPtrType* const ptr, const gp::USize alignment) noexcept
{
    GP_ASSERT(isPowerOfTwo(alignment), "Alignment value must be a power of two.");
    const gp::UIntPtr mask = static_cast<gp::UIntPtr>(alignment - 1u);
    const gp::UIntPtr alignedAddress = (std::bit_cast<gp::UIntPtr>(ptr) + mask) & ~mask;
    return std::bit_cast<InPtrType*>(alignedAddress);
}

/// @brief Rounds an integral value up to the next multiple of a power-of-two alignment.
/// @tparam InIntegralType Integral type.
/// @param[in] value Input integral value.
/// @param[in] alignment Power-of-two alignment.
/// @return Value rounded up to `alignment`.
template <concepts::IsIntegral InIntegralType>
[[nodiscard]] GP_FORCEINLINE constexpr InIntegralType
    alignTo(const InIntegralType value, const gp::USize alignment) noexcept
{
    const gp::USize mask = alignment - 1u;
    const gp::USize aligned = (static_cast<gp::USize>(value) + mask) & ~mask;
    return static_cast<InIntegralType>(aligned);
}

/// @brief Checks whether converting `input` to `InDestType` preserves its exact numeric value.
/// @tparam InDestType Target arithmetic type.
/// @tparam InSrcType Source arithmetic or enum type.
/// @param[in] input Source value to validate.
/// @return True if `static_cast<InDestType>(input)` suffers no narrowing or sign loss.
template <concepts::IsArithmetic InDestType, typename InSrcType>
requires(concepts::IsArithmetic<InSrcType> || concepts::IsEnum<InSrcType>)
[[nodiscard]] GP_FORCEINLINE constexpr bool isStaticCastSafe(const InSrcType input) noexcept
{
    if constexpr (concepts::IsFloatingPoint<InDestType> || concepts::IsFloatingPoint<InSrcType>)
    {
        return static_cast<InSrcType>(static_cast<InDestType>(input)) == input;
    }
    else if constexpr (concepts::IsEnum<InSrcType>)
    {
        using UnderlyingType = std::underlying_type_t<InSrcType>;
        return isStaticCastSafe<InDestType>(static_cast<UnderlyingType>(input));
    }
    else if constexpr (std::is_signed_v<InDestType> == std::is_signed_v<InSrcType>)
    {
        return static_cast<InSrcType>(static_cast<InDestType>(input)) == input;
    }
    else if constexpr (std::is_signed_v<InSrcType>)
    {
        return static_cast<gp::Int64>(input) >= 0 && static_cast<InSrcType>(static_cast<InDestType>(input)) == input;
    }
    else
    {
        return static_cast<gp::UInt64>(input) <= static_cast<gp::UInt64>((gp::NumericLimits<InDestType>::max)());
    }
}

/// @brief Performs a `static_cast` with a debug assertion verifying zero numeric data loss.
/// @tparam InDestType Target arithmetic type.
/// @tparam InSrcType Source arithmetic or enum type.
/// @param[in] input Source value to convert.
/// @return Converted value of type `InDestType`.
template <concepts::IsArithmetic InDestType, typename InSrcType>
requires(concepts::IsArithmetic<InSrcType> || concepts::IsEnum<InSrcType>)
[[nodiscard]] GP_FORCEINLINE constexpr InDestType safeStaticCast(const InSrcType input) noexcept
{
    if !consteval
    {
        GP_ASSERT((isStaticCastSafe<InDestType, InSrcType>(input)), "Unsafe static cast resulted in data loss.");
    }
    return static_cast<InDestType>(input);
}

/// @brief Reads a trivially copyable value from a potentially unaligned memory address.
/// @details Uses `std::memcpy` so strict-aliasing and alignment rules are never violated; modern
///          compilers lower this to a single unaligned load instruction on x86/ARM64.
/// @tparam InDataType Trivially copyable value type to load.
/// @param[in] input Pointer to at least `sizeof(InDataType)` readable bytes.
/// @return Loaded value of type `InDataType`.
template <concepts::IsTriviallyCopyable InDataType>
[[nodiscard]] GP_FORCEINLINE InDataType unalignedLoad(const void* const input) noexcept
{
    GP_ASSERT(input != nullptr, "Input pointer cannot be null.");
    InDataType result;
    gp::memory::copyMemory(&result, input, sizeof(InDataType));
    return result;
}

/// @brief Reads a trivially copyable value from an address verified to meet `alignof(InDataType)`.
/// @tparam InDataType Trivially copyable value type to load.
/// @param[in] input Aligned pointer to at least `sizeof(InDataType)` readable bytes.
/// @return Loaded value of type `InDataType`.
template <concepts::IsTriviallyCopyable InDataType>
[[nodiscard]] GP_FORCEINLINE InDataType alignedLoad(const void* const input) noexcept
{
    GP_ASSERT(input != nullptr, "Input pointer cannot be null.");
    GP_ASSERT(isAlignedTo(input, alignof(InDataType)), "Pointer does not satisfy natural alignment for alignedLoad.");
    InDataType result;
    gp::memory::copyMemory(&result, input, sizeof(InDataType));
    return result;
}

/// @brief Writes a trivially copyable value to a potentially unaligned memory address.
/// @tparam InDataType Trivially copyable value type to store.
/// @param[in] input Value to serialize into memory.
/// @param[out] output Pointer to at least `sizeof(InDataType)` writable bytes.
template <concepts::IsTriviallyCopyable InDataType>
GP_FORCEINLINE void unalignedStore(const InDataType& input, void* const output) noexcept
{
    GP_ASSERT(output != nullptr, "Output pointer cannot be null.");
    gp::memory::copyMemory(output, &input, sizeof(InDataType));
}

/// @brief Writes a trivially copyable value to an address verified to meet `alignof(InDataType)`.
/// @tparam InDataType Trivially copyable value type to store.
/// @param[in] input Value to serialize into memory.
/// @param[out] output Aligned pointer to at least `sizeof(InDataType)` writable bytes.
template <concepts::IsTriviallyCopyable InDataType>
GP_FORCEINLINE void alignedStore(const InDataType& input, void* const output) noexcept
{
    GP_ASSERT(output != nullptr, "Output pointer cannot be null.");
    GP_ASSERT(isAlignedTo(output, alignof(InDataType)), "Pointer does not satisfy natural alignment for alignedStore.");
    gp::memory::copyMemory(output, &input, sizeof(InDataType));
}

}   // namespace gp::simd
