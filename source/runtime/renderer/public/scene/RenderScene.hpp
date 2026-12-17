// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/BitArray.hpp"
#include "containers/arrays/Vector.hpp"      // IWYU pragma: keep
#include "containers/handles/SlotMap.hpp"
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "maths/matrix/Matrix3x4.hpp"
#include "memory/allocators/OffsetAllocator.hpp"
#include "Renderer.hpp"
#include "resources/RenderResourceHandles.hpp"
#include "scene/GpuLight.hpp"
#include "scene/RenderSceneTypes.hpp"

namespace gp::renderer
{

/// @brief Capacities of a `RenderScene`.
struct RenderSceneDesc
{
    /// @brief Material slots shared by every instance (each instance takes one run, one slot per mesh section).
    UInt32 materialSlotCapacity{ 1u << 18u };

    /// @brief Most instances holding material slots at once (`OffsetAllocator` node budget).
    UInt32 maxMaterialRuns{ 1u << 16u };
};

/// @brief The persistent, renderer-side mirror of everything drawable (ADR-0064 "GPU Scene").
/// @details
///   - **Dense SoA:** instance `i` is `worldFromLocal[i]`, `prevWorldFromLocal[i]`, `instanceData[i]` in parallel
///     arrays with no holes, so GPU dispatches cover `[0, getInstanceCount())` and culling streams only what it reads.
///     Removal swap-removes (the last instance fills the hole); handles stay valid because a `SlotMap` maps each
///     handle to its current dense index.
///   - **Dirty bitset:** every change marks its dense index; `collectDirtyRanges` turns the bits into runs for a
///     scatter upload, and `clearDirty` ends the frame's upload.
///   - **Motion:** `updateInstanceTransforms` keeps the frame's first previous transform for velocity; `beginFrame`
///     settles instances that stopped moving (`prev = world`) so they stop producing motion vectors.
///   - **Lights:** a dense swap-remove `GpuLight` array uploaded whole when anything changed.
/// @note Knows nothing about ECS or assets: the host (or `engine::RenderSyncSystem`) pushes deltas through this API.
///       Not thread-safe: driven by one thread, in `beginFrame` -> mutations -> upload order.
class GP_RENDERER_API RenderScene final
{
public:
    /// @brief Creates an empty scene.
    /// @param[in] desc Capacities.
    explicit RenderScene(const RenderSceneDesc& desc = {}) noexcept;

    /// @brief Copying and moving are disabled: handles belong to exactly one scene.
    RenderScene(const RenderScene&) = delete;
    RenderScene& operator=(const RenderScene&) = delete;
    RenderScene(RenderScene&&) = delete;
    RenderScene& operator=(RenderScene&&) = delete;

    /// @brief Starts a frame: instances moved last frame but not yet this one get `prev = world` (and turn dirty).
    void beginFrame() noexcept;

    /// @brief Appends an instance at the end of the dense arrays (marked dirty, no motion on its first frame).
    /// @param[in] desc Mesh, materials, transform and flags; `materials` is copied.
    /// @return A new handle, or an invalid handle when the material slots are exhausted.
    [[nodiscard]] RenderInstanceHandle addInstance(const RenderInstanceDesc& desc) noexcept;

    /// @brief Sets the transforms of a batch of instances (one call per changed ECS chunk).
    /// @details The first update of an instance in a frame saves its current transform as the previous one.
    ///          Stale handles and unchanged transforms are skipped.
    /// @param[in] handles Instances to move.
    /// @param[in] worldFromLocal New transforms, parallel to `handles`; extra entries on either side are ignored.
    void updateInstanceTransforms(
        const gp::ConstVectorView<RenderInstanceHandle> handles,
        const gp::ConstVectorView<math::Matrix3x4F> worldFromLocal
    ) noexcept;

    /// @brief Sets the bone palette of a skinned instance and marks it dirty (its skinned bounds move with it).
    /// @details `bones[j]` takes a vertex from the mesh's bind space to the instance's local space (the host composes
    ///          `inverse(meshWorld) * jointWorld * inverseBind`), so `worldFromLocal` stays the instance transform and
    ///          a rigid instance is the one-bone identity case. Joint indices of the `Skin` stream index the palette.
    /// @param[in] handle Instance to pose; no effect on a stale handle.
    /// @param[in] bones New palette, copied.
    void
        setInstanceBones(const RenderInstanceHandle handle, const gp::ConstVectorView<math::Matrix3x4F> bones) noexcept;

    /// @brief Returns the bone palette of an instance.
    /// @param[in] index Dense instance index.
    /// @return Its palette; empty for a rigid instance or an out-of-range index.
    [[nodiscard]] gp::ConstVectorView<math::Matrix3x4F> getInstanceBones(const UInt32 index) const noexcept;

