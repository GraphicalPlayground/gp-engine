// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/ContainerForward.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"

namespace gp::container
{

/// @brief Default ordering predicate of the sorted containers and algorithms: ascending, through `operator<`.
/// @tparam InT Compared type.
template <typename InT>
struct Less
{
    /// @brief Checks whether `lhs` is ordered before `rhs`.
    /// @param[in] lhs Left operand.
    /// @param[in] rhs Right operand.
    /// @return True if `lhs < rhs`.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr bool operator()(const InT& lhs, const InT& rhs) const noexcept
    {
        return lhs < rhs;
    }
};

}   // namespace gp::container
