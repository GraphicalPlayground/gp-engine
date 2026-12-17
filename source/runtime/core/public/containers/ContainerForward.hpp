// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "concepts/Concepts.hpp"
#include "CoreMinimal.hpp"   // IWYU pragma: keep
#include "memory/MemoryForward.hpp"

namespace gp::container
{

namespace detail
{

/// @brief Rounds an inline queue element count up to the smallest power of two (`>= 1`).
/// @param[in] elementCount Requested minimum inline element count.
/// @return Power-of-two element count used to size `InlineQueue` and `FixedQueue` backing slabs.
[[nodiscard]] consteval gp::USize roundUpQueueInlineCount(const gp::USize elementCount) noexcept
{
    gp::USize value = (elementCount > 0u) ? elementCount : 1u;
    --value;
    value |= value >> 1u;
    value |= value >> 2u;
    value |= value >> 4u;
    value |= value >> 8u;
    value |= value >> 16u;
    value |= value >> 32u;
    return value + 1u;
}

}   // namespace detail

/// @section Details forward declarations

template <typename InT, bool InAllowDuplicateKeys = false>
struct DefaultKeyFunctions;
template <typename InKeyType, typename InValueType, bool InAllowDuplicateKeys>
struct DefaultMapHashtableKeyFunctions;
template <typename InKeyType>
struct DefaultHash;
template <typename InKeyType>
struct DefaultEqual;
template <typename InT = void>
struct Less;

/// @section String related forward declarations

enum class SearchCase : gp::UInt8;
enum class SearchDir : gp::UInt8;
enum class StringSplitOptions : gp::UInt8;
enum class NameFindMode : gp::UInt8;

using NameEntryId = gp::UInt32;
struct NameEntryHeader;
class NameHash;
class NamePool;
class Name;

template <concepts::IsCharacter InCharT>
struct CharTraits;

template <concepts::IsCharacter InCharT>
class BasicStringView;

template <concepts::IsCharacter InCharT, gp::USize InN>
class BasicFixedString;

template <concepts::IsCharacter InCharT, typename InAllocator = gp::memory::DefaultAllocator>
class BasicString;

/// @section Vector & View related forward declarations

template <typename InT, typename InAllocator = gp::memory::DefaultAllocator>
class Vector;

template <typename InT>
class VectorView;

template <typename InT>
class StridedView;

}   // namespace gp::container

