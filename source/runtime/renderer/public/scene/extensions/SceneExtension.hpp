// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"                   // IWYU pragma: keep
#include "RDGForward.hpp"

namespace gp::renderer
{

class GpuResourceManager;
class GpuScene;
class RenderScene;
struct RenderView;

/// @brief A feature that keeps its own persistent scene state next to the GPU Scene and joins the frame at fixed
///        points.
/// @details A scene extension owns the state one feature derives from the scene (a ray tracing TLAS, the virtual
///          geometry page streaming bindings, later the dynamic GI scene). The renderer does not know what an extension
///          holds: it only calls the three hooks below, in this order, once per frame that shades a scene:
///
///          | Hook            | When                                                        | Typical work | |
///          :-------------- | :---------------------------------------------------------- |
///          :--------------------------- | | `onSceneUpdate` | After the GPU Scene mirrored the host scene, before
///          culling | CPU sync, BLAS/TLAS builds   | | `preRender`     | Right after `onSceneUpdate`, before the first
///          culling pass  | Import buffers, publish data | | `postRender`    | After the last pass of the frame was
///          added                  | Commit per-frame bookkeeping |
///
///          `release()` runs when the renderer drops its GPU objects (feature unregistered or hot reload): an extension
///          frees its GPU resources there and rebuilds them lazily on the next `onSceneUpdate`.
///
///          Every hook has an empty default body, so an extension overrides only what it needs. Extensions talk to the
///          passes through blackboard structs they publish in `preRender`, never through the renderer's members.
/// @note Render thread only. The renderer does not own extensions: it keeps a non-owning list
///       (`SceneExtensionRegistry`), so an extension must outlive its registration.
class ISceneExtension
{
public:
    /// @brief Virtual destructor.
    virtual ~ISceneExtension() noexcept = default;

    /// @brief Synchronizes the extension's persistent state with this frame's scene.
    /// @param[in] scene Host scene of the frame.
    /// @param[in] resources Meshes, materials and streaming managers the scene references.
    /// @param[in] gpuScene GPU Scene, already synchronized with `scene` for this frame.
    virtual void onSceneUpdate(
        [[maybe_unused]] const RenderScene& scene,
        [[maybe_unused]] const GpuResourceManager& resources,
        [[maybe_unused]] const GpuScene& gpuScene
    ) noexcept
    {}

    /// @brief Adds the extension's per-frame graph work before the renderer's passes.
    /// @param[in,out] builder Builder with an active graph; publish blackboard data here.
    /// @param[in] views Views the frame renders.
    virtual void preRender(
        [[maybe_unused]] gp::rdg::RDGBuilder& builder, [[maybe_unused]] gp::ConstVectorView<RenderView> views
    ) noexcept
    {}

    /// @brief Finishes the extension's per-frame work after every pass of the frame was added.
    /// @param[in,out] builder Builder with an active graph; the passes have updated the blackboard data.
    virtual void postRender([[maybe_unused]] gp::rdg::RDGBuilder& builder) noexcept
    {}

    /// @brief Releases the extension's GPU resources; the next `onSceneUpdate` recreates what it needs.
    virtual void release() noexcept
    {}

protected:
    /// @brief Default constructor (interface: only derived classes construct).
    ISceneExtension() noexcept = default;

    ISceneExtension(const ISceneExtension&) = default;
    ISceneExtension& operator=(const ISceneExtension&) = default;
    ISceneExtension(ISceneExtension&&) = default;
    ISceneExtension& operator=(ISceneExtension&&) = default;
};

}   // namespace gp::renderer
