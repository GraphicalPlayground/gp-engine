// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "gi/clipmaps/Clipmap3D.hpp"
#include "maths/vector/Vector3.hpp"
#include "memory/pointers/RefCountedPtr.hpp"   // IWYU pragma: keep
#include "Renderer.hpp"
#include "resources/Texture.hpp"

namespace gp::renderer
{

/// @brief Configuration for the Global SDF 3D clipmap cascade.
struct GlobalSdfClipmapDesc
{
    /// @brief Voxels per axis in each clipmap level (multiple of 8 recommended; default `64`).
    UInt32 resolution{ 64u };

    /// @brief Scroll snapping quantum in voxels (default `8` = brick-snapped).
    UInt32 snapGranularity{ 8u };

    /// @brief Number of nested clipmap levels (default `4`, x2 extent per level).
    UInt32 levelCount{ 4u };

    /// @brief World-space half-extent of level 0 (default `16.0` meters -> level 3 covers `128.0` m half-extent).
    Float32 level0HalfExtent{ 16.0f };
};

/// @brief Persistent Global SDF clipmap volume composed from per-mesh instance SDFs.
/// @details Reuses `Clipmap3D` directly for toroidal addressing and disjoint scroll-on-move partial slab updates (zero
///          duplicated clipmap logic). Stores all `N` levels stacked along Z in a single `R16_Float` `Texture3D` of
///          dimensions `(resolution, resolution, resolution * levelCount)`, where level `L` occupies Z slices
///          `[L * resolution, (L + 1) * resolution)`.
/// @note Render thread only. Not copyable or movable.
class GP_RENDERER_API GlobalSdfClipmap final
{
public:
    /// @brief Constructs an uninitialized Global SDF clipmap with `desc`.
    /// @param[in] desc Clipmap resolution, snap granularity, level count, and base extent.
    explicit GlobalSdfClipmap(const GlobalSdfClipmapDesc& desc = {}) noexcept;

    /// @brief Releases the owned GPU volume.
    ~GlobalSdfClipmap() noexcept;

    GlobalSdfClipmap(const GlobalSdfClipmap&) = delete;
    GlobalSdfClipmap& operator=(const GlobalSdfClipmap&) = delete;
    GlobalSdfClipmap(GlobalSdfClipmap&&) = delete;
    GlobalSdfClipmap& operator=(GlobalSdfClipmap&&) = delete;

    /// @brief Lazily allocates the stacked `R16_Float` `Texture3D` clipmap volume. Idempotent.
    /// @return True when the GPU texture exists.
    [[nodiscard]] bool initialize() noexcept;

    /// @brief Updates all clipmap levels for `focusPosition` via `Clipmap3D::update()`.
    /// @param[in] focusPosition World-space focus point (camera position).
    void update(const math::Vector3F& focusPosition) noexcept;

    /// @brief Resets clipmap origins so the next `update()` performs a full rebuild of every level.
    void reset() noexcept;

    /// @brief Releases the GPU volume texture and resets `Clipmap3D`.
    void release() noexcept;

    /// @brief Returns the underlying reusable `Clipmap3D` controller.
    /// @return Const reference to `Clipmap3D`.
    [[nodiscard]] const Clipmap3D& getClipmap() const noexcept;

    /// @brief Returns the stacked `R16_Float` `Texture3D` clipmap volume, or null before `initialize()`.
    /// @return Raw RHI texture pointer.
    [[nodiscard]] rhi::resource::Texture* getVolumeTexture() const noexcept;

private:
    Clipmap3D m_clipmap{};
    rhi::resource::TextureRef m_volumeTexture{};
};

}   // namespace gp::renderer