    /// @brief Removes an instance; the last instance moves into its slot (and turns dirty). No effect on a stale
    ///        handle.
    /// @param[in] handle Instance to remove.
    void removeInstance(const RenderInstanceHandle handle) noexcept;

    /// @brief Appends a light.
    /// @param[in] light Light data.
    /// @return A new handle.
    [[nodiscard]] LightHandle addLight(const GpuLight& light) noexcept;

    /// @brief Replaces a light. No effect on a stale handle.
    /// @param[in] handle Light to change.
    /// @param[in] light New data.
    void updateLight(const LightHandle handle, const GpuLight& light) noexcept;

    /// @brief Removes a light (swap-remove). No effect on a stale handle.
    /// @param[in] handle Light to remove.
    void removeLight(const LightHandle handle) noexcept;

    /// @brief Appends the runs of dirty instance indices, in increasing order.
    /// @param[out] outRanges Receives the runs (appended).
    void collectDirtyRanges(gp::Vector<RenderSceneRange>& outRanges) const noexcept;

    /// @brief Returns true if any light changed since the last `clearDirty`.
    /// @return True when the light buffer needs an upload.
    [[nodiscard]] bool areLightsDirty() const noexcept;

    /// @brief Clears every dirty instance bit and the light dirty flag (after the upload).
    void clearDirty() noexcept;

    /// @brief Returns the dense index of an instance.
    /// @param[in] handle Instance to find.
    /// @return Its index in the dense arrays, or `kInvalidHandleIndex` for a stale handle.
    [[nodiscard]] UInt32 findInstanceIndex(const RenderInstanceHandle handle) const noexcept;

    /// @brief Returns the number of instances; the dense arrays cover `[0, count)`.
    /// @return Instance count.
    [[nodiscard]] UInt32 getInstanceCount() const noexcept;

    /// @brief Returns the dense handle array (dense index -> handle).
    /// @return One handle per instance.
    [[nodiscard]] gp::ConstVectorView<RenderInstanceHandle> getInstanceHandles() const noexcept;

    /// @brief Returns the dense current transforms.
    /// @return One transform per instance.
    [[nodiscard]] gp::ConstVectorView<math::Matrix3x4F> getWorldFromLocal() const noexcept;

    /// @brief Returns the dense previous-frame transforms.
    /// @return One transform per instance.
    [[nodiscard]] gp::ConstVectorView<math::Matrix3x4F> getPrevWorldFromLocal() const noexcept;

    /// @brief Returns the dense mesh/material/flags records.
    /// @return One record per instance.
    [[nodiscard]] gp::ConstVectorView<RenderInstanceData> getInstanceData() const noexcept;

    /// @brief Returns the material slot table instances index with `RenderInstanceData::materialOffset`.
    /// @return Every slot; slots outside a live instance's run hold leftover handles and must not be read.
    [[nodiscard]] gp::ConstVectorView<MaterialHandle> getMaterialSlots() const noexcept;

    /// @brief Returns the dense lights.
    /// @return One light per entry.
    [[nodiscard]] gp::ConstVectorView<GpuLight> getLights() const noexcept;

private:
    /// @brief Moves the last element of `array` into `index` and drops the last element.
    template <typename InElementType>
    static void swapRemove(gp::Vector<InElementType>& array, const UInt32 index) noexcept;

    // Hot, dense, parallel instance arrays.
    gp::Vector<math::Matrix3x4F> m_worldFromLocal{};
    gp::Vector<math::Matrix3x4F> m_prevWorldFromLocal{};
    gp::Vector<RenderInstanceData> m_instanceData{};
    gp::BitArray<> m_dirtyInstances{};
    gp::BitArray<> m_movedInstances{};   //<! Moved since the last `beginFrame`.

    // Cold, dense, parallel instance arrays.
    gp::Vector<RenderInstanceHandle> m_instanceHandles{};
    gp::Vector<memory::OffsetAllocation> m_materialRuns{};
    gp::Vector<gp::Vector<math::Matrix3x4F>> m_bones{};           //<! Bone palette per instance (empty: rigid).

    gp::SlotMap<UInt32, RenderInstanceTag> m_instanceIndices{};   //<! Handle -> dense index.
    gp::Vector<MaterialHandle> m_materialSlots{};
    memory::OffsetAllocator m_materialAllocator;

    gp::Vector<GpuLight> m_lights{};
    gp::Vector<LightHandle> m_lightHandles{};
    gp::SlotMap<UInt32, LightTag> m_lightIndices{};   //<! Handle -> dense index.
    bool m_areLightsDirty{ false };
};

}   // namespace gp::renderer
