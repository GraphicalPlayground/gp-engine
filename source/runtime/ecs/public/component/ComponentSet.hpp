// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/sets/BitSet.hpp"
#include "EcsTypes.hpp"

namespace gp::ecs
{

/// @brief Archetype signature: one bit per `ComponentId`, 256 bits (four 64-bit words, half a cache line).
/// @details `gp::BitSet` already provides everything a signature needs, branch-free over whole words:
///          - `set(id)` / `clearBit(id)` / `test(id)` to build and probe a signature,
///          - `containsAll(with)` and `!intersects(without)` for query matching,
///          - `operator==` and `hashAppend` to key the archetype table.
using ComponentSet = gp::BitSet<kMaxComponents>;

}   // namespace gp::ecs
