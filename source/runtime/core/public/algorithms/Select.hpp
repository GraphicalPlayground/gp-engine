// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "platforms/base/Platform.hpp"
#include <type_traits>

namespace gp::algorithm
{

/// @brief Returns one of two values without branching.
/// @details For conditions that behave like a coin flip, where a conditional move beats a branch. A plain `?:` is not
///          enough: optimizers turn it back into a branch when they guess that the condition is predictable.
/// @tparam InT Value type, cheap to copy (typically a pointer or an index).
/// @param[in] condition Selects the returned value.
/// @param[in] whenTrue Value returned if `condition` is true.
/// @param[in] whenFalse Value returned if `condition` is false.
/// @return `condition ? whenTrue : whenFalse`.
template <typename InT>
[[nodiscard]] GP_FORCEINLINE_HINT constexpr InT
    select(const bool condition, const InT whenTrue, const InT whenFalse) noexcept
{
#if GP_COMPILER_CLANG
    // The builtin is not allowed in constant expressions.
    if (!std::is_constant_evaluated())
    {
        return __builtin_unpredictable(condition) ? whenTrue : whenFalse;
    }
#endif
    return condition ? whenTrue : whenFalse;
}

}   // namespace gp::algorithm
