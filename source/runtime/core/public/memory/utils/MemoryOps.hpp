// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "concepts/Concepts.hpp"
#include "CoreMinimal.hpp"
#include "memory/Memory.hpp"
#include <memory>
#include <new>   // IWYU pragma: keep
#include <type_traits>
#include <utility>

namespace gp::memory
{

/// @brief Default-constructs a contiguous range of elements in uninitialized memory.
/// @details For trivially constructible types, this is a zero-cost no-op (leaving memory uninitialized for immediate
///          overwrite). For non-trivial types, invokes the default constructor via placement new on each element.
/// @tparam InElementType Element type to construct.
/// @tparam InSizeType Integral count type.
/// @param[in,out] address Pointer to the uninitialized destination buffer.
/// @param[in] count Number of elements to construct.
template <typename InElementType, concepts::IsIntegral InSizeType>
GP_FORCEINLINE_HINT constexpr void defaultConstructItems(void* address, const InSizeType count) noexcept
{
    if constexpr (!concepts::IsTriviallyConstructible<InElementType>)
    {
        if (count <= 0 || address == nullptr) [[unlikely]]
        {
            return;
        }

        InElementType* element = static_cast<InElementType*>(address);
        for (InSizeType i = 0; i < count; ++i)
        {
            ::new (static_cast<void*>(element + i)) InElementType;
        }
    }
    else
    {
        (void)address;
        (void)count;
    }
}

/// @brief Value-constructs (zero-initializes trivial types) a contiguous range of elements in uninitialized memory.
/// @details Trivially constructible types are bulk-zeroed via `zeroMemory`. Non-trivial types invoke `InElementType()`
///          via placement new.
/// @tparam InElementType Element type to value-construct.
/// @tparam InSizeType Integral count type.
/// @param[in,out] address Pointer to the uninitialized destination buffer.
/// @param[in] count Number of elements to construct.
template <typename InElementType, concepts::IsIntegral InSizeType>
GP_FORCEINLINE_HINT void valueConstructItems(void* address, const InSizeType count) noexcept
{
    if (count <= 0 || address == nullptr) [[unlikely]]
    {
        return;
    }

    if constexpr (concepts::IsTriviallyConstructible<InElementType>)
    {
        gp::memory::zeroMemory(address, static_cast<gp::USize>(count) * sizeof(InElementType));
    }
    else
    {
        InElementType* element = static_cast<InElementType*>(address);
        for (InSizeType i = 0; i < count; ++i)
        {
            ::new (static_cast<void*>(element + i)) InElementType();
        }
    }
}

/// @brief Destructs a single element in memory without freeing the underlying storage.
/// @details Compiles to a no-op if `InElementType` is trivially destructible.
/// @tparam InElementType Element type to destruct.
/// @param[in,out] element Pointer to the live element to destruct.
template <typename InElementType>
GP_FORCEINLINE_HINT constexpr void destructItem(InElementType* element) noexcept
{
    if constexpr (!concepts::IsTriviallyDestructible<InElementType>)
    {
        if (element != nullptr) [[likely]]
        {
            using ElementTypeAlias = InElementType;
            element->ElementTypeAlias::~ElementTypeAlias();
        }
    }
    else
    {
        (void)element;
    }
}

/// @brief Destructs a contiguous range of elements in memory without freeing the underlying storage.
/// @details Compiles to a no-op if `InElementType` is trivially destructible.
/// @tparam InElementType Element type to destruct.
/// @tparam InSizeType Integral count type.
/// @param[in,out] elements Pointer to the first element in the range.
/// @param[in] count Number of elements to destruct.
template <typename InElementType, concepts::IsIntegral InSizeType>
GP_FORCEINLINE_HINT constexpr void destructItems(InElementType* elements, const InSizeType count) noexcept
{
    if constexpr (!concepts::IsTriviallyDestructible<InElementType>)
    {
        if (elements == nullptr || count <= 0) [[unlikely]]
        {
            return;
        }

        using ElementTypeAlias = InElementType;
        for (InSizeType i = 0; i < count; ++i)
        {
            elements[i].ElementTypeAlias::~ElementTypeAlias();
        }
    }
    else
    {
        (void)elements;
        (void)count;
    }
}

/// @brief Copy-constructs a range of elements into uninitialized memory from a source range.
/// @details Optimizes to a single `copyMemory` (`memcpy`) call when the source and destination types are identical and
///          bitwise copyable.
/// @tparam InDestinationType Destination element type.
/// @tparam InSourceType Source element type.
/// @tparam InSizeType Integral count type.
/// @param[out] destination Uninitialized destination buffer.
/// @param[in] source Source array of elements to copy from.
/// @param[in] count Number of elements to construct.
template <typename InDestinationType, typename InSourceType, concepts::IsIntegral InSizeType>
GP_FORCEINLINE_HINT void constructItems(void* destination, const InSourceType* source, const InSizeType count) noexcept
{
    if (count <= 0 || destination == nullptr || source == nullptr) [[unlikely]]
    {
        return;
    }

    if constexpr (concepts::IsSameAs<InDestinationType, InSourceType> && concepts::IsBitwiseCopyable<InDestinationType>)
    {
        gp::memory::copyMemory(destination, source, static_cast<gp::USize>(count) * sizeof(InDestinationType));
    }
    else
    {
        InDestinationType* destElement = static_cast<InDestinationType*>(destination);
        for (InSizeType i = 0; i < count; ++i)
        {
            ::new (static_cast<void*>(destElement + i)) InDestinationType(source[i]);
        }
    }
}

/// @brief Copy-constructs `count` copies of `value` into uninitialized memory.
/// @details Trivially copyable values are first copied to a local. A `const InElementType&` may alias the destination,
///          which forces the compiler to reload it after every store and blocks vectorization; a local cannot alias.
/// @tparam InElementType Element type to construct.
/// @tparam InSizeType Integral count type.
/// @param[out] destination Uninitialized destination buffer (or live trivially copyable elements to overwrite).
/// @param[in] count Number of elements to construct.
/// @param[in] value Prototype value. Must not live inside `destination` unless trivially copyable.
template <typename InElementType, concepts::IsIntegral InSizeType>
GP_FORCEINLINE_HINT constexpr void
    fillConstructItems(InElementType* const destination, const InSizeType count, const InElementType& value) noexcept
{
    if constexpr (concepts::IsBitwiseCopyable<InElementType>)
    {
        const InElementType localValue(value);
        for (InSizeType i = 0; i < count; ++i)
        {
            std::construct_at(destination + i, localValue);
        }
    }
    else
    {
        for (InSizeType i = 0; i < count; ++i)
        {
            std::construct_at(destination + i, value);
        }
    }
}

/// @brief Checks whether two ranges of `count` elements are equal.
/// @details Compiles to a single `compareMemory` for `IsBitwiseComparable` types, otherwise compares element-wise.
/// @tparam InElementType Element type to compare.
/// @tparam InSizeType Integral count type.
/// @param[in] lhs First range.
/// @param[in] rhs Second range.
/// @param[in] count Number of elements in each range.
/// @return True if every pair of elements compares equal (also when `count == 0`).
template <typename InElementType, concepts::IsIntegral InSizeType>
[[nodiscard]] GP_FORCEINLINE_HINT constexpr bool
    equalItems(const InElementType* const lhs, const InElementType* const rhs, const InSizeType count) noexcept
{
    if constexpr (concepts::IsBitwiseComparable<InElementType>)
    {
        if (!std::is_constant_evaluated())
        {
            return count == 0 ||
                   gp::memory::compareMemory(lhs, rhs, static_cast<gp::USize>(count) * sizeof(InElementType)) == 0;
        }
    }

    for (InSizeType i = 0; i < count; ++i)
    {
        if (!(lhs[i] == rhs[i]))
        {
            return false;
        }
    }
    return true;
}

/// @brief Finds the first element equal to `value`.
/// @details A loop that exits on the first match cannot be auto-vectorized. For builtin types, this tests one 64-byte
///          block at a time without branching (which vectorizes on every compiler), and only scans element by element
///          inside the block that matched and in the tail.
/// @tparam InElementType Element type to compare.
/// @tparam InSizeType Integral count type.
/// @param[in] elements Range to search.
/// @param[in] count Number of elements in the range.
/// @param[in] value Value to search for.
/// @return Index of the first match, or `count` if there is none.
template <typename InElementType, concepts::IsIntegral InSizeType>
[[nodiscard]] constexpr InSizeType
    findItem(const InElementType* const elements, const InSizeType count, const InElementType& value) noexcept
{
    InSizeType i = 0;
    if constexpr (concepts::IsBitwiseComparable<InElementType> || std::is_floating_point_v<InElementType>)
    {
        constexpr InSizeType kBlockCount = static_cast<InSizeType>(64u / sizeof(InElementType));
        const InElementType localValue = value;
        for (; count - i >= kBlockCount; i += kBlockCount)
        {
            const InElementType* const block = elements + i;
            bool hasMatch = false;
            for (InSizeType j = 0; j < kBlockCount; ++j)
            {
                hasMatch |= (block[j] == localValue);
            }
            if (hasMatch)
            {
                break;
            }
        }
    }

    for (; i < count; ++i)
    {
        if (elements[i] == value)
        {
            return i;
        }
    }
    return count;
}

/// @brief Move-constructs a range of elements into uninitialized memory from a mutable source range.
/// @details Optimizes to `moveMemory` (`memmove`) for bitwise copyable types; otherwise invokes the move constructor
///          per element while leaving source elements in a valid moved-from state.
/// @tparam InElementType Element type to move-construct.
/// @tparam InSizeType Integral count type.
/// @param[out] destination Uninitialized destination buffer.
/// @param[in,out] source Source array of elements to move from.
/// @param[in] count Number of elements to move-construct.
template <typename InElementType, concepts::IsIntegral InSizeType>
GP_FORCEINLINE_HINT void moveConstructItems(void* destination, InElementType* source, const InSizeType count) noexcept
{
    if (count <= 0 || destination == nullptr || source == nullptr) [[unlikely]]
    {
        return;
    }

    if constexpr (concepts::IsBitwiseCopyable<InElementType>)
    {
        gp::memory::moveMemory(destination, source, static_cast<gp::USize>(count) * sizeof(InElementType));
    }
    else
    {
        InElementType* destElement = static_cast<InElementType*>(destination);
        if (destElement > source && destElement < (source + count)) [[unlikely]]
        {
            for (InSizeType i = count; i > 0; --i)
            {
                const InSizeType index = i - static_cast<InSizeType>(1);
                ::new (static_cast<void*>(destElement + index)) InElementType(std::move(source[index]));
            }
        }
        else
        {
            for (InSizeType i = 0; i < count; ++i)
            {
                ::new (static_cast<void*>(destElement + i)) InElementType(std::move(source[i]));
            }
        }
    }
}

/// @brief Destructively relocates a contiguous range of elements to a new uninitialized memory buffer.
/// @details Implements the AAA engine "destructive move" pattern: for `IsRelocatable` types, performs a single bulk
///          `moveMemory` without invoking per-element move constructors or destructors. For non-relocatable types,
///          move-constructs each element at the destination and immediately invokes the destructor on the source.
/// @tparam InDestinationType Destination element type.
/// @tparam InSourceType Source element type.
/// @tparam InSizeType Integral count type.
/// @param[out] destination Uninitialized destination buffer.
/// @param[in,out] source Source array of elements to relocate and end lifetime of.
/// @param[in] count Number of elements to relocate.
template <typename InDestinationType, typename InSourceType, concepts::IsIntegral InSizeType>
GP_FORCEINLINE_HINT void
    relocateConstructItems(void* destination, InSourceType* source, const InSizeType count) noexcept
{
    static_assert(!concepts::IsConst<InSourceType>, "relocateConstructItems: source elements cannot be const.");

    if (count <= 0 || destination == nullptr || source == nullptr) [[unlikely]]
    {
        return;
    }

    if constexpr (concepts::IsSameAs<InDestinationType, InSourceType> && concepts::IsRelocatable<InDestinationType>)
    {
        gp::memory::moveMemory(destination, source, static_cast<gp::USize>(count) * sizeof(InDestinationType));
    }
    else
    {
        using SourceTypeAlias = InSourceType;
        InDestinationType* destElement = static_cast<InDestinationType*>(destination);
        if constexpr (concepts::IsSameAs<InDestinationType, InSourceType>)
        {
            if (destElement > source && destElement < (source + count)) [[unlikely]]
            {
                for (InSizeType i = count; i > 0; --i)
                {
                    const InSizeType index = i - static_cast<InSizeType>(1);
                    ::new (static_cast<void*>(destElement + index)) InDestinationType(std::move(source[index]));
                    source[index].SourceTypeAlias::~SourceTypeAlias();
                }
                return;
            }
        }

        for (InSizeType i = 0; i < count; ++i)
        {
            ::new (static_cast<void*>(destElement + i)) InDestinationType(std::move(source[i]));
            source[i].SourceTypeAlias::~SourceTypeAlias();
        }
    }
}

}   // namespace gp::memory
