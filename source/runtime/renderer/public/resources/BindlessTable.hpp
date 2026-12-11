// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "Renderer.hpp"
#include "resources/RenderResourceHandles.hpp"

namespace gp::rhi::pipeline
{
class SamplerState;
}   // namespace gp::rhi::pipeline

namespace gp::rhi::view
{
class ShaderResourceView;
}   // namespace gp::rhi::view

namespace gp::renderer
{

/// @brief Built-in 1x1 textures a missing, un-resident, or released texture handle resolves to.
enum class FallbackTexture : UInt8
{
    White = 0,        //<! `(1, 1, 1, 1)`: base color, occlusion, metallic-roughness, emissive, transmission, clearcoat.
    Black = 1,        //<! `(0, 0, 0, 1)`.
    FlatNormal = 2,   //<! `(0.5, 0.5, 1)`: an unperturbed tangent-space normal.
    Count = 3         //<! Number of fallbacks.
};

/// @brief Sentinel bindless heap index marking an unbound or unavailable descriptor slot.
inline constexpr UInt32 kInvalidBindlessIndex = 0xFFFFFFFFu;

/// @brief Renderer-side table mapping generational `TextureHandle`s to global bindless descriptor heap indices.
/// @details Bridges `GpuResourceManager`'s generational handles to the RHI bindless descriptor heap (set 5, binding 1
///          for sampled 2D textures):
///          - **Live & resident textures** map directly to the heap slot of the shader resource view the renderer
///            registered for them (`rhi::view::View::getBindlessHandle()`) on bindless-capable backends (Vulkan 1.2+
///            `descriptor_indexing`). That view covers only the resident mips, which clamps sampling to them.
///          - **Invalid, stale, or non-resident handles** (e.g. async placeholders whose mip tail has not retired yet)
///            resolve transparently to the requested `FallbackTexture`'s bindless slot.
///          - **Non-bindless backends (NullRHI):** assigns deterministic synthetic slot indices with frame-deferred
///            recycling so renderer and material-table unit tests exercise the exact same handle-to-index contract.
///          - **Revision counter:** `getRevision()` increments whenever any mapping changes, allowing the GPU material
///            table to stay completely idle on steady-state frames and re-pack immediately when a streamed texture
///            becomes resident or is replaced.
/// @note Not thread-safe: owned and mutated by `GpuResourceManager` on the render thread.
class GP_RENDERER_API BindlessTable final
{
public:
    /// @brief Constructs an empty bindless table with all fallback slots initially invalid.
    BindlessTable() noexcept = default;

    /// @brief Default destructor.
    ~BindlessTable() noexcept = default;

    BindlessTable(const BindlessTable&) = delete;
    BindlessTable& operator=(const BindlessTable&) = delete;
    BindlessTable(BindlessTable&&) = delete;
    BindlessTable& operator=(BindlessTable&&) = delete;

    /// @brief Registers or updates the bindless index for a live, resident `TextureHandle`.
    /// @details Reads `view->getBindlessHandle()` on bindless-capable backends. When the backend does not expose
    ///          bindless descriptors (such as `NullRHI`), allocates a deterministic synthetic slot index. Registering a
    ///          handle again (for example with a view over more resident mips) replaces its index and bumps the
    ///          revision.
    /// @note The table does not own `view`: the caller keeps it alive while the index can be read by the GPU.
    /// @param[in] handle Live texture handle to register.
    /// @param[in] view Shader resource view the shaders sample through this handle; must be non-null.
    /// @return Assigned bindless heap index, or `kInvalidBindlessIndex` if `handle` is invalid or `view` is null.
    UInt32 registerTexture(const TextureHandle handle, const rhi::view::ShaderResourceView* const view) noexcept;

    /// @brief Unregisters a texture handle so subsequent lookups fall back to `FallbackTexture`.
    /// @details Any synthetic slot assigned on non-bindless backends is deferred by `rdg::kMaxFramesInFlight` frames
    ///          before reuse. No-op for handles that are not currently registered.
    /// @param[in] handle Texture handle to remove.
    void unregisterTexture(const TextureHandle handle) noexcept;

