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
#include "ShaderCEnums.hpp"
#include "ShaderCForward.hpp"   // IWYU pragma: keep

namespace gp::shaderc
{

/// @brief Single axis of variation in a shader's permutation space (boolean, contiguous integer range, or sparse set).
/// @details Modeled after AAA declarative permutation domains (Glacier / Unreal Engine) so each dimension maps
///          bijectively between a dense zero-based slot index `[0, getValueCount())` and a concrete integer macro
///          value.
class GP_SHADERC_API ShaderPermutationDimension
{
public:
    /// @brief Constructs an invalid empty dimension.
    ShaderPermutationDimension() noexcept = default;

    /// @brief Creates a boolean permutation dimension (`0` or `1`, `2` states).
    /// @param[in] macroName Preprocessor macro name defined for this dimension.
    /// @return Configured boolean dimension.
    [[nodiscard]] static ShaderPermutationDimension makeBoolean(gp::StringView macroName) noexcept;

    /// @brief Creates a contiguous inclusive integer range dimension `[minValue, maxValue]`.
    /// @param[in] macroName Preprocessor macro name defined for this dimension.
    /// @param[in] minValue Minimum inclusive integer value.
    /// @param[in] maxValue Maximum inclusive integer value (must be `>= minValue`).
    /// @return Configured integer-range dimension, or an invalid dimension if `maxValue < minValue` or `macroName` is
    ///         empty.
    [[nodiscard]] static ShaderPermutationDimension
        makeIntegerRange(gp::StringView macroName, gp::Int32 minValue, gp::Int32 maxValue) noexcept;

    /// @brief Creates a sparse-value permutation dimension from an explicit list of integer values.
    /// @details Useful for non-contiguous hardware domains such as MSAA sample counts `{ 1, 2, 4, 8 }` or wave sizes
    ///          `{ 32, 64 }`.
    /// @param[in] macroName Preprocessor macro name defined for this dimension.
    /// @param[in] values Non-empty list of distinct integer values.
    /// @return Configured sparse dimension, or an invalid dimension if `values` is empty or contains duplicates.
    [[nodiscard]] static ShaderPermutationDimension
        makeSparseValues(gp::StringView macroName, gp::ConstVectorView<gp::Int32> values) noexcept;

    /// @brief Reports whether this dimension has a non-empty macro name and at least one valid state.
    /// @return True if valid.
    [[nodiscard]] bool isValid() const noexcept
    {
        return !m_macroName.isEmpty() && (m_valueCount > 0u);
    }

    /// @brief Returns the preprocessor macro name controlled by this dimension.
    /// @return Non-owning string view of the macro name.
    [[nodiscard]] gp::StringView getMacroName() const noexcept
    {
        return m_macroName.view();
    }

    /// @brief Returns the encoding kind of this dimension.
    /// @return `ShaderPermutationDimensionKind`.
    [[nodiscard]] ShaderPermutationDimensionKind getKind() const noexcept
    {
        return m_kind;
    }

    /// @brief Returns the total number of discrete values in this dimension.
    /// @return Value count (`0` when invalid).
    [[nodiscard]] gp::UInt32 getValueCount() const noexcept
    {
        return m_valueCount;
    }

    /// @brief Decodes a dense zero-based index `[0, getValueCount())` into its concrete integer value.
    /// @param[in] valueIndex Zero-based slot index.
    /// @param[out] outValue Receives the concrete integer value on success.
    /// @return True when `valueIndex < getValueCount()`; false otherwise.
    [[nodiscard]] bool decodeValue(gp::UInt32 valueIndex, gp::Int32& outValue) const noexcept;

    /// @brief Encodes a concrete integer value into its dense zero-based slot index.
    /// @param[in] value Concrete integer value to locate.
    /// @param[out] outValueIndex Receives the dense slot index on success.
    /// @return True if `value` belongs to this dimension's domain; false otherwise.
    [[nodiscard]] bool encodeValue(gp::Int32 value, gp::UInt32& outValueIndex) const noexcept;

    /// @brief Injects this dimension's macro for `valueIndex` into `outMacros`.
    /// @param[in] valueIndex Zero-based slot index.
    /// @param[in,out] outMacros Target macro set updated via `defineInt()`.
    /// @return True on success; false if `valueIndex` is out of range or dimension is invalid.
    [[nodiscard]] bool applyToMacroSet(gp::UInt32 valueIndex, ShaderMacroSet& outMacros) const noexcept;

private:
    gp::String m_macroName{};
    ShaderPermutationDimensionKind m_kind{ ShaderPermutationDimensionKind::Boolean };
    gp::Int32 m_minValue{ 0 };
    gp::UInt32 m_valueCount{ 0u };
    gp::Vector<gp::Int32> m_sparseValues{};
};

/// @brief Multi-dimensional Cartesian product of `ShaderPermutationDimension`s with mixed-radix packing and pruning.
/// @details Packs a vector of concrete dimension values into a single dense `UInt32` permutation ID using mixed-radix
///          arithmetic (`id = sum(slotIndex[i] * stride[i])`), checks for 32-bit overflow, and supports static
///          dead-variant pruning via `enumerateValidPermutations()`.
class GP_SHADERC_API ShaderPermutationSpace
{
public:
    /// @brief Constructs an empty permutation space (represents a single default permutation with ID `0`).
    ShaderPermutationSpace() noexcept = default;

