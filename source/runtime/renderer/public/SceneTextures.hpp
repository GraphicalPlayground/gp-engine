// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"   // IWYU pragma: keep
#include "RDGBlackboard.hpp"
#include "RDGHandle.hpp"

namespace gp::renderer
{

/// @brief Color target a host wants the scene rendered into instead of the swapchain backbuffer.
/// @details Published on the frame blackboard by a pass callback registered *before* the scene renderer, e.g. an editor
///          importing the texture its Viewport panel samples. Absent (or invalid), the renderer targets the backbuffer.
struct SceneViewOutput
{
    GP_RDG_BLACKBOARD_STRUCT(SceneViewOutput);

    /// @brief Render-targetable color texture of the active graph.
    gp::rdg::RDGTextureHandle colorTarget{};
};

/// @brief Scene textures a scene renderer publishes for the passes composited after it (forward, gizmos, overlays).
/// @details Handles only: consumers declare their own accesses, so RDG still orders the passes and places the barriers.
struct SceneTextures
{
    GP_RDG_BLACKBOARD_STRUCT(SceneTextures);

    /// @brief Scene depth (`D32_Float`, render resolution), complete after the depth pre-pass.
    gp::rdg::RDGTextureHandle sceneDepth{};

    /// @brief Final LDR color the renderer wrote: `SceneViewOutput::colorTarget`, the backbuffer, or a transient target
    ///        when headless.
    gp::rdg::RDGTextureHandle sceneColor{};
};

}   // namespace gp::renderer
