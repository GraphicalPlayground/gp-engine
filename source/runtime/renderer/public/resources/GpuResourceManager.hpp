// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"      // IWYU pragma: keep
#include "containers/handles/SlotMap.hpp"
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "geometry/MeshLayout.hpp"
#include "Renderer.hpp"
#include "resources/GeometryPool.hpp"
#include "resources/MaterialDesc.hpp"
#include "resources/MeshUploadDesc.hpp"
#include "resources/RenderResourceHandles.hpp"
#include "resources/Texture.hpp"
#include "resources/TextureUploadDesc.hpp"
#include "texture/TextureLayout.hpp"

namespace gp::renderer
{

/// @brief Built-in 1x1 textures a missing or released texture handle resolves to.
enum class FallbackTexture : UInt8
{
    White = 0,        //<! `(1, 1, 1, 1)`: base color, occlusion, metallic-roughness, emissive.
    Black = 1,        //<! `(0, 0, 0, 1)`.
    FlatNormal = 2,   //<! `(0.5, 0.5, 1)`: an unperturbed tangent-space normal.
    Count = 3         //<! Number of fallbacks.
};

/// @brief A mesh resident in the `GeometryPool`, plus the tables draws read on the CPU.
struct GpuMesh
{
    /// @brief Counts, bounds, index format and stream mask, as uploaded.
    rendercore::MeshLayoutHeader layout{};

    /// @brief Ranges in the geometry pool; its `streamTable` is what shaders read. Invalid for the empty mesh.
    GeometryAllocation geometry{};

    /// @brief LODs, LOD 0 first.
    gp::Vector<rendercore::MeshLod> lods{};

    /// @brief Sections of every LOD.
    gp::Vector<rendercore::MeshSection> sections{};
};

/// @brief A texture owned by the renderer.
struct GpuTexture
{
    /// @brief Shape and format, as uploaded.
    rendercore::TextureLayoutHeader layout{};

    /// @brief The RHI texture, created with every mip of `layout`.
    rhi::resource::TextureRef texture{};
};

/// @brief Owner of every GPU mesh, texture and material, handed out as generational handles (ADR-0064 R2).
/// @details
///   - **Upload:** synchronous for now: `create*` copies the caller's byte views through the immediate command list
///     before returning, so the views can die right after the call.
///   - **Fallbacks:** created up front (white, black, flat-normal textures, a default material, an empty mesh). A
///     stale or invalid handle resolves to one, so a draw never touches a destroyed resource and an asset can be drawn
///     before it has streamed in.
///   - **Deferred release:** `release` invalidates the handle at once (generation bump), but the GPU memory behind it
///     (geometry ranges, texture) is kept until `rdg::kMaxFramesInFlight` more `advanceFrame` calls, when no frame
///     recorded before the release can still be reading it.
/// @note Not thread-safe: owned and driven by the render thread. Needs an initialized RHI for its whole lifetime.
class GP_RENDERER_API GpuResourceManager final
{
public:
    /// @brief Creates the geometry pool and the fallback resources.
    /// @param[in] geometryPoolDesc Capacities of the geometry pool.
    explicit GpuResourceManager(const GeometryPoolDesc& geometryPoolDesc = {}) noexcept;

    /// @brief Releases everything at once; the caller has drained the GPU first.
    ~GpuResourceManager() noexcept;

    /// @brief Copying and moving are disabled: handles belong to exactly one manager.
    GpuResourceManager(const GpuResourceManager&) = delete;
    GpuResourceManager& operator=(const GpuResourceManager&) = delete;
    GpuResourceManager(GpuResourceManager&&) = delete;
    GpuResourceManager& operator=(GpuResourceManager&&) = delete;

    /// @brief Validates a cooked mesh, sub-allocates it in the geometry pool and uploads every stream.
    /// @details Validation is the trust boundary for cooked bytes: every view's size must match `desc.layout`, absent
    ///          streams must be empty, and every LOD and section range must lie inside the mesh.
    /// @param[in] desc Byte views of the mesh.
    /// @return A new handle, or an invalid handle if the mesh is malformed or the pool is full.
    [[nodiscard]] MeshHandle createMesh(const MeshUploadDesc& desc) noexcept;

    /// @brief Validates a cooked texture, creates it with every mip, and uploads the mips present in `desc`.
    /// @param[in] desc Layout and per-mip byte views (empty = streamed in later with `uploadTextureMip`).
    /// @return A new handle, or an invalid handle if the texture is malformed or unsupported.
    [[nodiscard]] TextureHandle createTexture(const TextureUploadDesc& desc) noexcept;

