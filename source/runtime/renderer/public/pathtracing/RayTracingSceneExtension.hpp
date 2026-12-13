// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "memory/pointers/UniquePtr.hpp"
#include "Renderer.hpp"
#include "scene/extensions/SceneExtension.hpp"

namespace gp::rhi::resource
{
class Buffer;
}   // namespace gp::rhi::resource

namespace gp::renderer
{

class RayTracingSceneManager;

/// @brief Scene extension owning the hardware ray tracing scene (per-mesh BLASes, the TLAS, the LOD 0 hit instances).
/// @details The renderer enables it each frame a pass traces rays (`setEnabled`). While enabled, `onSceneUpdate`
///          creates the `RayTracingSceneManager` on first use and synchronizes it with the frame's GPU Scene, so the
///          TLAS is built before any pass is added. While disabled it does nothing and keeps its BLAS cache, so
///          re-enabling costs only the TLAS refresh.
/// @note Render thread only. The sync records its BLAS/TLAS builds on the immediate command list.
class GP_RENDERER_API RayTracingSceneExtension final : public ISceneExtension
{
public:
    /// @brief Sentinel returned by `getTlasBindlessIndex()` when no TLAS can be traced.
    static constexpr UInt32 kInvalidBindlessIndex = 0xFFFFFFFFu;

    /// @brief Default constructor: disabled, no ray tracing scene.
    RayTracingSceneExtension() noexcept;

    /// @brief Releases the ray tracing scene.
    virtual ~RayTracingSceneExtension() noexcept override;

    RayTracingSceneExtension(const RayTracingSceneExtension&) = delete;
    RayTracingSceneExtension& operator=(const RayTracingSceneExtension&) = delete;
    RayTracingSceneExtension(RayTracingSceneExtension&&) = delete;
    RayTracingSceneExtension& operator=(RayTracingSceneExtension&&) = delete;

    /// @brief Turns the per-frame sync on or off.
    /// @param[in] isEnabled True when a pass of this frame traces against the TLAS.
    void setEnabled(bool isEnabled) noexcept;

    /// @brief Checks whether the per-frame sync is on.
    /// @return True after `setEnabled(true)`.
    [[nodiscard]] bool isEnabled() const noexcept;

    /// @copydoc ISceneExtension::onSceneUpdate()
    /// @note No-op while disabled. An empty GPU Scene leaves the TLAS not ready.
    virtual void onSceneUpdate(
        const RenderScene& scene, const GpuResourceManager& resources, const GpuScene& gpuScene
    ) noexcept override;

    /// @copydoc ISceneExtension::release()
    /// @note Frees every BLAS, the TLAS and the hit instance buffer.
    virtual void release() noexcept override;

    /// @brief Checks whether this frame's sync built a TLAS that shaders can bind.
    /// @return True when the last enabled `onSceneUpdate` succeeded and the TLAS has a bindless slot.
    [[nodiscard]] bool isTlasReady() const noexcept;

    /// @brief Returns the bindless slot of the TLAS.
    /// @return The slot, or `kInvalidBindlessIndex` when no TLAS exists.
    [[nodiscard]] UInt32 getTlasBindlessIndex() const noexcept;

    /// @brief Returns the LOD 0 instance data rays resolve hits against
    /// (`RayTracingSceneManager::getHitInstanceBuffer`).
    /// @return The buffer, or null before the first successful sync.
    [[nodiscard]] gp::rhi::resource::Buffer* getHitInstanceBuffer() const noexcept;

    /// @brief Returns the ray tracing scene.
    /// @return The manager, or null before the first enabled `onSceneUpdate` or after `release()`.
    [[nodiscard]] const RayTracingSceneManager* getSceneManager() const noexcept;

private:
    /// @brief BLAS cache and TLAS, created on the first enabled sync.
    gp::UniquePtr<RayTracingSceneManager> m_sceneManager{};

    /// @brief True while a pass of the frame traces rays.
    bool m_isEnabled{ false };

    /// @brief True when the last enabled sync succeeded.
    bool m_isSynced{ false };
};

}   // namespace gp::renderer
