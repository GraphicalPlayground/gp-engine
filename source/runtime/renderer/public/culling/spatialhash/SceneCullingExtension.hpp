// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "culling/spatialhash/SpatialHashGrid.hpp"
#include "culling/spatialhash/SpatialHashTypes.hpp"
#include "memory/pointers/RefCountedPtr.hpp"   // IWYU pragma: keep
#include "Renderer.hpp"
#include "resources/Buffer.hpp"                // IWYU pragma: keep
#include "scene/extensions/SceneExtension.hpp"

namespace gp::renderer
{

/// @brief Reads the `r.Culling.SpatialHash` console variable on the render thread.
/// @return True when hierarchical spatial-hash culling is enabled.
[[nodiscard]] GP_RENDERER_API bool isSpatialHashCullingEnabled() noexcept;

/// @brief Updates `r.Culling.SpatialHash` and synchronizes the render-thread value.
/// @param[in] enabled Desired spatial-hash culling state.
GP_RENDERER_API void setSpatialHashCullingEnabled(const bool enabled) noexcept;

/// @brief Scene extension owning the hierarchical spatial-hash culling grid and its persistent GPU buffers.
/// @details Registered on `DeferredRenderer` ahead of `PageStreamingExtension` and `GiSceneExtension` so every
///          downstream culling and shadow pass can consume `SpatialHashFrameData` from the RDG blackboard:
///
///          | Hook            | Behavior                                                                         |
///          | :-------------- | :------------------------------------------------------------------------------- |
///          | `onSceneUpdate` | Incrementally updates `SpatialHashGrid` from `GpuScene::getDirtyBoundsRecords()` |
///          | `preRender`     | Uploads dirty `CellBlock`/`CellHeader`/`CellItemChunk`/`InstanceIdList` buffers  |
///          | `postRender`    | Refreshes `SpatialHashStats` telemetry for EditorUI and CLI                      |
///          | `release`       | Releases all owned GPU buffers and resets the grid                               |
/// @note Render thread only. Not copyable or movable.
class GP_RENDERER_API SceneCullingExtension final : public ISceneExtension
{
public:
    /// @brief Constructs the extension with the given grid descriptor.
    /// @param[in] desc Spatial-hash level range and initial span capacities.
    explicit SceneCullingExtension(const SpatialHashGridDesc& desc = {}) noexcept;

    /// @brief Releases all owned GPU resources.
    virtual ~SceneCullingExtension() noexcept override;

    SceneCullingExtension(const SceneCullingExtension&) = delete;
    SceneCullingExtension& operator=(const SceneCullingExtension&) = delete;
    SceneCullingExtension(SceneCullingExtension&&) = delete;
    SceneCullingExtension& operator=(SceneCullingExtension&&) = delete;

    /// @brief Enables or disables spatial-hash culling for the next frame.
    /// @param[in] enabled True to keep the grid synchronized and publish GPU buffers.
    void setEnabled(const bool enabled) noexcept;

    /// @brief Returns whether spatial-hash culling is currently enabled.
    /// @return True when enabled.
    [[nodiscard]] bool isEnabled() const noexcept;

    /// @brief Returns read-only access to the CPU hierarchical spatial-hash grid.
    /// @return Const reference to `SpatialHashGrid`.
    [[nodiscard]] const SpatialHashGrid& getGrid() const noexcept;

    /// @brief Returns the latest spatial-hash telemetry snapshot.
    /// @return Const reference to `SpatialHashStats`.
    [[nodiscard]] const SpatialHashStats& getStats() const noexcept;

    /// @brief Accumulates per-frame query telemetry (e.g., from VSM page skipping or CPU queries).
    /// @param[in] blocksTested Number of blocks tested in the query.
    /// @param[in] blocksCulled Number of blocks culled in the query.
    /// @param[in] vsmPagesSkipped Number of dirty VSM pages skipped because zero blocks intersected them.
    void recordQueryStats(const UInt32 blocksTested, const UInt32 blocksCulled, const UInt32 vsmPagesSkipped) noexcept;

