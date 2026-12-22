// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "dispatch/RDGComputePass.hpp"
#include "memory/pointers/UniquePtr.hpp"
#include "Renderer.hpp"
#include "scene/extensions/SceneExtension.hpp"
#include "virtualgeometry/ClusterRayTracing.hpp"

namespace gp::rhi::resource
{
class Buffer;
}   // namespace gp::rhi::resource

namespace gp::renderer
{

class RayTracingSceneManager;
class SkinningSceneExtension;

/// @brief Scene extension owning the hardware ray tracing scene (per-mesh BLASes, the TLAS, the LOD 0 hit instances).
/// @details The renderer enables it each frame a pass traces rays (`setEnabled`). While enabled, `onSceneUpdate`
///          creates the `RayTracingSceneManager` on first use and synchronizes it with the frame's GPU Scene, so the
///          TLAS is built before any pass is added. While disabled it does nothing and keeps its BLAS cache, so
///          re-enabling costs only the TLAS refresh.
///          Cluster DAG meshes trace their live virtual geometry cut instead (`ClusterRayTracing`) once the renderer
///          gave the extension a writable `GeometryPool` and the frame's view (`setClusterRayTracingFrame`):
///          `onSceneUpdate` publishes last frame's cuts into the TLAS and picks this frame's, `postRender` adds the
///          stream-out and BLAS build passes.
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

    /// @brief Chooses the detail rays trace.
    /// @param[in] useFullDetail True to trace LOD 0 of every mesh and no virtual geometry cut (path tracing reference);
    ///            false for the cuts and the fallback LODs.
    void setFullDetail(bool useFullDetail) noexcept;

    /// @brief Checks whether the per-frame sync is on.
    /// @return True after `setEnabled(true)`.
    [[nodiscard]] bool isEnabled() const noexcept;

    /// @copydoc ISceneExtension::onSceneUpdate()
    /// @note No-op while disabled. An empty GPU Scene leaves the TLAS not ready.
    virtual void onSceneUpdate(
        const RenderScene& scene, const GpuResourceManager& resources, const GpuScene& gpuScene
    ) noexcept override;

    /// @copydoc ISceneExtension::postRender()
    /// @note Adds the virtual geometry cut passes when `onSceneUpdate` queued rebuilds and the frame imported the
    ///       geometry arenas (`CullingData`).
    virtual void postRender(gp::rdg::RDGBuilder& builder) noexcept override;

    /// @copydoc ISceneExtension::release()
    /// @note Frees every BLAS, the TLAS, the hit instance buffer and the virtual geometry cuts.
    virtual void release() noexcept override;

    /// @brief Sets the pool the virtual geometry cuts stream their indices into.
    /// @param[in] pool Writable pool of the `GpuResourceManager` the frames pass, or null to trace fallback LODs only.
    void setGeometryPool(GeometryPool* const pool) noexcept;

    /// @brief Sets the skinning whose posed BLAS the TLAS traces for skinned instances.
    /// @param[in] skinning Renderer-owned skinning that outlives this extension, or null for bind-pose BLAS only.
    void setSkinning(const SkinningSceneExtension* const skinning) noexcept;

    /// @brief Sets this frame's inputs of the virtual geometry cuts; call before `onSceneUpdate`.
    /// @param[in] view Primary view the cuts are picked for.
    /// @param[in] streamOut `ClusterStreamOut.hlsl:mainCS` (an invalid shader skips the rebuilds).
    void setClusterRayTracingFrame(
        const ClusterRayTracingView& view, const gp::rdg::RDGComputeShader& streamOut
    ) noexcept;

    /// @brief Returns the virtual geometry cuts.
    /// @return The cut cache.
    [[nodiscard]] const ClusterRayTracing& getClusterRayTracing() const noexcept;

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

    /// @brief True to trace LOD 0 everywhere.
    bool m_useFullDetail{ false };

    /// @brief True when the last enabled sync succeeded.
    bool m_isSynced{ false };

    /// @brief Live virtual geometry cuts of the Cluster DAG meshes.
    ClusterRayTracing m_clusterRayTracing{};
    const SkinningSceneExtension* m_skinning{ nullptr };   ///< Posed skinned BLAS (see `setSkinning`).

    /// @brief View the frame's cuts are picked for.
    ClusterRayTracingView m_clusterView{};

    /// @brief Stream-out shader of the frame.
    gp::rdg::RDGComputeShader m_streamOut{};
};

}   // namespace gp::renderer