namespace gp
{

// TODO: Move this out of there
template <typename>
struct TypeTraits;

/// @section String aliases forward declarations

using StringView = container::BasicStringView<char>;
using WStringView = container::BasicStringView<wchar_t>;
using U8StringView = container::BasicStringView<char8_t>;
using U16StringView = container::BasicStringView<char16_t>;
using U32StringView = container::BasicStringView<char32_t>;

template <gp::USize InN>
using FixedString = container::BasicFixedString<char, InN>;
template <gp::USize InN>
using FixedWString = container::BasicFixedString<wchar_t, InN>;
template <gp::USize InN>
using FixedU8String = container::BasicFixedString<char8_t, InN>;
template <gp::USize InN>
using FixedU16String = container::BasicFixedString<char16_t, InN>;
template <gp::USize InN>
using FixedU32String = container::BasicFixedString<char32_t, InN>;

using String = container::BasicString<char, gp::memory::DefaultAllocator>;
using WString = container::BasicString<wchar_t, gp::memory::DefaultAllocator>;
using U8String = container::BasicString<char8_t, gp::memory::DefaultAllocator>;
using U16String = container::BasicString<char16_t, gp::memory::DefaultAllocator>;
using U32String = container::BasicString<char32_t, gp::memory::DefaultAllocator>;

using ScratchString = container::BasicString<char, gp::memory::ThreadScratchAllocator>;
using PolymorphicString = container::BasicString<char, gp::memory::PolymorphicAllocator>;

template <
    gp::USize InCapacityBytes,
    gp::UInt32 InAlignment = 8u,
    typename InFallbackAllocator = gp::memory::DefaultAllocator>
using InlineString =
    container::BasicString<char, gp::memory::InlineAllocator<InCapacityBytes, InAlignment, InFallbackAllocator>>;

using NameFindMode = container::NameFindMode;
using NameEntryId = container::NameEntryId;
using NameEntryHeader = container::NameEntryHeader;
using NameHash = container::NameHash;
using NamePool = container::NamePool;
using Name = container::Name;

/// @section Array related forward declarations

template <typename InT, USize InN, USize InAlignment = alignof(InT)>
class Array;

template <typename InAllocator = gp::memory::DefaultAllocator>
class BitArray;

using ScratchBitArray = BitArray<gp::memory::ThreadScratchAllocator>;
using PolymorphicBitArray = BitArray<gp::memory::PolymorphicAllocator>;

template <
    gp::USize InCapacityBytes,
    gp::UInt32 InAlignment = 8u,
    typename InFallbackAllocator = gp::memory::DefaultAllocator>
using InlineBitArray = BitArray<gp::memory::InlineAllocator<InCapacityBytes, InAlignment, InFallbackAllocator>>;

/// @section Vector related forward declarations

using container::Vector;

template <typename InT>
using Vector64 = container::Vector<InT, gp::memory::DefaultAllocator>;

template <typename InT>
using ScratchVector = container::Vector<InT, gp::memory::ThreadScratchAllocator>;

template <typename InT>
using PolymorphicVector = container::Vector<InT, gp::memory::PolymorphicAllocator>;

template <typename InT, gp::UInt32 InAlignment = static_cast<gp::UInt32>(alignof(InT))>
using AlignedVector = container::Vector<InT, gp::memory::AlignedHeapAllocator<(InAlignment > 8u ? InAlignment : 8u)>>;

template <typename InT, gp::USize InElementCount, typename InFallbackAllocator = gp::memory::DefaultAllocator>
using InlineVector = container::Vector<
    InT,
    gp::memory::InlineAllocator<
        (InElementCount > 0u ? InElementCount * sizeof(InT) : sizeof(InT)),
        static_cast<gp::UInt32>(alignof(InT) > 8u ? alignof(InT) : 8u),
        InFallbackAllocator>>;

template <typename InT, gp::USize InElementCount>
using FixedVector = container::Vector<
    InT,
    gp::memory::FixedBufferAllocator<
        (InElementCount > 0u ? InElementCount * sizeof(InT) : sizeof(InT)),
        static_cast<gp::UInt32>(alignof(InT) > 8u ? alignof(InT) : 8u)>>;

using container::VectorView;

template <typename InT>
using VectorView64 = container::VectorView<InT>;

template <typename InT>
using ConstVectorView = container::VectorView<const InT>;

template <typename InT>
using ConstVectorView64 = container::VectorView<const InT>;

/// @section Map related forward declarations

struct MapSlotId;

template <
    typename InKeyType,
    typename InValueType,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>,
    typename InAllocator = gp::memory::DefaultAllocator>
class Map;

template <
    typename InKeyType,
    typename InValueType,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>,
    typename InAllocator = gp::memory::DefaultAllocator>
class MultiMap;

template <
    typename InKeyType,
    typename InValueType,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>,
    typename InAllocator = gp::memory::DefaultAllocator>
class CompactMap;

template <
    typename InKeyType,
    typename InValueType,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>,
    typename InAllocator = gp::memory::DefaultAllocator>
class CompactMultiMap;

template <
    typename InKeyType,
    typename InValueType,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>,
    typename InAllocator = gp::memory::DefaultAllocator>
class SparseMap;

template <
    typename InKeyType,
    typename InValueType,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>,
    typename InAllocator = gp::memory::DefaultAllocator>
class SparseMultiMap;

template <
    typename InKeyType,
    typename InValueType,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>>
using ScratchMap = Map<InKeyType, InValueType, InHash, InEqual, gp::memory::ThreadScratchAllocator>;

template <
    typename InKeyType,
    typename InValueType,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>>
using PolymorphicMap = Map<InKeyType, InValueType, InHash, InEqual, gp::memory::PolymorphicAllocator>;

template <
    typename InKeyType,
    typename InValueType,
    gp::USize InCapacityBytes,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>,
    typename InFallbackAllocator = gp::memory::DefaultAllocator>
using InlineMap =
    Map<InKeyType,
        InValueType,
        InHash,
        InEqual,
        gp::memory::InlineAllocator<
            InCapacityBytes,
            static_cast<gp::UInt32>(
                (alignof(InKeyType) > alignof(InValueType) ? alignof(InKeyType) : alignof(InValueType)) > 16u
                    ? (alignof(InKeyType) > alignof(InValueType) ? alignof(InKeyType) : alignof(InValueType))
                    : 16u
            ),
            InFallbackAllocator>>;

template <
    typename InKeyType,
    typename InValueType,
    gp::USize InCapacityBytes,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>>
using FixedMap =
    Map<InKeyType,
        InValueType,
        InHash,
        InEqual,
        gp::memory::FixedBufferAllocator<
            InCapacityBytes,
            static_cast<gp::UInt32>(
                (alignof(InKeyType) > alignof(InValueType) ? alignof(InKeyType) : alignof(InValueType)) > 16u
                    ? (alignof(InKeyType) > alignof(InValueType) ? alignof(InKeyType) : alignof(InValueType))
                    : 16u
            )>>;

template <
    typename InKeyType,
    typename InValueType,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>>
using ScratchMultiMap = MultiMap<InKeyType, InValueType, InHash, InEqual, gp::memory::ThreadScratchAllocator>;

template <
    typename InKeyType,
    typename InValueType,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>>
using PolymorphicMultiMap = MultiMap<InKeyType, InValueType, InHash, InEqual, gp::memory::PolymorphicAllocator>;

template <
    typename InKeyType,
    typename InValueType,
    gp::USize InCapacityBytes,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>,
    typename InFallbackAllocator = gp::memory::DefaultAllocator>
using InlineMultiMap = MultiMap<
    InKeyType,
    InValueType,
    InHash,
    InEqual,
    gp::memory::InlineAllocator<
        InCapacityBytes,
        static_cast<gp::UInt32>(
            (alignof(InKeyType) > alignof(InValueType) ? alignof(InKeyType) : alignof(InValueType)) > 16u
                ? (alignof(InKeyType) > alignof(InValueType) ? alignof(InKeyType) : alignof(InValueType))
                : 16u
        ),
        InFallbackAllocator>>;

template <
    typename InKeyType,
    typename InValueType,
    gp::USize InCapacityBytes,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>>
using FixedMultiMap = MultiMap<
    InKeyType,
    InValueType,
    InHash,
    InEqual,
    gp::memory::FixedBufferAllocator<
        InCapacityBytes,
        static_cast<gp::UInt32>(
            (alignof(InKeyType) > alignof(InValueType) ? alignof(InKeyType) : alignof(InValueType)) > 16u
                ? (alignof(InKeyType) > alignof(InValueType) ? alignof(InKeyType) : alignof(InValueType))
                : 16u
        )>>;

template <
    typename InKeyType,
    typename InValueType,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>>
using ScratchCompactMap = CompactMap<InKeyType, InValueType, InHash, InEqual, gp::memory::ThreadScratchAllocator>;

template <
    typename InKeyType,
    typename InValueType,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>>
using PolymorphicCompactMap = CompactMap<InKeyType, InValueType, InHash, InEqual, gp::memory::PolymorphicAllocator>;

template <
    typename InKeyType,
    typename InValueType,
    gp::USize InCapacityBytes,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>,
    typename InFallbackAllocator = gp::memory::DefaultAllocator>
using InlineCompactMap = CompactMap<
    InKeyType,
    InValueType,
    InHash,
    InEqual,
    gp::memory::InlineAllocator<
        InCapacityBytes,
        static_cast<gp::UInt32>(
            (alignof(InKeyType) > alignof(InValueType) ? alignof(InKeyType) : alignof(InValueType)) > 16u
                ? (alignof(InKeyType) > alignof(InValueType) ? alignof(InKeyType) : alignof(InValueType))
                : 16u
        ),
        InFallbackAllocator>>;

template <
    typename InKeyType,
    typename InValueType,
    gp::USize InCapacityBytes,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>>
using FixedCompactMap = CompactMap<
    InKeyType,
    InValueType,
    InHash,
    InEqual,
    gp::memory::FixedBufferAllocator<
        InCapacityBytes,
        static_cast<gp::UInt32>(
            (alignof(InKeyType) > alignof(InValueType) ? alignof(InKeyType) : alignof(InValueType)) > 16u
                ? (alignof(InKeyType) > alignof(InValueType) ? alignof(InKeyType) : alignof(InValueType))
                : 16u
        )>>;

template <
    typename InKeyType,
    typename InValueType,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>>
using ScratchCompactMultiMap =
    CompactMultiMap<InKeyType, InValueType, InHash, InEqual, gp::memory::ThreadScratchAllocator>;

template <
    typename InKeyType,
    typename InValueType,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>>
using PolymorphicCompactMultiMap =
    CompactMultiMap<InKeyType, InValueType, InHash, InEqual, gp::memory::PolymorphicAllocator>;

template <
    typename InKeyType,
    typename InValueType,
    gp::USize InCapacityBytes,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>,
    typename InFallbackAllocator = gp::memory::DefaultAllocator>
using InlineCompactMultiMap = CompactMultiMap<
    InKeyType,
    InValueType,
    InHash,
    InEqual,
    gp::memory::InlineAllocator<
        InCapacityBytes,
        static_cast<gp::UInt32>(
            (alignof(InKeyType) > alignof(InValueType) ? alignof(InKeyType) : alignof(InValueType)) > 16u
                ? (alignof(InKeyType) > alignof(InValueType) ? alignof(InKeyType) : alignof(InValueType))
                : 16u
        ),
        InFallbackAllocator>>;

template <
    typename InKeyType,
    typename InValueType,
    gp::USize InCapacityBytes,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>>
using FixedCompactMultiMap = CompactMultiMap<
    InKeyType,
    InValueType,
    InHash,
    InEqual,
    gp::memory::FixedBufferAllocator<
        InCapacityBytes,
        static_cast<gp::UInt32>(
            (alignof(InKeyType) > alignof(InValueType) ? alignof(InKeyType) : alignof(InValueType)) > 16u
                ? (alignof(InKeyType) > alignof(InValueType) ? alignof(InKeyType) : alignof(InValueType))
                : 16u
        )>>;

template <
    typename InKeyType,
    typename InValueType,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>>
using ScratchSparseMap = SparseMap<InKeyType, InValueType, InHash, InEqual, gp::memory::ThreadScratchAllocator>;

template <
    typename InKeyType,
    typename InValueType,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>>
using PolymorphicSparseMap = SparseMap<InKeyType, InValueType, InHash, InEqual, gp::memory::PolymorphicAllocator>;

template <
    typename InKeyType,
    typename InValueType,
    gp::USize InCapacityBytes,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>,
    typename InFallbackAllocator = gp::memory::DefaultAllocator>
using InlineSparseMap = SparseMap<
    InKeyType,
    InValueType,
    InHash,
    InEqual,
    gp::memory::InlineAllocator<
        InCapacityBytes,
        static_cast<gp::UInt32>(
            (alignof(InKeyType) > alignof(InValueType) ? alignof(InKeyType) : alignof(InValueType)) > 16u
                ? (alignof(InKeyType) > alignof(InValueType) ? alignof(InKeyType) : alignof(InValueType))
                : 16u
        ),
        InFallbackAllocator>>;

template <
    typename InKeyType,
    typename InValueType,
    gp::USize InCapacityBytes,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>>
using FixedSparseMap = SparseMap<
    InKeyType,
    InValueType,
    InHash,
    InEqual,
    gp::memory::FixedBufferAllocator<
        InCapacityBytes,
        static_cast<gp::UInt32>(
            (alignof(InKeyType) > alignof(InValueType) ? alignof(InKeyType) : alignof(InValueType)) > 16u
                ? (alignof(InKeyType) > alignof(InValueType) ? alignof(InKeyType) : alignof(InValueType))
                : 16u
        )>>;

template <
    typename InKeyType,
    typename InValueType,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>>
using ScratchSparseMultiMap =
    SparseMultiMap<InKeyType, InValueType, InHash, InEqual, gp::memory::ThreadScratchAllocator>;

template <
    typename InKeyType,
    typename InValueType,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>>
using PolymorphicSparseMultiMap =
    SparseMultiMap<InKeyType, InValueType, InHash, InEqual, gp::memory::PolymorphicAllocator>;

template <
    typename InKeyType,
    typename InValueType,
    gp::USize InCapacityBytes,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>,
    typename InFallbackAllocator = gp::memory::DefaultAllocator>
using InlineSparseMultiMap = SparseMultiMap<
    InKeyType,
    InValueType,
    InHash,
    InEqual,
    gp::memory::InlineAllocator<
        InCapacityBytes,
        static_cast<gp::UInt32>(
            (alignof(InKeyType) > alignof(InValueType) ? alignof(InKeyType) : alignof(InValueType)) > 16u
                ? (alignof(InKeyType) > alignof(InValueType) ? alignof(InKeyType) : alignof(InValueType))
                : 16u
        ),
        InFallbackAllocator>>;

template <
    typename InKeyType,
    typename InValueType,
    gp::USize InCapacityBytes,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>>
using FixedSparseMultiMap = SparseMultiMap<
    InKeyType,
    InValueType,
    InHash,
    InEqual,
    gp::memory::FixedBufferAllocator<
        InCapacityBytes,
        static_cast<gp::UInt32>(
            (alignof(InKeyType) > alignof(InValueType) ? alignof(InKeyType) : alignof(InValueType)) > 16u
                ? (alignof(InKeyType) > alignof(InValueType) ? alignof(InKeyType) : alignof(InValueType))
                : 16u
        )>>;

template <
    typename InKeyType,
    typename InValueType,
    typename InArrayAllocator = gp::memory::DefaultAllocator,
    typename InSortPredicate = container::Less<typename TypeTraits<InKeyType>::ConstPointerType>>
class SortedMap;
template <
    typename InT,
    typename InArrayAllocator = gp::memory::DefaultAllocator,
    typename InSortPredicate = container::Less<InT>>
class SortedSet;

/// @section Set related forward declarations

struct SetSlotId;

template <
    typename InKeyType,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>,
    typename InAllocator = gp::memory::DefaultAllocator>
class Set;

template <
    typename InKeyType,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>,
    typename InAllocator = gp::memory::DefaultAllocator>
class MultiSet;

template <
    typename InKeyType,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>,
    typename InAllocator = gp::memory::DefaultAllocator>
class CompactSet;

template <
    typename InKeyType,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>,
    typename InAllocator = gp::memory::DefaultAllocator>
class CompactMultiSet;

template <
    typename InKeyType,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>,
    typename InAllocator = gp::memory::DefaultAllocator>
class SparseSet;

template <
    typename InKeyType,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>,
    typename InAllocator = gp::memory::DefaultAllocator>
class SparseMultiSet;

template <
    typename InKeyType,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>>
using ScratchSet = Set<InKeyType, InHash, InEqual, gp::memory::ThreadScratchAllocator>;

template <
    typename InKeyType,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>>
using PolymorphicSet = Set<InKeyType, InHash, InEqual, gp::memory::PolymorphicAllocator>;

template <
    typename InKeyType,
    gp::USize InCapacityBytes,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>,
    typename InFallbackAllocator = gp::memory::DefaultAllocator>
using InlineSet =
    Set<InKeyType,
        InHash,
        InEqual,
        gp::memory::InlineAllocator<
            InCapacityBytes,
            static_cast<gp::UInt32>(alignof(InKeyType) > 16u ? alignof(InKeyType) : 16u),
            InFallbackAllocator>>;

template <
    typename InKeyType,
    gp::USize InCapacityBytes,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>>
using FixedSet =
    Set<InKeyType,
        InHash,
        InEqual,
        gp::memory::FixedBufferAllocator<
            InCapacityBytes,
            static_cast<gp::UInt32>(alignof(InKeyType) > 16u ? alignof(InKeyType) : 16u)>>;

template <
    typename InKeyType,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>>
using ScratchMultiSet = MultiSet<InKeyType, InHash, InEqual, gp::memory::ThreadScratchAllocator>;

template <
    typename InKeyType,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>>
using PolymorphicMultiSet = MultiSet<InKeyType, InHash, InEqual, gp::memory::PolymorphicAllocator>;

template <
    typename InKeyType,
    gp::USize InCapacityBytes,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>,
    typename InFallbackAllocator = gp::memory::DefaultAllocator>
using InlineMultiSet = MultiSet<
    InKeyType,
    InHash,
    InEqual,
    gp::memory::InlineAllocator<
        InCapacityBytes,
        static_cast<gp::UInt32>(alignof(InKeyType) > 16u ? alignof(InKeyType) : 16u),
        InFallbackAllocator>>;

template <
    typename InKeyType,
    gp::USize InCapacityBytes,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>>
using FixedMultiSet = MultiSet<
    InKeyType,
    InHash,
    InEqual,
    gp::memory::FixedBufferAllocator<
        InCapacityBytes,
        static_cast<gp::UInt32>(alignof(InKeyType) > 16u ? alignof(InKeyType) : 16u)>>;

template <
    typename InKeyType,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>>
using ScratchCompactSet = CompactSet<InKeyType, InHash, InEqual, gp::memory::ThreadScratchAllocator>;

template <
    typename InKeyType,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>>
using PolymorphicCompactSet = CompactSet<InKeyType, InHash, InEqual, gp::memory::PolymorphicAllocator>;

template <
    typename InKeyType,
    gp::USize InCapacityBytes,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>,
    typename InFallbackAllocator = gp::memory::DefaultAllocator>
using InlineCompactSet = CompactSet<
    InKeyType,
    InHash,
    InEqual,
    gp::memory::InlineAllocator<
        InCapacityBytes,
        static_cast<gp::UInt32>(alignof(InKeyType) > 16u ? alignof(InKeyType) : 16u),
        InFallbackAllocator>>;

template <
    typename InKeyType,
    gp::USize InCapacityBytes,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>>
using FixedCompactSet = CompactSet<
    InKeyType,
    InHash,
    InEqual,
    gp::memory::FixedBufferAllocator<
        InCapacityBytes,
        static_cast<gp::UInt32>(alignof(InKeyType) > 16u ? alignof(InKeyType) : 16u)>>;

template <
    typename InKeyType,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>>
using ScratchCompactMultiSet = CompactMultiSet<InKeyType, InHash, InEqual, gp::memory::ThreadScratchAllocator>;

template <
    typename InKeyType,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>>
using PolymorphicCompactMultiSet = CompactMultiSet<InKeyType, InHash, InEqual, gp::memory::PolymorphicAllocator>;

template <
    typename InKeyType,
    gp::USize InCapacityBytes,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>,
    typename InFallbackAllocator = gp::memory::DefaultAllocator>
using InlineCompactMultiSet = CompactMultiSet<
    InKeyType,
    InHash,
    InEqual,
    gp::memory::InlineAllocator<
        InCapacityBytes,
        static_cast<gp::UInt32>(alignof(InKeyType) > 16u ? alignof(InKeyType) : 16u),
        InFallbackAllocator>>;

template <
    typename InKeyType,
    gp::USize InCapacityBytes,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>>
using FixedCompactMultiSet = CompactMultiSet<
    InKeyType,
    InHash,
    InEqual,
    gp::memory::FixedBufferAllocator<
        InCapacityBytes,
        static_cast<gp::UInt32>(alignof(InKeyType) > 16u ? alignof(InKeyType) : 16u)>>;

template <
    typename InKeyType,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>>
using ScratchSparseSet = SparseSet<InKeyType, InHash, InEqual, gp::memory::ThreadScratchAllocator>;

template <
    typename InKeyType,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>>
using PolymorphicSparseSet = SparseSet<InKeyType, InHash, InEqual, gp::memory::PolymorphicAllocator>;

template <
    typename InKeyType,
    gp::USize InCapacityBytes,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>,
    typename InFallbackAllocator = gp::memory::DefaultAllocator>
using InlineSparseSet = SparseSet<
    InKeyType,
    InHash,
    InEqual,
    gp::memory::InlineAllocator<
        InCapacityBytes,
        static_cast<gp::UInt32>(alignof(InKeyType) > 16u ? alignof(InKeyType) : 16u),
        InFallbackAllocator>>;

template <
    typename InKeyType,
    gp::USize InCapacityBytes,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>>
using FixedSparseSet = SparseSet<
    InKeyType,
    InHash,
    InEqual,
    gp::memory::FixedBufferAllocator<
        InCapacityBytes,
        static_cast<gp::UInt32>(alignof(InKeyType) > 16u ? alignof(InKeyType) : 16u)>>;

template <
    typename InKeyType,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>>
using ScratchSparseMultiSet = SparseMultiSet<InKeyType, InHash, InEqual, gp::memory::ThreadScratchAllocator>;

template <
    typename InKeyType,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>>
using PolymorphicSparseMultiSet = SparseMultiSet<InKeyType, InHash, InEqual, gp::memory::PolymorphicAllocator>;

template <
    typename InKeyType,
    gp::USize InCapacityBytes,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>,
    typename InFallbackAllocator = gp::memory::DefaultAllocator>
using InlineSparseMultiSet = SparseMultiSet<
    InKeyType,
    InHash,
    InEqual,
    gp::memory::InlineAllocator<
        InCapacityBytes,
        static_cast<gp::UInt32>(alignof(InKeyType) > 16u ? alignof(InKeyType) : 16u),
        InFallbackAllocator>>;

template <
    typename InKeyType,
    gp::USize InCapacityBytes,
    typename InHash = container::DefaultHash<InKeyType>,
    typename InEqual = container::DefaultEqual<InKeyType>>
using FixedSparseMultiSet = SparseMultiSet<
    InKeyType,
    InHash,
    InEqual,
    gp::memory::FixedBufferAllocator<
        InCapacityBytes,
        static_cast<gp::UInt32>(alignof(InKeyType) > 16u ? alignof(InKeyType) : 16u)>>;

using container::StridedView;

template <typename InT>
using StridedView64 = container::StridedView<InT>;

template <typename InT>
using ConstStridedView = container::StridedView<const InT>;

template <typename InT>
using ConstStridedView64 = container::StridedView<const InT>;

template <gp::USize InBitCount>
class BitSet;

/// @section Queue related forward declarations

template <typename InT>
class SPSCRingBuffer;

template <typename InT, typename InAllocator = gp::memory::DefaultAllocator>
class Queue;

template <typename InT>
using ScratchQueue = Queue<InT, gp::memory::ThreadScratchAllocator>;

template <typename InT>
using PolymorphicQueue = Queue<InT, gp::memory::PolymorphicAllocator>;

template <typename InT, gp::UInt32 InAlignment = static_cast<gp::UInt32>(alignof(InT))>
using AlignedQueue = Queue<InT, gp::memory::AlignedHeapAllocator<(InAlignment > 8u ? InAlignment : 8u)>>;

template <typename InT, gp::USize InElementCount, typename InFallbackAllocator = gp::memory::DefaultAllocator>
using InlineQueue = Queue<
    InT,
    gp::memory::InlineAllocator<
        container::detail::roundUpQueueInlineCount(InElementCount) * sizeof(InT),
        static_cast<gp::UInt32>(alignof(InT) > 8u ? alignof(InT) : 8u),
        InFallbackAllocator>>;

template <typename InT, gp::USize InElementCount>
using FixedQueue = Queue<
    InT,
    gp::memory::FixedBufferAllocator<
        container::detail::roundUpQueueInlineCount(InElementCount) * sizeof(InT),
        static_cast<gp::UInt32>(alignof(InT) > 8u ? alignof(InT) : 8u)>>;

template <typename InT, typename InAllocator = gp::memory::DefaultAllocator>
class Deque;

template <typename InT>
using ScratchDeque = Deque<InT, gp::memory::ThreadScratchAllocator>;

template <typename InT>
using PolymorphicDeque = Deque<InT, gp::memory::PolymorphicAllocator>;

template <
    typename InT,
    gp::USize InCapacityBytes,
    gp::UInt32 InAlignment = static_cast<gp::UInt32>(alignof(InT) > 8u ? alignof(InT) : 8u),
    typename InFallbackAllocator = gp::memory::DefaultAllocator>
using InlineDeque = Deque<InT, gp::memory::InlineAllocator<InCapacityBytes, InAlignment, InFallbackAllocator>>;

/// @section List related forward declarations

template <typename InTag>
struct ListNodeHandle;

template <typename InT>
struct DoubleLinkedListNodeTag;

template <typename InT>
struct LinkedListNodeTag;

template <typename InT>
using DoubleLinkedListNodeHandle = ListNodeHandle<DoubleLinkedListNodeTag<InT>>;

template <typename InT>
using LinkedListNodeHandle = ListNodeHandle<LinkedListNodeTag<InT>>;

template <typename InT, typename InAllocator = gp::memory::DefaultAllocator>
class DoubleLinkedList;

template <typename InT>
using ScratchDoubleLinkedList = DoubleLinkedList<InT, gp::memory::ThreadScratchAllocator>;

template <typename InT>
using PolymorphicDoubleLinkedList = DoubleLinkedList<InT, gp::memory::PolymorphicAllocator>;

template <
    typename InT,
    gp::USize InCapacityBytes,
    gp::UInt32 InAlignment = static_cast<gp::UInt32>(alignof(InT) > 8u ? alignof(InT) : 8u),
    typename InFallbackAllocator = gp::memory::DefaultAllocator>
using InlineDoubleLinkedList =
    DoubleLinkedList<InT, gp::memory::InlineAllocator<InCapacityBytes, InAlignment, InFallbackAllocator>>;

template <typename InT, typename InAllocator = gp::memory::DefaultAllocator>
class LinkedList;

template <typename InT>
using ScratchLinkedList = LinkedList<InT, gp::memory::ThreadScratchAllocator>;

template <typename InT>
using PolymorphicLinkedList = LinkedList<InT, gp::memory::PolymorphicAllocator>;

template <
    typename InT,
    gp::USize InCapacityBytes,
    gp::UInt32 InAlignment = static_cast<gp::UInt32>(alignof(InT) > 8u ? alignof(InT) : 8u),
    typename InFallbackAllocator = gp::memory::DefaultAllocator>
using InlineLinkedList =
    LinkedList<InT, gp::memory::InlineAllocator<InCapacityBytes, InAlignment, InFallbackAllocator>>;

/// @section Handle & SlotMap related forward declarations

template <typename InTag>
struct Handle;

template <typename InValueType, typename InTag = InValueType, typename InAllocator = gp::memory::DefaultAllocator>
class SlotMap;

template <typename InValueType, typename InTag = InValueType>
using ScratchSlotMap = SlotMap<InValueType, InTag, gp::memory::ThreadScratchAllocator>;

template <typename InValueType, typename InTag = InValueType>
using PolymorphicSlotMap = SlotMap<InValueType, InTag, gp::memory::PolymorphicAllocator>;

}   // namespace gp