    /// @copydoc ISceneExtension::onSceneUpdate()
    /// @note Performs O(dirty) incremental updates from `GpuScene::getDirtyBoundsRecords()` on steady-state frames
    ///       and full rebuilds on first sync or scene-count shrink.
    virtual void onSceneUpdate(
        const RenderScene& scene, const GpuResourceManager& resources, const GpuScene& gpuScene
    ) noexcept override;

    /// @copydoc ISceneExtension::preRender()
    /// @note Always publishes `SpatialHashFrameData` onto the RDG blackboard; handles stay invalid while disabled.
    virtual void preRender(gp::rdg::RDGBuilder& builder, gp::ConstVectorView<RenderView> views) noexcept override;

    /// @copydoc ISceneExtension::postRender()
    /// @note Refreshes `m_stats` with current grid counts and frame telemetry.
    virtual void postRender(gp::rdg::RDGBuilder& builder) noexcept override;

    /// @copydoc ISceneExtension::release()
    /// @note Drops all persistent GPU buffers and clears the spatial-hash grid.
    virtual void release() noexcept override;

private:
    /// @brief Rebuilds the entire grid from `gpuScene`'s live draw slots.
    /// @param[in] gpuScene Synchronized GPU Scene.
    void rebuildFromGpuScene(const GpuScene& gpuScene) noexcept;

    /// @brief Ensures a persistent host-writable structured buffer can hold at least `requiredCount` elements.
    /// @param[in,out] buffer Target buffer ref.
    /// @param[in,out] capacity Current element capacity.
    /// @param[in,out] isNew Set to true whenever the buffer is created or reallocated.
    /// @param[in] debugName Debug label for RHI / RDG.
    /// @param[in] stride Element stride in bytes.
    /// @param[in] requiredCount Minimum element count required (`>= 1`).
    /// @return True when the buffer is valid and large enough.
    [[nodiscard]] static bool ensureStructuredBuffer(
        gp::rhi::resource::BufferRef& buffer,
        UInt32& capacity,
        bool& isNew,
        const char* debugName,
        const UInt32 stride,
        const UInt32 requiredCount
    ) noexcept;

    /// @brief Refreshes `m_stats` from `m_grid` and per-frame counters.
    void refreshStats() noexcept;

private:
    SpatialHashGrid m_grid;
    SpatialHashGpuSnapshot m_gpuSnapshot{};
    SpatialHashStats m_stats{};

    gp::rhi::resource::BufferRef m_cellBlockBuffer{};
    gp::rhi::resource::BufferRef m_cellHeaderBuffer{};
    gp::rhi::resource::BufferRef m_cellItemChunkBuffer{};
    gp::rhi::resource::BufferRef m_instanceIdListBuffer{};
    gp::rhi::resource::BufferRef m_unhashedInstanceBuffer{};

    UInt32 m_cellBlockCapacity{ 0u };
    UInt32 m_cellHeaderCapacity{ 0u };
    UInt32 m_cellItemChunkCapacity{ 0u };
    UInt32 m_instanceIdCapacity{ 0u };
    UInt32 m_unhashedCapacity{ 0u };

    bool m_cellBlockIsNew{ false };
    bool m_cellHeaderIsNew{ false };
    bool m_cellItemChunkIsNew{ false };
    bool m_instanceIdIsNew{ false };
    bool m_unhashedIsNew{ false };

    const RenderScene* m_lastSyncedScene{ nullptr };
    UInt32 m_lastDrawCount{ 0u };
    UInt32 m_lastIncrementalUpdates{ 0u };
    UInt32 m_fullRebuildCount{ 0u };
    UInt32 m_frameBlocksTested{ 0u };
    UInt32 m_frameBlocksCulled{ 0u };
    UInt32 m_frameVsmPagesSkipped{ 0u };

    bool m_isEnabled{ true };
    bool m_hasInitialSync{ false };
    bool m_pendingGpuUpload{ false };
};

}   // namespace gp::renderer
