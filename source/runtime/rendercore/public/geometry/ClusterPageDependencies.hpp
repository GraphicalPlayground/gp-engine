// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include <cstddef>
#include <type_traits>

namespace gp::rendercore
{

/// @brief One page's slice of the cooked page dependency list in `asset::ChunkType::ClusterPages` (8 bytes).
/// @details The list is a flat `UInt32[]` of logical page indices. Each page owns
///          `[firstDependency, firstDependency + parentCount + partCount)`, split in two runs:
///          1. **Parent pages** (`parentCount` entries): pages holding the parent clusters generated from any group
///             stored in this page. A streaming page is installed only once all of them are resident, and none of
///             them may be evicted while this page is resident. The cooker packs coarse groups first, so every parent
///             page index is strictly lower than the page's own index: the relation is acyclic by construction.
///          2. **Part pages** (`partCount` entries): the other pages holding parts of a group stored in this page (a
///             group may be split across pages). They do not gate installation (the relation is symmetric and would
///             deadlock); they gate the group *loaded* bit instead, so a partially resident group never draws.
///          Both runs are sorted, unique, and never contain the page itself.
struct ClusterPageDependencyRange
{
public:
    UInt32 firstDependency{ 0u };   ///< Index of this page's first entry in the flat dependency page list.
    UInt16 parentCount{ 0u };       ///< Number of parent pages (first run).
    UInt16 partCount{ 0u };         ///< Number of sibling part pages (second run, after the parents).
};

static_assert(sizeof(ClusterPageDependencyRange) == 8u);
static_assert(std::is_trivially_copyable_v<ClusterPageDependencyRange>);
static_assert(offsetof(ClusterPageDependencyRange, parentCount) == 4u);
static_assert(offsetof(ClusterPageDependencyRange, partCount) == 6u);

}   // namespace gp::rendercore
