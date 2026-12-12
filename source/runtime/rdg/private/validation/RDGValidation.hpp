// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "core/RDGEnums.hpp"
#include "CoreMinimal.hpp"   // IWYU pragma: keep
#include "RDGBase.hpp"
#include "RDGForward.hpp"

namespace gp::rdg
{

/// @brief Checks whether `pass` declared at least one setup edge on a resource.
/// @details Scans the pass's frozen `reads` and `writes` slices. Render-target, resolve, and depth-stencil bindings
///          are edges too, so attachments count as declared. Views are checked through their parent resource.
/// @param[in] pass Pass whose setup declarations are searched.
/// @param[in] resourceKind Category of the resource.
/// @param[in] resourceIndex Frame-local node index of the resource (`RDGHandle::getIndex()`).
/// @return True if any read or write edge of `pass` addresses the resource.
[[nodiscard]] GP_RDG_API bool
    isResourceDeclaredByPass(const RDGPassNode& pass, RDGResourceKind resourceKind, gp::UInt32 resourceIndex) noexcept;

/// @brief Asserts that the executing pass declared the resource it is about to resolve.
/// @details The execute-phase half of RDG's access contract: a pass may only touch what its setup declared, because
///          every barrier, lifetime, and culling decision was derived from those declarations. Reaching an undeclared
///          resource would read memory in an unknown state, so this fails a `GP_CHECKF` naming the pass and the
///          resource instead of letting the GPU read garbage.
/// @note Resource names are only looked up on failure, so the passing path costs one linear edge scan.
/// @param[in] builder Builder owning the resource node tables (for the failure message).
/// @param[in] pass Executing pass.
/// @param[in] resourceKind Category of the resource.
/// @param[in] resourceIndex Frame-local node index of the resource.
/// @return True if `pass` declared the resource; false after reporting the check failure.
[[nodiscard]] GP_RDG_API bool checkResourceDeclaredByPass(
    const RDGBuilder& builder, const RDGPassNode& pass, RDGResourceKind resourceKind, gp::UInt32 resourceIndex
) noexcept;

}   // namespace gp::rdg
