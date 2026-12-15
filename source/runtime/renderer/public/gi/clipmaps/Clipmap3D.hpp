// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "gi/clipmaps/Clipmap3DTypes.hpp"
#include "maths/vector/Vector3.hpp"
#include "Renderer.hpp"

namespace gp::renderer
{

/// @brief Reusable N-level 3D toroidal clipmap controller with scroll-on-move partial slab updates.
/// @details Maintains `N` nested world-space cubes centered around a snapped focus position (typically the camera),
///          where each level multiplies the previous level's extent by `extentScale` (default `2.0`).
///          - **Toroidal addressing:** world voxel `w` maps to physical texel `euclideanMod(w, resolution)`. When the
///            focus moves, interior voxels keep their exact physical texel coordinates with zero GPU copies.
///          - **Minimal non-overlapping slabs:** scrolling by `(dx, dy, dz)` voxels with `|d| < resolution` partitions
///            the newly exposed volume into at most 3 disjoint slabs (X, trimmed Y, trimmed Z) whose total voxel count
///            equals `R^3 - (R - |dx|)(R - |dy|)(R - |dz|)` exactly.
///          - **Shared infrastructure:** consumed directly by Global SDF clipmaps (P5.3), the world radiance cache
///            (P6.2), and the translucency GI volume (P6.4).
/// @note Pure CPU state; no GPU resources are allocated by this class so each consumer binds its own 3D texture
///       format and RDG passes.
class GP_RENDERER_API Clipmap3D final
{
public:
    /// @brief Constructs a clipmap with `desc` in the uninitialized state (first `update()` emits a full update).
    /// @param[in] desc Clipmap resolution, snap granularity, level count, and base extent.
    explicit Clipmap3D(const Clipmap3DDesc& desc = {}) noexcept;

    /// @brief Reconfigures the clipmap and resets all levels so the next `update()` performs a full rebuild.
    /// @param[in] desc New clipmap configuration.
    void configure(const Clipmap3DDesc& desc) noexcept;

    /// @brief Invalidates all levels so the next `update()` emits full-volume update slabs.
    void reset() noexcept;

    /// @brief Advances all clipmap levels toward `focusPosition`, computing toroidal scroll origins and disjoint
    ///        partial update slabs.
    /// @param[in] focusPosition World-space focus point (usually the camera position).
    void update(const math::Vector3F& focusPosition) noexcept;

    /// @brief Returns the sanitized active configuration.
    /// @return Const reference to `Clipmap3DDesc`.
    [[nodiscard]] const Clipmap3DDesc& getDesc() const noexcept;

    /// @brief Returns the number of active clipmap levels (`[1, kClipmap3DMaxLevels]`).
    /// @return Level count.
    [[nodiscard]] UInt32 getLevelCount() const noexcept;

    /// @brief Reports whether `update()` has initialized the clipmap levels since construction or `reset()`.
    /// @return True after at least one `update()` call.
    [[nodiscard]] bool isInitialized() const noexcept;

    /// @brief Returns the most recent update record (scroll delta and disjoint slabs) for `level`.
    /// @param[in] level Zero-based level index (`< getLevelCount()`).
    /// @return Const reference to `Clipmap3DLevelUpdate`.
    [[nodiscard]] const Clipmap3DLevelUpdate& getLevelUpdate(UInt32 level) const noexcept;

    /// @brief Returns the GPU-visible toroidal parameters for `level`.
    /// @param[in] level Zero-based level index (`< getLevelCount()`).
    /// @return Const reference to `Clipmap3DLevelGpuData`.
    [[nodiscard]] const Clipmap3DLevelGpuData& getLevelGpuData(UInt32 level) const noexcept;

    /// @brief Returns a contiguous view of GPU-visible parameters for all active levels `[0, getLevelCount())`.
    /// @return Contiguous `ConstVectorView<Clipmap3DLevelGpuData>`.
    [[nodiscard]] gp::ConstVectorView<Clipmap3DLevelGpuData> getAllLevelGpuData() const noexcept;

