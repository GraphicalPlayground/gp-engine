// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"      // IWYU pragma: keep
#include "containers/maps/Map.hpp"
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "gi/GiTypes.hpp"
#include "memory/pointers/RefCountedPtr.hpp"   // IWYU pragma: keep
#include "Renderer.hpp"
#include "resources/Buffer.hpp"
#include "resources/RenderResourceHandles.hpp"
#include "scene/GpuScene.hpp"
#include "scene/RenderSceneTypes.hpp"

namespace gp::renderer
{

class GpuResourceManager;
class RenderScene;
struct RenderView;

/// @brief CPU-side mirror of one scene instance tracked by the GI scene.
/// @details Tracks the instance's handle, mesh, flags, GPU draw range, and world-space bounding sphere so downstream
///          SDF and surface-cache subsystems (P5.3–P5.4) can map scene updates to card and brick invalidations.
struct GiInstanceRecord
{
    /// @brief Stable handle in `RenderScene`.
    RenderInstanceHandle handle{};

    /// @brief Mesh referenced by the instance.
    MeshHandle mesh{};

    /// @brief Instance visibility and mobility flags.
    RenderInstanceFlags flags{ RenderInstanceFlags::None };

    /// @brief First GPU draw slot in `GpuScene` (`0xFFFFFFFFu` when not mapped).
    UInt32 firstDrawSlot{ 0xFFFFFFFFu };

    /// @brief Number of contiguous GPU draw slots owned by this instance.
    UInt32 drawCount{ 0u };

    /// @brief World-space bounding sphere `(cx, cy, cz, radius)`.
    Float32 worldBounds[4]{};
};

/// @brief Per-view persistent GI state keyed by view slot/id.
/// @details Pruned automatically when a view has not rendered for `GiSceneData::kMaxStaleViewFrames` frames, ensuring
///          dynamic camera/view creation never leaks persistent GI history.
struct GiViewState
{
    /// @brief Last render-graph frame index that rendered this view.
    UInt64 lastUsedFrame{ 0ULL };

    /// @brief Last observed world-space camera position `(x, y, z)`.
    Float32 cameraPosition[3]{};

    /// @brief Last observed view near plane.
    Float32 nearPlane{ 0.1f };

    /// @brief Last observed view far plane.
    Float32 farPlane{ 100.0f };
};

/// @brief GPU-visible header buffer layout representing global GI scene state (32 bytes).
struct GiSceneGpuState
{
    /// @brief Active `GiMethod` encoded as `UInt32`.
    UInt32 method{ 0u };

    /// @brief Number of live tracked instances.
    UInt32 trackedInstanceCount{ 0u };

    /// @brief Number of dirty bounds records this frame.
    UInt32 dirtyBoundsCount{ 0u };

    /// @brief Number of active per-view states.
    UInt32 viewCount{ 0u };

    /// @brief Low 32 bits of the current frame index.
    UInt32 frameIndexLow{ 0u };

    /// @brief High 32 bits of the current frame index.
    UInt32 frameIndexHigh{ 0u };

    /// @brief Reserved padding for 16-byte alignment.
    UInt32 reserved[2]{};
};

static_assert(sizeof(GiSceneGpuState) == 32u, "GiSceneGpuState must remain 32 bytes (16-byte aligned).");

/// @brief Persistent GI scene state owned by `GiSceneExtension`.
/// @details Mirrors live `RenderScene` instances, captures per-frame dirty bounding spheres from `GpuScene`, tracks
///          per-view state with automatic stale-view pruning, and owns the persistent GI GPU state buffer. Later P5/P6
///          subsystems (clipmaps, global SDF, surface cache, radiance cache) attach their persistent state here so a
///          single `release()` reclaims every GI resource cleanly when `r.Gi.Method` toggles off.
/// @note Render thread only. Not copyable or movable.
class GP_RENDERER_API GiSceneData final
{
public:
    /// @brief Number of frames an unseen per-view state is retained before being pruned in `pruneStaleViews()`.
    static constexpr UInt64 kMaxStaleViewFrames = 8ULL;

