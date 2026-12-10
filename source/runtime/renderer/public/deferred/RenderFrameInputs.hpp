// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "../scene/RenderView.hpp"
#include "builder/RDGBlackboard.hpp"
#include "CoreMinimal.hpp"

namespace gp::renderer
{

class GpuResourceManager;
class RenderScene;

/// @brief Point lights the deferred renderer shades per frame (`GP_MAX_SCENE_LIGHTS` in `DeferredCommon.hlsli`); the
///        scene's other point lights are ignored.
/// @details The lights ride in the passes' `$Globals`, so the cap keeps the uniform block small and needs no upload.
inline constexpr gp::UInt32 kMaxSceneLights = 32u;

/// @brief What a host hands the renderer each frame (ADR-0064 R2): the persistent scene, the resources it references,
///        and one camera.
/// @details Published on the frame blackboard by a host pass callback registered *before* the scene renderer. Absent
///          (or with a null `scene` / `resources`), the renderer still declares its passes but shades nothing, so the
///          graph shape stays testable headless. The renderer reads the scene's first directional light as the sun.
/// @note `scene` and `resources` must stay alive and unchanged until the frame has been built; the GPU copies of
///       their data outlive it.
struct RenderFrameInputs
{
    GP_RDG_BLACKBOARD_STRUCT(RenderFrameInputs);

    /// @brief Instances and lights to draw.
    const RenderScene* scene{ nullptr };

    /// @brief Meshes, materials and textures the scene's instances reference.
    const GpuResourceManager* resources{ nullptr };

    /// @brief Camera and per-frame view settings.
    RenderView view{};
};

}   // namespace gp::renderer
