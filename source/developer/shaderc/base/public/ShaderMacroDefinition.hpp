// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"      // IWYU pragma: keep
#include "containers/strings/String.hpp"     // IWYU pragma: keep
#include "containers/views/StringView.hpp"   // IWYU pragma: keep
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "ShaderC.hpp"
#include "ShaderCForward.hpp"   // IWYU pragma: keep

namespace gp::hashing
{
class Sha256;
}   // namespace gp::hashing

namespace gp::shaderc
{

/// @brief Single preprocessor macro name/value pair supplied to a shader compilation request.
/// @details Empty `value` represents a valueless `#define NAME` (or explicit `"1"` when defined as a boolean switch).
struct GP_SHADERC_API ShaderMacroDefinition
{
    /// @brief Preprocessor identifier name (e.g., `"USE_NORMAL_MAP"`).
    gp::String name{};

    /// @brief Optional macro replacement text (e.g., `"1"` or `"4"`).
    gp::String value{};

    /// @brief Constructs an empty macro definition.
    ShaderMacroDefinition() noexcept = default;

    /// @brief Constructs a macro definition with explicit name and optional value.
    /// @param[in] inName Preprocessor macro identifier.
    /// @param[in] inValue Optional macro value string.
    ShaderMacroDefinition(gp::StringView inName, gp::StringView inValue = gp::StringView{}) noexcept;

    /// @brief Formats this macro as `"NAME=VALUE"` (or `"NAME"` when `value` is empty) for CLI/diagnostic output.
    /// @return Formatted define string.
    [[nodiscard]] gp::String formatAsDefineString() const noexcept;

    /// @brief Compares two macro definitions for exact name and value equality.
    /// @param[in] rhs Macro definition to compare against.
    /// @return True when both `name` and `value` match.
    [[nodiscard]] bool operator==(const ShaderMacroDefinition& rhs) const noexcept;
};

/// @brief Ordered, deduplicated collection of preprocessor macros for deterministic shader cache keying.
/// @details Insertion order is not significant for cache keys: `sortAndDeduplicate()` canonicalizes the set by
///          lexicographic macro name (last-write-wins for duplicate names), guaranteeing that two requests with the
///          same logical defines always hash to the exact same `ShaderCacheKey`.
class GP_SHADERC_API ShaderMacroSet
{
public:
    /// @brief Constructs an empty macro set.
    ShaderMacroSet() noexcept = default;

    /// @brief Defines or overwrites a macro with a string value.
    /// @details If `name` already exists, its value is updated in place (last-write-wins). Empty names are ignored.
    /// @param[in] name Preprocessor identifier name.
    /// @param[in] value Macro replacement text (defaults to `"1"`).
    void define(gp::StringView name, gp::StringView value = gp::StringView("1")) noexcept;

    /// @brief Defines or overwrites a macro with a signed 32-bit integer value formatted as base-10 ASCII.
    /// @param[in] name Preprocessor identifier name.
    /// @param[in] value Integer value to format and bind.
    void defineInt(gp::StringView name, gp::Int32 value) noexcept;

    /// @brief Defines or overwrites a macro with a boolean value (`"1"` for true, `"0"` for false).
    /// @param[in] name Preprocessor identifier name.
    /// @param[in] value Boolean state.
    void defineBool(gp::StringView name, bool value) noexcept;

    /// @brief Removes a macro definition by name if present.
    /// @param[in] name Preprocessor identifier name to remove.
    /// @return True if an existing definition was removed; false if not found.
    bool undefine(gp::StringView name) noexcept;

    /// @brief Checks whether a macro with `name` is present in the set.
    /// @param[in] name Preprocessor identifier name to query.
    /// @return True if defined; false otherwise.
    [[nodiscard]] bool contains(gp::StringView name) const noexcept;

    /// @brief Looks up the replacement value for `name`.
    /// @param[in] name Preprocessor identifier name to query.
    /// @param[out] outValue Receives a view of the macro value on success.
    /// @return True if `name` was found; false otherwise.
    [[nodiscard]] bool findValue(gp::StringView name, gp::StringView& outValue) const noexcept;

    /// @brief Sorts all macros lexicographically by name and removes any duplicates (keeping the last entry).
    /// @details Called automatically before cache-key hashing and recommended before dispatching to backends.
    void sortAndDeduplicate() noexcept;

    /// @brief Streams a canonical, order-independent representation of this macro set into `hasher`.
    /// @note Does not mutate the set; computes a canonical sorted view if the set is not yet sorted.
    /// @param[in,out] hasher Active SHA-256 streaming hasher.
    void hashInto(gp::hashing::Sha256& hasher) const noexcept;

    /// @brief Removes all macro definitions from the set.
    void clear() noexcept;

    /// @brief Reports whether the set contains zero macro definitions.
    /// @return True when empty.
    [[nodiscard]] bool isEmpty() const noexcept
    {
        return m_macros.isEmpty();
    }

    /// @brief Returns the number of macro definitions stored in the set.
    /// @return Macro count.
    [[nodiscard]] gp::USize getCount() const noexcept
    {
        return m_macros.size();
    }

    /// @brief Returns a read-only contiguous view over all stored macro definitions.
    /// @return View of `ShaderMacroDefinition` entries.
    [[nodiscard]] gp::ConstVectorView<ShaderMacroDefinition> getMacros() const noexcept
    {
        return gp::ConstVectorView<ShaderMacroDefinition>(m_macros);
    }

    /// @brief Compares two macro sets for logical equality regardless of insertion order.
    /// @param[in] rhs Macro set to compare against.
    /// @return True when both sets define the exact same `(name, value)` pairs.
    [[nodiscard]] bool operator==(const ShaderMacroSet& rhs) const noexcept;

private:
    /// @brief Stored macro definitions.
    gp::Vector<ShaderMacroDefinition> m_macros{};

    /// @brief Tracks whether `m_macros` is currently sorted by `name` with no duplicates.
    bool m_isSorted{ true };
};

}   // namespace gp::shaderc