    /// @brief Returns aggregate update telemetry across all levels from the most recent `update()`.
    /// @return Const reference to `Clipmap3DStats`.
    [[nodiscard]] const Clipmap3DStats& getStats() const noexcept;

    /// @brief Maps a logical voxel `(lx, ly, lz)` in `[0, resolution)^3` to its physical toroidal texel coordinate.
    /// @param[in] level Zero-based level index (`< getLevelCount()`).
    /// @param[in] lx Logical X voxel index.
    /// @param[in] ly Logical Y voxel index.
    /// @param[in] lz Logical Z voxel index.
    /// @param[out] outPhysical Receives physical `(x, y, z)` texel indices in `[0, resolution)`.
    /// @return True when `level` and logical coordinates are in range; false otherwise.
    [[nodiscard]] bool
        logicalToPhysical(UInt32 level, UInt32 lx, UInt32 ly, UInt32 lz, UInt32 outPhysical[3]) const noexcept;

    /// @brief Converts a world-space position to its logical voxel coordinate in `level`.
    /// @param[in] level Zero-based level index (`< getLevelCount()`).
    /// @param[in] worldPos World-space position.
    /// @param[out] outLogical Receives logical `(x, y, z)` voxel indices in `[0, resolution)`.
    /// @return True when `worldPos` lies inside `level`'s world bounds; false otherwise.
    [[nodiscard]] bool
        worldToLogicalVoxel(UInt32 level, const math::Vector3F& worldPos, UInt32 outLogical[3]) const noexcept;

    /// @brief Converts a world-space position to its wrapped `[0, 1)^3` toroidal UVW coordinate in `level`.
    /// @details Matches `clipmapWorldToToroidalUvw()` in `Clipmap3D.hlsli`.
    /// @param[in] level Zero-based level index (`< getLevelCount()`).
    /// @param[in] worldPos World-space position.
    /// @param[out] outUvw Receives wrapped `(u, v, w)` coordinates in `[0, 1)`.
    /// @return True when `level` is valid and initialized; false otherwise.
    [[nodiscard]] bool
        worldToToroidalUvw(UInt32 level, const math::Vector3F& worldPos, Float32 outUvw[3]) const noexcept;

    /// @brief Selects the finest clipmap level containing `worldPos` with at least `marginVoxels` interior margin.
    /// @param[in] worldPos World-space query position.
    /// @param[in] marginVoxels Minimum distance in voxels from the level boundary (e.g. `1.0` for trilinear safety).
    /// @return Finest matching level index in `[0, getLevelCount())`, or `kClipmap3DInvalidLevel` if outside all
    /// levels.
    [[nodiscard]] UInt32 selectLevel(const math::Vector3F& worldPos, Float32 marginVoxels = 1.0f) const noexcept;

private:
    /// @brief Per-level persistent integer origin state.
    struct LevelState
    {
        /// @brief World-space half-extent of this level.
        Float32 halfExtent{ 16.0f };

        /// @brief World-space edge length of one voxel (`2 * halfExtent / resolution`).
        Float32 voxelSize{ 0.5f };

        /// @brief Integer world-grid voxel index of logical voxel `(0, 0, 0)` (minimum corner).
        Int64 originVoxel[3]{};

        /// @brief True once `update()` has populated this level.
        bool isInitialized{ false };
    };

    /// @brief Sanitizes `desc` into valid bounds and initializes level extents and voxel sizes.
    /// @param[in] desc Requested clipmap configuration.
    void initializeFromDesc(const Clipmap3DDesc& desc) noexcept;

    /// @brief Updates one clipmap level and populates its GPU data and disjoint update slabs.
    /// @param[in] level Zero-based level index.
    /// @param[in] focusPosition World-space focus point.
    void updateLevel(UInt32 level, const math::Vector3F& focusPosition) noexcept;

    Clipmap3DDesc m_desc{};
    LevelState m_levels[kClipmap3DMaxLevels]{};
    Clipmap3DLevelGpuData m_gpuData[kClipmap3DMaxLevels]{};
    Clipmap3DLevelUpdate m_updates[kClipmap3DMaxLevels]{};
    Clipmap3DStats m_stats{};
};

}   // namespace gp::renderer
