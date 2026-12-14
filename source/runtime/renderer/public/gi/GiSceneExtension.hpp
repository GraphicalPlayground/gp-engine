// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "gi/GiTypes.hpp"
#include "memory/pointers/UniquePtr.hpp"
#include "Renderer.hpp"
#include "scene/extensions/SceneExtension.hpp"

namespace gp::renderer
{

class GiSceneData;

/// @brief Scene extension owning all persistent dynamic global illumination state.
/// @details Driven by `DeferredRenderer`'s `SceneExtensionRegistry` each shaded frame:
///
///          | Hook            | Behavior                                                                         |
///          | :-------------- | :------------------------------------------------------------------------------- |
///          | `onSceneUpdate` | Releases state when inactive; lazily allocates and syncs `GiSceneData` otherwise |
///          | `preRender`     | Updates per-view GI state, imports the GI state buffer, publishes `GiFrameData`  |
///          | `postRender`    | Prunes stale per-view entries and refreshes `GiSceneStats`                       |
///          | `release`       | Destroys `GiSceneData` and all owned GPU/CPU GI resources                        |
///
///          Toggling `r.Gi.Method` between `None`, `SSGI`, `Dynamic`, and `PathTraced` allocates `GiSceneData` only
///          for methods that require persistent GI scene state (`SSGI`, `Dynamic`) and immediately releases every
///          resource on transition to `None`, `PathTraced`, or across incompatible GI modes.
/// @note Render thread only. Not copyable or movable.
class GP_RENDERER_API GiSceneExtension final : public ISceneExtension
{
public:
    /// @brief Default constructor: `GiMethod::None`, no GI scene state allocated.
    GiSceneExtension() noexcept;

    /// @brief Releases all owned GI resources.
    virtual ~GiSceneExtension() noexcept override;

    GiSceneExtension(const GiSceneExtension&) = delete;
    GiSceneExtension& operator=(const GiSceneExtension&) = delete;
    GiSceneExtension(GiSceneExtension&&) = delete;
    GiSceneExtension& operator=(GiSceneExtension&&) = delete;

    /// @brief Sets the active GI method for the next frame.
    /// @details Releases existing `GiSceneData` immediately when `method` does not require persistent GI state
    ///          (`None` or `PathTraced`) or when switching between distinct stateful methods (`SSGI` <-> `Dynamic`).
    /// @param[in] method Requested global illumination method.
    void setMethod(GiMethod method) noexcept;

    /// @brief Returns the active GI method.
    /// @return Current `GiMethod`.
    [[nodiscard]] GiMethod getMethod() const noexcept;

    /// @brief Reports whether persistent `GiSceneData` is currently allocated.
    /// @return True when `getSceneData() != nullptr`.
    [[nodiscard]] bool isSceneDataAllocated() const noexcept;

    /// @brief Returns the persistent GI scene state, or null when inactive or after `release()`.
    /// @return Mutable pointer to `GiSceneData`, or null.
    [[nodiscard]] GiSceneData* getSceneData() noexcept;

    /// @brief Returns the persistent GI scene state, or null when inactive or after `release()`.
    /// @return Const pointer to `GiSceneData`, or null.
    [[nodiscard]] const GiSceneData* getSceneData() const noexcept;

    /// @brief Returns the latest GI scene telemetry snapshot.
    /// @return Const reference to `GiSceneStats`.
    [[nodiscard]] const GiSceneStats& getStats() const noexcept;

    /// @copydoc ISceneExtension::onSceneUpdate()
    /// @note Releases `GiSceneData` when `!requiresGiSceneState(m_method)`; otherwise lazily allocates and syncs it.
    virtual void onSceneUpdate(
        const RenderScene& scene, const GpuResourceManager& resources, const GpuScene& gpuScene
    ) noexcept override;

    /// @copydoc ISceneExtension::preRender()
    /// @note Always publishes `GiFrameData` on the blackboard; handles remain invalid while inactive.
    virtual void preRender(gp::rdg::RDGBuilder& builder, gp::ConstVectorView<RenderView> views) noexcept override;

    /// @copydoc ISceneExtension::postRender()
    /// @note Prunes stale per-view state entries and refreshes `m_stats`.
    virtual void postRender(gp::rdg::RDGBuilder& builder) noexcept override;

    /// @copydoc ISceneExtension::release()
    /// @note Releases `GiSceneData` and every GPU/CPU resource it owns; the next active `onSceneUpdate` recreates it.
    virtual void release() noexcept override;

private:
    /// @brief Recomputes `m_stats` from current member state.
    void refreshStats() noexcept;

    /// @brief Persistent GI scene state, allocated lazily while `requiresGiSceneState(m_method)`.
    gp::UniquePtr<GiSceneData> m_sceneData{};

    /// @brief Active GI method for this frame.
    GiMethod m_method{ GiMethod::None };

    /// @brief Monotonic allocation counter incremented each time `m_sceneData` is created.
    UInt32 m_allocationGeneration{ 0u };

    /// @brief Latest telemetry snapshot for editor diagnostics and tests.
    GiSceneStats m_stats{};
};

}   // namespace gp::renderer
