// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "concepts/Concepts.hpp"
#include "containers/views/StringView.hpp"
#include "CoreMinimal.hpp"
#include "hashing/HashingConcepts.hpp"
#include "hashing/HashOf.hpp"
#include <type_traits>
#include <utility>

namespace gp::container
{

namespace detail
{

/// @brief Detects whether a key type is a character sequence (`BasicString`, `BasicStringView`, `BasicFixedString`).
/// @tparam InKeyType Candidate key type.
template <typename InKeyType>
concept IsStringKeyType = gp::hashing::concepts::IsCharacterSequence<std::remove_cvref_t<InKeyType>>;

/// @brief Matches any character sequence or C-string pointer sharing character type `InCharT`.
/// @tparam InQueryType Candidate lookup query type.
/// @tparam InCharT Expected character element type.
template <typename InQueryType, typename InCharT>
concept IsCompatibleStringQuery =
    (gp::hashing::concepts::IsCharacterSequence<std::remove_cvref_t<InQueryType>> &&
     gp::concepts::IsSameAs<typename std::remove_cvref_t<InQueryType>::ValueType, InCharT>) ||
    (gp::concepts::IsRawPointer<std::remove_cvref_t<InQueryType>> &&
     gp::concepts::IsSameAs<std::remove_cv_t<std::remove_pointer_t<std::remove_cvref_t<InQueryType>>>, InCharT>) ||
    (gp::concepts::IsArray<std::remove_cvref_t<InQueryType>> &&
     gp::concepts::IsSameAs<std::remove_cv_t<std::remove_extent_t<std::remove_cvref_t<InQueryType>>>, InCharT>);

/// @brief Converts a compatible string query (`BasicString`, `BasicStringView`, `BasicFixedString`, or `const CharT*`)
///        into a zero-allocation `BasicStringView<InCharT>`.
/// @tparam InCharT Target character type.
/// @tparam InQueryType Source query type.
/// @param[in] value Input string-like query.
/// @return Non-owning string view spanning @p value.
template <gp::concepts::IsCharacter InCharT, typename InQueryType>
[[nodiscard]] GP_FORCEINLINE_HINT constexpr BasicStringView<InCharT>
    toComparableStringView(const InQueryType& value) noexcept
{
    using DecayedQuery = std::remove_cvref_t<InQueryType>;
    if constexpr (gp::hashing::concepts::IsCharacterSequence<DecayedQuery>)
    {
        return BasicStringView<InCharT>(value.data(), value.size());
    }
    else
    {
        return BasicStringView<InCharT>(value);
    }
}

/// @brief Concept satisfied by hashers or equality comparators that opt into transparent heterogeneous lookup.
/// @details Recognizes both engine-style `IsTransparent` and standard-style `is_transparent` marker typedefs.
/// @tparam InFunctor Hasher or equality predicate type.
template <typename InFunctor>
concept IsTransparentFunctor = requires { typename std::remove_cvref_t<InFunctor>::IsTransparent; } ||
                               requires { typename std::remove_cvref_t<InFunctor>::is_transparent; };

/// @brief Concept satisfied by types that can be exchanged via move construction and move assignment.
/// @tparam InT Candidate type.
template <typename InT>
concept IsMoveSwappable = gp::concepts::IsMoveConstructible<InT> && gp::concepts::IsMoveAssignable<InT>;

/// @brief Exchanges two values using move semantics without pulling in `<algorithm>` or `std::swap`.
/// @tparam InT Movable value type.
/// @param[in,out] lhs First value.
/// @param[in,out] rhs Second value.
template <IsMoveSwappable InT>
GP_FORCEINLINE_HINT constexpr void swapValues(InT& lhs, InT& rhs) noexcept
{
    InT temp(std::move(lhs));
    lhs = std::move(rhs);
    rhs = std::move(temp);
}

/// @brief Concept verifying that `InTarget&` can be assigned from `InSource`.
/// @tparam InTarget Destination value type.
/// @tparam InSource Source expression type.
template <typename InTarget, typename InSource>
concept IsAssignableValue = requires(InTarget& dst, InSource&& src) { dst = std::forward<InSource>(src); };

}   // namespace detail

/// @brief Default 64-bit engine hasher for associative containers backed by `gp::hashing::hashOf`.
/// @details Delegates all hashing through `gp::hashing::hashOf()` so integers, enums, pointers, `gp::Name`,
///          `gp::NameHash`, `gp::Pair`, and custom `HashTraits<T>` types work automatically with strong bit avalanche.
/// @tparam InKeyType Map or set key type.
template <typename InKeyType>
struct DefaultHash
{
    /// @brief Computes a 64-bit hash digest for @p key.
    /// @param[in] key Key value to hash.
    /// @return 64-bit hash value.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr gp::UInt64 operator()(const InKeyType& key) const noexcept
    {
        return gp::hashing::hashOf(key);
    }
};

/// @brief Transparent `DefaultHash` specialization for engine string keys (`gp::String`, `gp::FixedString`, etc.).
/// @details Enables zero-allocation heterogeneous lookups using `gp::StringView`, `gp::FixedString`, or `const char*`
///          because `gp::hashing::hashOf` computes the identical FNV-1a 64-bit digest across all string forms.
/// @tparam InKeyType Character-sequence key type.
template <detail::IsStringKeyType InKeyType>
struct DefaultHash<InKeyType>
{
    using IsTransparent = void;
    using CharType = typename std::remove_cvref_t<InKeyType>::ValueType;