    /// @brief Associates a built-in `FallbackTexture` kind with its registered `TextureHandle`.
    /// @param[in] fallback Fallback slot to bind.
    /// @param[in] handle Registered fallback texture handle.
    void setFallbackTexture(const FallbackTexture fallback, const TextureHandle handle) noexcept;

    /// @brief Advances the internal frame counter and recycles synthetic slots retired `rdg::kMaxFramesInFlight` ago.
    void advanceFrame() noexcept;

    /// @brief Resolves `handle` to its live bindless texture heap index, or `fallback`'s index if unregistered/stale.
    /// @param[in] handle Texture handle to resolve.
    /// @param[in] fallback Built-in fallback texture used when `handle` is invalid, stale, or not yet resident.
    /// @return Bindless heap index suitable for indexing `gBindlessTextures[]` in HLSL, or `0` if fallbacks are unset.
    [[nodiscard]] UInt32 getTextureIndex(const TextureHandle handle, const FallbackTexture fallback) const noexcept;

    /// @brief Resolves a `FallbackTexture` kind to its reserved bindless heap index.
    /// @param[in] fallback Fallback texture kind.
    /// @return Bindless heap index of the fallback texture, or `0` if not yet registered.
    [[nodiscard]] UInt32 getFallbackIndex(const FallbackTexture fallback) const noexcept;

    /// @brief Reports whether `handle` currently has a live, generation-matched entry in the table.
    /// @param[in] handle Texture handle to check.
    /// @return True when `handle` is registered with a valid bindless index.
    [[nodiscard]] bool isRegistered(const TextureHandle handle) const noexcept;

    /// @brief Returns the bindless sampler heap index of `sampler` when supported by the RHI backend.
    /// @param[in] sampler Sampler state to query; may be null.
    /// @return Bindless sampler index, or `kInvalidBindlessIndex` when null or unsupported.
    [[nodiscard]] static UInt32 getSamplerIndex(const rhi::pipeline::SamplerState* const sampler) noexcept;

    /// @brief Returns the monotonic revision incremented on every registration, update, or removal.
    /// @return Current table revision.
    [[nodiscard]] UInt64 getRevision() const noexcept;

    /// @brief Returns the number of currently registered live texture handles.
    /// @return Active registered texture count.
    [[nodiscard]] UInt32 getRegisteredTextureCount() const noexcept;

    /// @brief Returns the number of synthetic slots waiting for frames in flight to retire.
    /// @return Pending synthetic slot release count.
    [[nodiscard]] UInt32 getPendingSlotReleaseCount() const noexcept;

private:
    /// @brief Per-sparse-slot entry matching `TextureHandle::getIndex()`.
    struct SlotEntry
    {
        UInt32 generation{ 0u };
        UInt32 bindlessIndex{ kInvalidBindlessIndex };
        bool isSynthetic{ false };
        bool isOccupied{ false };
    };

    /// @brief Synthetic slot held until `rdg::kMaxFramesInFlight` frames have passed.
    struct PendingSyntheticFree
    {
        UInt64 retireFrame{ 0u };
        UInt32 slotIndex{ kInvalidBindlessIndex };
    };

    /// @brief Allocates a synthetic bindless index for non-bindless backends (NullRHI).
    /// @return Synthetic index.
    [[nodiscard]] UInt32 allocateSyntheticSlot() noexcept;

    /// @brief Queues a synthetic bindless index for deferred reuse.
    /// @param[in] slotIndex Synthetic index to recycle.
    void deferFreeSyntheticSlot(const UInt32 slotIndex) noexcept;

    gp::Vector<SlotEntry> m_entries{};
    gp::Vector<UInt32> m_freeSyntheticSlots{};
    gp::Vector<PendingSyntheticFree> m_pendingSyntheticFrees{};
    UInt32 m_fallbackIndices[static_cast<UInt32>(FallbackTexture::Count)]{ kInvalidBindlessIndex,
                                                                           kInvalidBindlessIndex,
                                                                           kInvalidBindlessIndex };
    UInt32 m_nextSyntheticSlot{ 0u };
    UInt32 m_registeredCount{ 0u };
    UInt64 m_revision{ 1u };
    UInt64 m_frameIndex{ 0u };
};

}   // namespace gp::renderer
