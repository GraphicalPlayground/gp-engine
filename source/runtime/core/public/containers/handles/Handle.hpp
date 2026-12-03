// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "concepts/Memory.hpp"
#include "containers/ContainerForward.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "hashing/HashMix.hpp"
#include <compare>

namespace gp
{

/// @brief Sentinel slot index denoting an invalid or null generational `Handle`.
inline constexpr gp::UInt32 kInvalidHandleIndex = 0xFFFFFFFFu;

/// @brief Maximum addressable slot capacity for a 32-bit generational `Handle` index.
inline constexpr gp::UInt32 kMaxHandleSlotCapacity = kInvalidHandleIndex;

/// @brief Compact 8-byte strongly typed generational handle for persistent registries and `SlotMap` containers.
/// @details Packs a 32-bit slot index and a 32-bit generation counter into 8 bytes (`alignof == 4`). Phantom tag
///          `InTag` prevents accidentally mixing handles from unrelated registries (e.g., shader vs. pipeline handles)
///          at compile time with zero runtime overhead. Because `Handle` is trivially copyable and standard layout, it
///          safely crosses module and DLL hot-reload boundaries without owning raw pointers.
/// @tparam InTag Empty tag type uniquely identifying the handle domain.
template <typename InTag>
struct Handle
{
    /// @brief Phantom domain tag distinguishing this handle type from other handle specializations.
    using TagType = InTag;

    /// @brief Sentinel index representing an invalid or default-initialized handle.
    static constexpr gp::UInt32 kInvalidIndex = kInvalidHandleIndex;

    /// @brief Zero-based slot index in the owning table or `SlotMap`, or `kInvalidIndex` when invalid.
    gp::UInt32 index{ kInvalidIndex };

    /// @brief Non-zero generation counter matching the slot at allocation time (`0` when invalid).
    gp::UInt32 generation{ 0u };

public:
    /// @brief Returns the canonical invalid handle for this tag type.
    /// @return Default-constructed invalid `Handle`.
    [[nodiscard]] static constexpr Handle invalid() noexcept
    {
        return Handle{};
    }

    /// @brief Reconstructs a `Handle` from a 64-bit packed integer previously produced by `pack()`.
    /// @param[in] packed Packed 64-bit representation (`(generation << 32) | index`).
    /// @return Unpacked `Handle` value.
    [[nodiscard]] static constexpr Handle unpack(const gp::UInt64 packed) noexcept
    {
        return Handle{ static_cast<gp::UInt32>(packed & 0xFFFFFFFFULL), static_cast<gp::UInt32>(packed >> 32u) };
    }

    /// @brief Checks whether this handle carries a non-sentinel index and a non-zero generation.
    /// @note Structural validity does not guarantee the referenced entry is still alive; validate against the owning
    ///       `SlotMap::isValid()` before dereferencing.
    /// @return True if `index != kInvalidIndex && generation != 0u`, false otherwise.
    [[nodiscard]] constexpr bool isValid() const noexcept
    {
        return index != kInvalidIndex && generation != 0u;
    }

    /// @brief Explicit boolean conversion testing structural handle validity.
    /// @return True if `isValid()` is true, false otherwise.
    [[nodiscard]] constexpr explicit operator bool() const noexcept
    {
        return isValid();
    }

    /// @brief Resets this handle to the canonical invalid state.
    constexpr void invalidate() noexcept
    {
        index = kInvalidIndex;
        generation = 0u;
    }

    /// @brief Packs `(index, generation)` into a single 64-bit unsigned integer for serialization or hashing.
    /// @return Packed 64-bit integer with `index` in the low 32 bits and `generation` in the high 32 bits.
    [[nodiscard]] constexpr gp::UInt64 pack() const noexcept
    {
        return (static_cast<gp::UInt64>(generation) << 32u) | static_cast<gp::UInt64>(index);
    }

    /// @brief Computes an avalanche-mixed 64-bit hash over `(index, generation)`.
    /// @return 64-bit hash suitable for `gp::Map`, `gp::Set`, and `gp::hashing::hashOf()`.
    [[nodiscard]] constexpr gp::UInt64 hash() const noexcept
    {
        return gp::hashing::avalancheMix64(pack());
    }

    /// @brief Streams `index` and `generation` into any `gp::hashing` streaming accumulator.
    /// @tparam InHasher Concrete streaming hasher type.
    /// @param[in,out] hasher Target accumulator.
    template <typename InHasher>
    constexpr void hashAppend(InHasher& hasher) const noexcept
    {
        hasher.append(index);
        hasher.append(generation);
    }

    /// @brief Compares two handles for exact index and generation equality.
    /// @param[in] rhs Right-hand handle to compare against.
    /// @return True if both `index` and `generation` match, false otherwise.
    [[nodiscard]] constexpr bool operator==(const Handle& rhs) const noexcept = default;

    /// @brief Three-way comparison ordering handles lexicographically by `index`, then `generation`.
    /// @param[in] rhs Right-hand handle to compare against.
    /// @return `std::strong_ordering` comparison result.
    [[nodiscard]] constexpr std::strong_ordering operator<=>(const Handle& rhs) const noexcept = default;
};

namespace detail
{

struct HandleLayoutCheckTag
{};

}   // namespace detail

static_assert(sizeof(Handle<detail::HandleLayoutCheckTag>) == 8u, "gp::Handle must be exactly 8 bytes.");
static_assert(alignof(Handle<detail::HandleLayoutCheckTag>) == 4u, "gp::Handle must be 4-byte aligned.");
static_assert(
    gp::concepts::IsTriviallyCopyable<Handle<detail::HandleLayoutCheckTag>>, "gp::Handle must be trivially copyable."
);
static_assert(
    gp::concepts::IsStandardLayout<Handle<detail::HandleLayoutCheckTag>>, "gp::Handle must have standard layout."
);
static_assert(
    gp::concepts::IsRelocatable<Handle<detail::HandleLayoutCheckTag>>, "gp::Handle must be bitwise relocatable."
);

}   // namespace gp