    /// @brief Computes a 64-bit FNV-1a hash for any compatible character sequence or C-string.
    /// @tparam InQueryType Compatible string query type.
    /// @param[in] key Input string or view.
    /// @return 64-bit hash value.
    template <typename InQueryType>
    requires detail::IsCompatibleStringQuery<InQueryType, CharType>
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr gp::UInt64 operator()(const InQueryType& key) const noexcept
    {
        const BasicStringView<CharType> view = detail::toComparableStringView<CharType>(key);
        return gp::hashing::hashOf(view);
    }
};

/// @brief Default equality comparator for associative containers.
/// @tparam InKeyType Map or set key type.
template <typename InKeyType>
struct DefaultEqual
{
    /// @brief Checks whether two keys compare equal via `operator==`.
    /// @param[in] lhs Left-hand key.
    /// @param[in] rhs Right-hand key.
    /// @return True if `lhs == rhs`.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr bool
        operator()(const InKeyType& lhs, const InKeyType& rhs) const noexcept
    {
        return lhs == rhs;
    }
};

/// @brief Transparent `DefaultEqual` specialization for engine string keys (`gp::String`, `gp::FixedString`, etc.).
/// @details Compares any pair of compatible string views, owning strings, or C-strings without heap allocations.
/// @tparam InKeyType Character-sequence key type.
template <detail::IsStringKeyType InKeyType>
struct DefaultEqual<InKeyType>
{
    using IsTransparent = void;
    using CharType = typename std::remove_cvref_t<InKeyType>::ValueType;

    /// @brief Compares two compatible string-like values for exact character equality.
    /// @tparam InLhs Left-hand string query type.
    /// @tparam InRhs Right-hand string query type.
    /// @param[in] lhs Left-hand string.
    /// @param[in] rhs Right-hand string.
    /// @return True if both sequences contain the same characters and length.
    template <typename InLhs, typename InRhs>
    requires(detail::IsCompatibleStringQuery<InLhs, CharType> && detail::IsCompatibleStringQuery<InRhs, CharType>)
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr bool operator()(const InLhs& lhs, const InRhs& rhs) const noexcept
    {
        return detail::toComparableStringView<CharType>(lhs) == detail::toComparableStringView<CharType>(rhs);
    }
};

/// @brief Concept checking that `InHash` can hash `const InKeyType&` into an integral digest.
/// @tparam InHash Candidate hasher functor.
/// @tparam InKeyType Map key type.
template <typename InHash, typename InKeyType>
concept IsMapHasher = requires(const InHash& hasher, const InKeyType& key) {
    {
        hasher(key)
    } -> gp::concepts::IsIntegral;
};

/// @brief Concept checking that `InEqual` can compare two `const InKeyType&` instances for boolean equality.
/// @tparam InEqual Candidate equality functor.
/// @tparam InKeyType Map key type.
template <typename InEqual, typename InKeyType>
concept IsMapKeyEqual = requires(const InEqual& equal, const InKeyType& lhs, const InKeyType& rhs) {
    {
        equal(lhs, rhs)
    } -> gp::concepts::IsConvertibleTo<bool>;
};

/// @brief Concept enabling zero-allocation heterogeneous lookup with query type `InQueryKey`.
/// @details Satisfied only when both `InHash` and `InEqual` declare `IsTransparent` (or `is_transparent`),
///          `InQueryKey` differs from `InKeyType`, and both functors accept `const InQueryKey&`.
/// @tparam InHash Map hasher type.
/// @tparam InEqual Map equality comparator type.
/// @tparam InKeyType Stored map key type.
/// @tparam InQueryKey External lookup key type.
template <typename InHash, typename InEqual, typename InKeyType, typename InQueryKey>
concept IsHeterogeneousMapLookup =
    detail::IsTransparentFunctor<InHash> && detail::IsTransparentFunctor<InEqual> &&
    !gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> &&
    requires(const InHash& hasher, const InEqual& equal, const InKeyType& storedKey, const InQueryKey& queryKey) {
        {
            hasher(queryKey)
        } -> gp::concepts::IsIntegral;
        {
            equal(storedKey, queryKey)
        } -> gp::concepts::IsConvertibleTo<bool>;
    };

}   // namespace gp::container