    /// @brief Constructs persistent GI scene state for `method`.
    /// @param[in] method Active GI method this state serves (`SSGI` or `Dynamic`).
    explicit GiSceneData(GiMethod method) noexcept;

    /// @brief Releases all owned GPU and CPU GI resources.
    ~GiSceneData() noexcept;

    GiSceneData(const GiSceneData&) = delete;
    GiSceneData& operator=(const GiSceneData&) = delete;
    GiSceneData(GiSceneData&&) = delete;
    GiSceneData& operator=(GiSceneData&&) = delete;

    /// @brief Synchronizes tracked instances and per-frame dirty bounds from `scene` and `gpuScene`.
    /// @details Also lazily allocates the persistent GPU state buffer when a valid `DynamicRHI` is active.
    /// @param[in] scene Host render scene.
    /// @param[in] resources Resource manager referenced by `scene`.
    /// @param[in] gpuScene Synchronized GPU Scene for this frame.
    void
        syncFromScene(const RenderScene& scene, const GpuResourceManager& resources, const GpuScene& gpuScene) noexcept;

    /// @brief Updates per-view GI state entries for the views rendered on `frameIndex`.
    /// @param[in] views Views rendered this frame.
    /// @param[in] frameIndex Current render-graph frame index.
    void updateViews(gp::ConstVectorView<RenderView> views, UInt64 frameIndex) noexcept;

    /// @brief Prunes per-view GI state entries not touched within the last `kMaxStaleViewFrames` frames.
    /// @param[in] currentFrameIndex Current render-graph frame index.
    /// @return Number of stale view entries removed.
    UInt32 pruneStaleViews(UInt64 currentFrameIndex) noexcept;

    /// @brief Releases all owned GPU buffers and clears all CPU tracking containers.
    void release() noexcept;

    /// @brief Returns the GI method this scene data was created for.
    /// @return Active `GiMethod`.
    [[nodiscard]] GiMethod getMethod() const noexcept;

    /// @brief Returns the persistent GPU state buffer, or null when no RHI is active or after `release()`.
    /// @return Raw pointer to the RHI buffer, or null.
    [[nodiscard]] gp::rhi::resource::Buffer* getSceneStateBuffer() const noexcept;

    /// @brief Returns the tracked instance mirror array.
    /// @return Contiguous view of `GiInstanceRecord`.
    [[nodiscard]] gp::ConstVectorView<GiInstanceRecord> getTrackedInstances() const noexcept;

    /// @brief Returns the dirty bounding spheres captured from the last `syncFromScene()`.
    /// @return Contiguous view of `GpuSceneDirtyBoundsRecord`.
    [[nodiscard]] gp::ConstVectorView<GpuSceneDirtyBoundsRecord> getDirtyBounds() const noexcept;

    /// @brief Returns the number of live per-view GI state entries.
    /// @return View state count.
    [[nodiscard]] UInt32 getViewStateCount() const noexcept;

    /// @brief Looks up a per-view GI state entry by its key.
    /// @param[in] viewKey Zero-based view key.
    /// @return Pointer to the view state, or null when not present.
    [[nodiscard]] const GiViewState* findViewState(UInt64 viewKey) const noexcept;

private:
    /// @brief Lazily allocates `m_sceneStateBuffer` if a valid RHI is active and the buffer does not yet exist.
    void ensureGpuStateBuffer() noexcept;

    GiMethod m_method{ GiMethod::None };
    gp::Vector<GiInstanceRecord> m_trackedInstances{};
    gp::Vector<GpuSceneDirtyBoundsRecord> m_dirtyBounds{};
    gp::Map<UInt64, GiViewState> m_viewStates{};
    gp::rhi::resource::BufferRef m_sceneStateBuffer{};
};

}   // namespace gp::renderer
