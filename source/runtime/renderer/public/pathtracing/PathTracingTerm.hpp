// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"

namespace gp::renderer
{

/// @brief Part of the light the path tracer outputs, to score one real-time lighting term against its own reference.
/// @note Must match the `kLivePtTerm*` constants of `DeferredPathTrace.hlsl`.
enum class PathTracingTerm : UInt32
{
    All = 0u,                //<! The complete image.
    Direct = 1u,             //<! Emission and light that reached the first surface straight from the lights.
    IndirectDiffuse = 2u,    //<! Sky and bounced light, reflected by the first surface's diffuse and sheen lobes.
    IndirectSpecular = 3u,   //<! Sky and bounced light, reflected by the first surface's specular and coat lobes.
    DirectUnshadowed = 4u    //<! `Direct` without occlusion: `Direct / DirectUnshadowed` isolates the shadows.
};

/// @brief Number of `PathTracingTerm` values.
inline constexpr UInt32 kPathTracingTermCount = 5u;

}   // namespace gp::renderer