    /// @brief Uploads one mip of an existing texture (mip streaming).
    /// @param[in] handle Target texture.
    /// @param[in] mipIndex Mip to replace.
    /// @param[in] bytes Tightly packed mip, exactly `computeMipByteSize(layout, mipIndex)` bytes.
    /// @return True if uploaded; false for a stale handle, an out-of-range mip or a wrong size.
    [[nodiscard]] bool uploadTextureMip(
        const TextureHandle handle, const UInt32 mipIndex, const gp::ConstVectorView<UInt8> bytes
    ) noexcept;

    /// @brief Registers a material.
    /// @param[in] desc Texture handles and factors; invalid texture handles resolve to fallbacks when read.
    /// @return A new handle.
    [[nodiscard]] MaterialHandle createMaterial(const MaterialDesc& desc) noexcept;

    /// @brief Invalidates a mesh handle now and frees its geometry after the frames in flight. No effect on a stale
    ///        handle or the empty mesh.
    /// @param[in] handle Mesh to release.
    void release(const MeshHandle handle) noexcept;

    /// @brief Invalidates a texture handle now and destroys the texture after the frames in flight. No effect on a
    ///        stale handle or a fallback.
    /// @param[in] handle Texture to release.
    void release(const TextureHandle handle) noexcept;

    /// @brief Invalidates a material handle. No effect on a stale handle or the default material.
    /// @param[in] handle Material to release.
    void release(const MaterialHandle handle) noexcept;

    /// @brief Ends a frame: resources released `rdg::kMaxFramesInFlight` calls ago are destroyed.
    /// @note Call once per frame, after the frame's commands have been submitted.
    void advanceFrame() noexcept;

    /// @brief Returns a mesh, or the empty mesh for a stale or invalid handle.
    /// @param[in] handle Mesh to read.
    /// @return The mesh; valid until the next `create*`, `release` or `advanceFrame` call.
    [[nodiscard]] const GpuMesh& getMesh(const MeshHandle handle) const noexcept;

    /// @brief Returns a texture, or `fallback` for a stale or invalid handle.
    /// @param[in] handle Texture to read.
    /// @param[in] fallback Texture returned instead when `handle` is not live.
    /// @return The RHI texture; never null while the manager lives.
    [[nodiscard]] rhi::resource::Texture*
        getTexture(const TextureHandle handle, const FallbackTexture fallback) const noexcept;

    /// @brief Returns a material, or the default material for a stale or invalid handle.
    /// @param[in] handle Material to read.
    /// @return The material; valid until the next `create*`, `release` or `advanceFrame` call.
    [[nodiscard]] const MaterialDesc& getMaterial(const MaterialHandle handle) const noexcept;

    /// @brief Returns the handle of a fallback texture.
    /// @param[in] fallback Fallback to query.
    /// @return Its handle; always live.
    [[nodiscard]] TextureHandle getFallbackTexture(const FallbackTexture fallback) const noexcept;

    /// @brief Returns the handle of the empty mesh (no geometry, draws nothing).
    /// @return Its handle; always live.
    [[nodiscard]] MeshHandle getEmptyMesh() const noexcept;

    /// @brief Returns the handle of the default material (`MaterialDesc{}`).
    /// @return Its handle; always live.
    [[nodiscard]] MaterialHandle getDefaultMaterial() const noexcept;

    /// @brief Returns the geometry pool every mesh lives in (bound once by every geometry pass).
    /// @return The pool.
    [[nodiscard]] const GeometryPool& getGeometryPool() const noexcept;

    /// @brief Returns the number of released resources still waiting for the frames in flight.
    /// @return Pending release count.
    [[nodiscard]] UInt32 getPendingReleaseCount() const noexcept;

private:
    /// @brief GPU memory kept alive until no frame in flight can read it.
    struct PendingRelease
    {
        UInt64 retireFrame{ 0u };              //<! `m_frameIndex` value at which it is destroyed.
        GeometryAllocation geometry{};         //<! Ranges to give back to the pool (invalid for a texture).
        rhi::resource::TextureRef texture{};   //<! Texture to drop (null for a mesh).
    };

    /// @brief Returns true if `handle` names a fallback texture.
    [[nodiscard]] bool isFallbackTexture(const TextureHandle handle) const noexcept;

    GeometryPool m_geometryPool;
    gp::SlotMap<GpuMesh, MeshTag> m_meshes{};
    gp::SlotMap<GpuTexture, TextureTag> m_textures{};
    gp::SlotMap<MaterialDesc, MaterialTag> m_materials{};
    gp::Vector<PendingRelease> m_pendingReleases{};
    TextureHandle m_fallbackTextures[static_cast<UInt32>(FallbackTexture::Count)]{};
    MeshHandle m_emptyMesh{};
    MaterialHandle m_defaultMaterial{};
    UInt64 m_frameIndex{ 0u };
};

}   // namespace gp::renderer
