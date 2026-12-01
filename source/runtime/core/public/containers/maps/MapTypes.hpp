// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include <compare>   // IWYU pragma: keep

namespace gp
{

/// @brief Sentinel index representing an invalid or unoccupied map slot.
inline constexpr gp::UInt32 kInvalidMapSlotIndex = 0xFFFFFFFFu;

/// @brief Strongly-typed stable slot handle returned by `gp::SparseMap` and `gp::SparseMultiMap`.
/// @details Identifies an element's physical slot inside a sparse map's slot array. Remains valid across
///          insertions, rehashes, and erasures of *other* elements until the referenced entry is removed or the
///          caller explicitly invokes `compact()` / `compactStable()`.
struct MapSlotId
{
public:
    gp::UInt32 index{ kInvalidMapSlotIndex };

public:
    /// @brief Constructs an invalid slot handle.
    [[nodiscard]] constexpr MapSlotId() noexcept = default;

    /// @brief Constructs a slot handle for physical slot @p inIndex.
    /// @param[in] inIndex Zero-based sparse slot index, or `kInvalidMapSlotIndex`.
    [[nodiscard]] constexpr explicit MapSlotId(const gp::UInt32 inIndex) noexcept
        : index(inIndex)
    {}

    /// @brief Returns the canonical invalid `MapSlotId`.
    /// @return Invalid slot handle (`index == kInvalidMapSlotIndex`).
    [[nodiscard]] static constexpr MapSlotId invalid() noexcept
    {
        return MapSlotId(kInvalidMapSlotIndex);
    }

    /// @brief Checks whether this handle references a valid slot index.
    /// @return True if `index != kInvalidMapSlotIndex`, false otherwise.
    [[nodiscard]] constexpr bool isValid() const noexcept
    {
        return index != kInvalidMapSlotIndex;
    }

    /// @brief Contextual boolean conversion matching `isValid()`.
    /// @return True if valid, false otherwise.
    [[nodiscard]] constexpr explicit operator bool() const noexcept
    {
        return isValid();
    }

    /// @brief Three-way comparison ordered by underlying slot index.
    /// @param[in] other Right-hand slot handle.
    /// @return Ordering result.
    [[nodiscard]] constexpr auto operator<=>(const MapSlotId& other) const noexcept = default;
};

}   // namespace gp
