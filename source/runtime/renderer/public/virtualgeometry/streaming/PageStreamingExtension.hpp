// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"   // IWYU pragma: keep
#include "Renderer.hpp"
#include "scene/extensions/SceneExtension.hpp"

namespace gp::renderer
{

class GeometryPagePool;
class PageStreamingManager;

/// @brief Scene extension owning the renderer side of virtual geometry page streaming.
/// @details Splits page streaming along its two owners:
///
///          | Owner                                   | Does                                                    |
///          | :-------------------------------------- | :------------------------------------------------------ |
///          | Host (`PageStreamingManager` lifetime)  | Registers meshes, fetches and decodes pages, `update()` |
///          | This extension (each shaded frame)      | Binds the pool and feedback ring, commits the feedback  |
///
///          - `onSceneUpdate` picks up the frame's page pool and streaming manager from `GpuResourceManager`.
///          - `preRender` imports the pool, its residency table and the active feedback ring slot, and publishes them
///            as `PageStreamingFrameData`.
///          - `postRender` marks the ring slot for readback when a pass wrote page requests into it.
/// @note Render thread only. The manager pointer is refreshed every `onSceneUpdate`; it is only dereferenced within
///       the frame that captured it.
class GP_RENDERER_API PageStreamingExtension final : public ISceneExtension
{
public:
    /// @copydoc ISceneExtension::onSceneUpdate()
    /// @note Captures `resources.getPagePool()` and `resources.getPageStreamingManager()` (null when the host streams
    ///       nothing).
    virtual void onSceneUpdate(
        const RenderScene& scene, const GpuResourceManager& resources, const GpuScene& gpuScene
    ) noexcept override;

    /// @copydoc ISceneExtension::preRender()
    /// @note Always publishes `PageStreamingFrameData`; a missing pool or ring leaves its handles invalid.
    virtual void preRender(gp::rdg::RDGBuilder& builder, gp::ConstVectorView<RenderView> views) noexcept override;

    /// @copydoc ISceneExtension::postRender()
    /// @note Calls `PageStreamingManager::markFeedbackSlotActive()` when `PageStreamingFrameData::isFeedbackWritten`.
    virtual void postRender(gp::rdg::RDGBuilder& builder) noexcept override;

    /// @copydoc ISceneExtension::release()
    /// @note Forgets the captured pool and manager; both are owned by the host.
    virtual void release() noexcept override;

    /// @brief Returns the streaming manager captured by the last `onSceneUpdate`.
    /// @return The manager, or null when the host streams nothing or after `release()`.
    [[nodiscard]] PageStreamingManager* getManager() const noexcept;

private:
    /// @brief Page pool of the frame (owned by `GpuResourceManager`).
    const GeometryPagePool* m_pagePool{ nullptr };

    /// @brief Streaming manager of the frame (owned by the host), or null.
    PageStreamingManager* m_manager{ nullptr };
};

}   // namespace gp::renderer
