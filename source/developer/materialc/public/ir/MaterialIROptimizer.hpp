// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "ir/MaterialIR.hpp"
#include "MaterialC.hpp"

namespace gp::materialc
{

/// @brief What one `optimizeIrFunction` call changed.
struct IrOptimizeStats
{
    UInt32 foldedCount{ 0u };       ///< Instructions replaced by a constant (every operand was constant).
    UInt32 simplifiedCount{ 0u };   ///< Instructions replaced by an operand (`x + 0`, `x * 1`, identity swizzle, ...).
    UInt32 mergedCount{ 0u };       ///< Instructions merged into an equal earlier one (common subexpressions).
    UInt32 removedCount{ 0u };      ///< Instructions no output reaches (dead code), after the steps above.
};

/// @brief Optimizes one function and puts it in canonical form.
/// @details Two linear passes:
///          1. **Value numbering**, in instruction order: remap operands, fold all-constant arithmetic through
///             `evaluateIrInstruction` (the same code as the derivative oracle), apply algebraic identities, sort
///             the operands of commutative operations by structural hash, then merge the instruction into an equal
///             earlier one (CSE).
///          2. **Canonical rebuild**: a post-order walk from the outputs, in output order, re-emits only reached
///             instructions. Dead code disappears, and the result no longer depends on the order the graph's nodes
///             were added in: the same material always gives the same instructions, the same HLSL bytes and the
///             same hash.
/// @param[in,out] inOutFunction Function to optimize in place.
/// @param[out] outStats Receives what changed.
GP_MATERIALC_API void optimizeIrFunction(IrFunction& inOutFunction, IrOptimizeStats& outStats) noexcept;

}   // namespace gp::materialc
