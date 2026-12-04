// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "hashing/HashOf.hpp"
#include <compare>   // IWYU pragma: keep

namespace gp
{

/// @brief Sentinel index representing an invalid or unoccupied set slot.
inline constexpr gp::UInt32 kInvalidSetSlotIndex = 0xFFFFFFFFu;

/// @brief Strongly-typed stable slot handle returned by `gp::SparseSet` and `gp::SparseMultiSet`.
/// @details Identifies an element's physical slot inside a sparse set's slot array. Remains valid across
///          insertions, rehashes, and erasures of other elements until the referenced entry is removed or the
///          caller explicitly invokes `compact()` or `compactStable()`.
struct SetSlotId
{
public:
    /// @brief Zero-based physical slot index, or `kInvalidSetSlotIndex` when invalid.
    gp::UInt32 index{ kInvalidSetSlotIndex };

public:
    /// @brief Constructs an invalid slot handle.
    [[nodiscard]] constexpr SetSlotId() noexcept = default;

    /// @brief Constructs a slot handle for physical slot @p inIndex.
    /// @param[in] inIndex Zero-based sparse slot index, or `kInvalidSetSlotIndex`.
    [[nodiscard]] constexpr explicit SetSlotId(const gp::UInt32 inIndex) noexcept
        : index(inIndex)
    {}

    /// @brief Returns the canonical invalid `SetSlotId`.
    /// @return Invalid slot handle (`index == kInvalidSetSlotIndex`).
    [[nodiscard]] static constexpr SetSlotId invalid() noexcept
    {
        return SetSlotId(kInvalidSetSlotIndex);
    }

    /// @brief Checks whether this handle references a valid slot index.
    /// @return True if `index != kInvalidSetSlotIndex`, false otherwise.
    [[nodiscard]] constexpr bool isValid() const noexcept
    {
        return index != kInvalidSetSlotIndex;
    }

    /// @brief Contextual boolean conversion matching `isValid()`.
    /// @return True if valid, false otherwise.
    [[nodiscard]] constexpr explicit operator bool() const noexcept
    {
        return isValid();
    }

    /// @brief Computes a 64-bit hash digest of this slot handle for associative container lookup.
    /// @return 64-bit hash of `index`.
    [[nodiscard]] constexpr gp::UInt64 hash() const noexcept
    {
        return gp::hashing::hashOf(index);
    }

    /// @brief Three-way comparison ordered by underlying slot index.
    /// @param[in] other Right-hand slot handle.
    /// @return Ordering result.
    [[nodiscard]] constexpr auto operator<=>(const SetSlotId& other) const noexcept = default;
};

}   // namespace gp