    /// @brief Appends a validated dimension to the permutation space.
    /// @details Rejects invalid dimensions, duplicate macro names, or additions that would overflow a 32-bit total
    ///          permutation count.
    /// @param[in] dimension Dimension to append.
    /// @return True if added successfully; false on invalid input, duplicate name, or 32-bit overflow.
    [[nodiscard]] bool addDimension(ShaderPermutationDimension dimension) noexcept;

    /// @brief Removes all dimensions and resets the total permutation count back to `1`.
    void clear() noexcept;

    /// @brief Returns the number of registered dimensions.
    /// @return Dimension count.
    [[nodiscard]] gp::USize getDimensionCount() const noexcept
    {
        return m_dimensions.size();
    }

    /// @brief Returns the total number of raw combinations across all dimensions (`1` when zero dimensions exist).
    /// @return Total permutation count.
    [[nodiscard]] gp::UInt32 getTotalPermutationCount() const noexcept
    {
        return m_totalCount;
    }

    /// @brief Returns a read-only view of all registered dimensions in insertion order.
    /// @return View of `ShaderPermutationDimension` entries.
    [[nodiscard]] gp::ConstVectorView<ShaderPermutationDimension> getDimensions() const noexcept
    {
        return gp::ConstVectorView<ShaderPermutationDimension>(m_dimensions);
    }

    /// @brief Packs concrete per-dimension integer values into a dense `UInt32` permutation ID.
    /// @param[in] values Concrete integer values, one per dimension (length must equal `getDimensionCount()`).
    /// @param[out] outPermutationId Receives the packed permutation ID on success.
    /// @return True if all values are within their respective dimension domains; false otherwise.
    [[nodiscard]] bool encode(gp::ConstVectorView<gp::Int32> values, gp::UInt32& outPermutationId) const noexcept;

    /// @brief Unpacks a dense `UInt32` permutation ID into its per-dimension concrete integer values.
    /// @param[in] permutationId Packed permutation ID in `[0, getTotalPermutationCount())`.
    /// @param[out] outValues Resized and populated with one concrete integer value per dimension.
    /// @return True if `permutationId` is within range; false otherwise.
    [[nodiscard]] bool decode(gp::UInt32 permutationId, gp::Vector<gp::Int32>& outValues) const noexcept;

    /// @brief Applies all dimension macros for `permutationId` into `outMacros`.
    /// @param[in] permutationId Packed permutation ID in `[0, getTotalPermutationCount())`.
    /// @param[in,out] outMacros Destination macro set.
    /// @return True on success; false if `permutationId` is out of range.
    [[nodiscard]] bool applyToMacroSet(gp::UInt32 permutationId, ShaderMacroSet& outMacros) const noexcept;

    /// @brief Enumerates all permutation IDs that satisfy a static pruning predicate (`shouldCompilePermutation`).
    /// @tparam InPredicateType Callable invoked as `bool(gp::UInt32 permutationId, gp::ConstVectorView<gp::Int32>
    /// values)`.
    /// @param[in] shouldCompilePredicate Predicate returning true for live permutations and false for pruned dead ones.
    /// @param[out] outValidIds Cleared and populated with surviving permutation IDs in ascending order.
    template <typename InPredicateType>
    void enumerateValidPermutations(
        const InPredicateType& shouldCompilePredicate, gp::Vector<gp::UInt32>& outValidIds
    ) const noexcept
    {
        outValidIds.clear();
        gp::Vector<gp::Int32> decodedValues{};
        decodedValues.reserve(m_dimensions.size());

        for (gp::UInt32 id = 0u; id < m_totalCount; ++id)
        {
            if (decode(id, decodedValues))
            {
                const gp::ConstVectorView<gp::Int32> valuesView(decodedValues);
                if (shouldCompilePredicate(id, valuesView))
                {
                    outValidIds.pushBack(id);
                }
            }
        }
    }

private:
    gp::Vector<ShaderPermutationDimension> m_dimensions{};
    gp::UInt32 m_totalCount{ 1u };
};

}   // namespace gp::shaderc
