// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"      // IWYU pragma: keep
#include "containers/handles/SlotMap.hpp"
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "geometry/MeshLayout.hpp"
#include "materials/MaterialShaderManager.hpp"
#include "Renderer.hpp"
#include "resources/BindlessTable.hpp"
#include "resources/GeometryPool.hpp"
#include "resources/GpuUploader.hpp"
#include "resources/MaterialDesc.hpp"
#include "resources/MeshUploadDesc.hpp"
#include "resources/RenderResourceHandles.hpp"
#include "resources/Texture.hpp"
#include "resources/TextureUploadDesc.hpp"
#include "texture/TextureLayout.hpp"
#include "views/ShaderResourceView.hpp"   // IWYU pragma: keep
#include "virtualgeometry/streaming/GeometryPagePool.hpp"

namespace gp::renderer
{

class PageStreamingManager;

/// @brief Sentinel BVH node index indicating that a mesh has no uploaded Cluster DAG.
inline constexpr UInt32 kInvalidDagNodeIndex = 0xFFFFFFFFu;

/// @brief CPU copy of one Cluster DAG cluster's LOD range, kept so the CPU can pick a ray tracing cut without a
///        GPU readback (`ClusterRayTracing`).
/// @details A cluster belongs to the cut at mesh-space error `E` when `selfError <= E < parentError`: the same
///          test `ClusterDagTraverse.hlsl` runs per view with projected errors.
struct GpuMeshDagCluster
{
    Float32 selfError{ 0.0f };     ///< Error of the simplification that produced the cluster (0 for leaves).
    Float32 parentError{ 0.0f };   ///< Error of the coarser group built from the cluster's group.
    UInt16 lod0Section{ 0u };      ///< LOD 0 section with the cluster's material slot.
    UInt8 triangleCount{ 0u };     ///< Triangles in the cluster.
    UInt8 reserved{ 0u };          ///< Keeps the record 12 bytes.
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

    /// @brief Global index of the root `ClusterHierarchyNode` in `GeometryArena::ClusterNode`, or
    /// `kInvalidDagNodeIndex`.
    UInt32 dagRootNodeIndex{ kInvalidDagNodeIndex };

    /// @brief Number of `ClusterHierarchyNode` entries allocated for this mesh's Cluster DAG.
    UInt32 dagNodeCount{ 0u };

    /// @brief Number of `ClusterGroup` entries allocated for this mesh's Cluster DAG.
    UInt32 dagGroupCount{ 0u };

    /// @brief Global first cluster index in `GeometryArena::Meshlet` / `MeshletBounds` / `ClusterSourceGroup`.
    UInt32 dagClusterOffset{ rendercore::kInvalidStreamOffset };

    /// @brief Number of DAG clusters across all levels allocated for this mesh.
    UInt32 dagClusterCount{ 0u };

    /// @brief Per-cluster LOD range and section, `dagClusterCount` entries (empty without a DAG).
    gp::Vector<GpuMeshDagCluster> dagClusters{};

    /// @brief True once GPU buffers are uploaded and retired; false while placeholder or upload is in flight.
    bool ready{ true };

    /// @brief Reports whether this mesh has a resident Cluster DAG ready for continuous LOD traversal.
    /// @return True when root node, node count, and group count are all valid.
    [[nodiscard]] bool hasClusterDag() const noexcept
    {
        return dagRootNodeIndex != kInvalidDagNodeIndex && dagNodeCount > 0u && dagGroupCount > 0u &&
               dagClusterCount > 0u;
    }
};

/// @brief Sentinel mip index indicating that no mip of a texture is resident on the GPU yet.
inline constexpr UInt32 kInvalidMipIndex = 0xFFFFFFFFu;

/// @brief A texture owned by the renderer.
struct GpuTexture
{
    /// @brief Shape and format, as uploaded.
    rendercore::TextureLayoutHeader layout{};

    /// @brief The RHI texture, created with every mip of `layout`.
    rhi::resource::TextureRef texture{};

    /// @brief Finest (lowest-index) mip currently resident on the GPU, or `kInvalidMipIndex` if none is resident yet.
    UInt32 minResidentMip{ kInvalidMipIndex };

    /// @brief View over mips `[minResidentMip, mipCount)`, registered in the `BindlessTable` for this texture.
    /// @details Clamps sampling to resident mips: mips that have not streamed in hold undefined texels, and a view
    ///          that starts at `minResidentMip` makes them unreachable without a per-sample `MinLod` in every shader.
    ///          Null until a mip is resident.
    rhi::view::ShaderResourceViewRef residentView{};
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

    /// @brief Allocates a placeholder mesh handle that resolves to the empty mesh until populated and marked ready.
    /// @return A live placeholder mesh handle.
    [[nodiscard]] MeshHandle createPlaceholderMesh() noexcept;

    /// @brief Validates `desc`, allocates geometry pool ranges for `handle`, and enqueues buffered uploads into
    ///        `uploader`. The handle continues resolving to the empty mesh until `setMeshReady(handle, true)`.
    /// @param[in] handle Placeholder mesh handle returned by `createPlaceholderMesh()`.
    /// @param[in] desc Cooked mesh upload description.
    /// @param[in,out] uploader Budgeted GPU uploader receiving the stream buffer slices.
    /// @param[in] onComplete Optional callback invoked when the final stream upload retires.
    /// @param[in] userData Opaque context forwarded to `onComplete`.
    /// @return Upload ticket on success, or `kInvalidUploadTicket` if malformed, stale, or pool full.
    [[nodiscard]] UploadTicket populateMesh(
        const MeshHandle handle,
        const MeshUploadDesc& desc,
        GpuUploader& uploader,
        const UploadCompleteFn onComplete = nullptr,
        void* const userData = nullptr
    ) noexcept;

    /// @brief Marks a mesh handle ready (or not ready) for rendering.
    /// @param[in] handle Target mesh handle.
    /// @param[in] ready True once its GPU upload frame has retired.
    void setMeshReady(const MeshHandle handle, const bool ready) noexcept;

    /// @brief Allocates a placeholder texture handle that resolves to fallbacks until its mip tail retires.
    /// @return A live placeholder texture handle.
    [[nodiscard]] TextureHandle createPlaceholderTexture() noexcept;

    /// @brief Creates the RHI texture for placeholder `handle` and enqueues its mips tail-first into `uploader`.
    /// @param[in] handle Placeholder texture handle returned by `createPlaceholderTexture()`.
    /// @param[in] desc Cooked texture layout and mip byte views.
    /// @param[in,out] uploader Budgeted GPU uploader receiving the mips tail-first.
    /// @param[in] onComplete Optional callback invoked when the finest mip retires.
    /// @param[in] userData Opaque context forwarded to `onComplete`.
    /// @return Upload ticket on success, or `kInvalidUploadTicket` if malformed or stale.
    [[nodiscard]] UploadTicket populateTexture(
        const TextureHandle handle,
        const TextureUploadDesc& desc,
        GpuUploader& uploader,
        const UploadCompleteFn onComplete = nullptr,
        void* const userData = nullptr
    ) noexcept;

    /// @brief Allocates a placeholder material handle initialized to `MaterialDesc{}` (default fallbacks).
    /// @return A live placeholder material handle.
    [[nodiscard]] MaterialHandle createPlaceholderMaterial() noexcept;

    /// @brief Updates an existing material handle in place once its cooked material blob finishes loading.
    /// @param[in] handle Target material handle.
    /// @param[in] desc Loaded material parameters and texture handles.
    /// @return True if updated, false if `handle` is stale or the default material.
    bool updateMaterial(const MaterialHandle handle, const MaterialDesc& desc) noexcept;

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

    /// @brief Returns the full `GpuTexture` record for a live handle, or `nullptr` if stale or invalid.
    /// @param[in] handle Texture handle to inspect.
    /// @return Pointer to the live record, or `nullptr`.
    [[nodiscard]] const GpuTexture* getTextureRecord(const TextureHandle handle) const noexcept;

    /// @brief Returns the finest (lowest-index) mip currently resident on the GPU for `handle`.
    /// @param[in] handle Texture handle to query.
    /// @return Resident mip index in `[0, mipCount - 1]`, or `kInvalidMipIndex` if stale or no mip is resident.
    [[nodiscard]] UInt32 getTextureMinResidentMip(const TextureHandle handle) const noexcept;

    /// @brief Updates the finest resident mip index of `handle` after a streamed mip's upload frame retires.
    /// @param[in] handle Target texture handle.
    /// @param[in] minResidentMip New minimum resident mip index (`< layout.mipCount`).
    void setTextureMinResidentMip(const TextureHandle handle, const UInt32 minResidentMip) noexcept;

    /// @brief Returns the material, or the default material for a stale or invalid handle.
    /// @param[in] handle Material to read.
    /// @return The material; valid until the next `create*`, `release` or `advanceFrame` call.
    [[nodiscard]] const MaterialDesc& getMaterial(const MaterialHandle handle) const noexcept;

    /// @brief Returns the GPU material table slot index of `handle`, or `0` (default material) for stale/invalid.
    /// @param[in] handle Material handle to resolve.
    /// @return Zero-based index into `GpuMaterial[]`.
    [[nodiscard]] UInt32 getMaterialIndex(const MaterialHandle handle) const noexcept;

    /// @brief Returns the high-water slot count of the GPU material table (always at least `1` for the default slot).
    /// @return Number of `GpuMaterial` slots covering every live material.
    [[nodiscard]] UInt32 getMaterialSlotCount() const noexcept;

    /// @brief Returns the monotonic revision incremented whenever a mesh is created, marked ready, replaced, or
    ///        released.
    /// @details Allows `GpuScene` to stay on the fast `RenderScene::collectDirtyRanges` path during steady-state frames
    ///          and resync immediately when an async-streamed mesh finishes uploading.
    /// @return Monotonic mesh revision counter.
    [[nodiscard]] UInt64 getMeshRevision() const noexcept;

    /// @brief Returns the combined revision of material edits and `BindlessTable` texture changes.
    /// @details Steady-state frames observe an unchanged revision and skip re-packing/uploading the GPU material table.
    /// @return Monotonic revision counter.
    [[nodiscard]] UInt64 getMaterialTableRevision() const noexcept;

    /// @brief Packs a `MaterialDesc` into its 128-byte AoS `GpuMaterial` representation using `BindlessTable`.
    /// @param[in] desc Material parameters and texture handles.
    /// @return Packed GPU material ready for upload.
    [[nodiscard]] GpuMaterial packMaterial(const MaterialDesc& desc) const noexcept;

    /// @brief Copies every live material packed into `outMaterials[gpuSlot]`, filling unused slots with the default.
    /// @param[out] outMaterials Destination array of at least `min(getMaterialSlotCount(), maxCount)` entries.
    /// @param[in] maxCount Maximum number of entries to write.
    /// @return Number of entries written.
    UInt32 copyGpuMaterials(GpuMaterial* const outMaterials, const UInt32 maxCount) const noexcept;

    /// @brief Packs every compiled material's parameter block after the parameter collection, for
    /// `gMaterialParameters`.
    /// @details Layout (bytes): `[0, kMaterialCollectionVectorCount * 16)` the collection, then one block per material
    ///          with a compiled shader (`getMaterialParameterBlockBytes`: vectors, then bindless indices). Each such
    ///          material's `reserved[0]` receives its block offset. Texture parameters resolve through `BindlessTable`
    ///          with the layout's fallback, like the fixed-function textures.
    /// @param[in,out] materials Table filled by `copyGpuMaterials`.
    /// @param[in] count Entries in `materials`.
    /// @param[out] outWords Receives the buffer contents as 32-bit words.
    void packMaterialParameters(
        GpuMaterial* const materials, const UInt32 count, gp::Vector<UInt32>& outWords
    ) const noexcept;

    /// @brief Sets one parameter of a material instance by name (the dynamic instance path): no shader recompiles.
    /// @param[in] handle Material.
    /// @param[in] name Scalar or vector parameter of its compiled shader.
    /// @param[in] value New value (a scalar reads `value[0]`).
    /// @return False for a stale handle, a material without a compiled shader, or an unknown name.
    bool setMaterialParameter(
        const MaterialHandle handle, const gp::StringView name, const Float32 (&value)[4]
    ) noexcept;

    /// @brief Sets one texture parameter of a material instance by name.
    /// @param[in] handle Material.
    /// @param[in] name Texture parameter of its compiled shader.
    /// @param[in] texture New texture; an invalid handle reads the parameter's fallback.
    /// @return False for a stale handle, a material without a compiled shader, or an unknown name.
    bool setMaterialTextureParameter(
        const MaterialHandle handle, const gp::StringView name, const TextureHandle texture
    ) noexcept;

    /// @brief Sets one vector of the global material parameter collection (read by `CollectionParameter` nodes).
    /// @param[in] slot Collection slot, below `rendercore::kMaterialCollectionVectorCount`.
    /// @param[in] value New value.
    /// @return False for a slot out of range.
    bool setMaterialCollectionVector(const UInt32 slot, const Float32 (&value)[4]) noexcept;

    /// @brief Returns the compiled material shaders (parents) the materials reference.
    /// @return The manager.
    [[nodiscard]] MaterialShaderManager& getMaterialShaders() noexcept;

    /// @brief Returns the compiled material shaders (parents) the materials reference.
    /// @return The manager.
    [[nodiscard]] const MaterialShaderManager& getMaterialShaders() const noexcept;

    /// @brief Returns the renderer's bindless texture table (`TextureHandle` -> bindless heap index).
    /// @return Const reference to `BindlessTable`.
    [[nodiscard]] const BindlessTable& getBindlessTable() const noexcept;

    /// @brief Resolves `handle` to its live bindless texture heap index, or `fallback`'s index if unregistered/stale.
    /// @param[in] handle Texture handle to resolve.
    /// @param[in] fallback Built-in fallback texture used when `handle` is invalid, stale, or not yet resident.
    /// @return Bindless heap index suitable for indexing `gBindlessTextures[]` in HLSL.
    [[nodiscard]] UInt32
        getTextureBindlessIndex(const TextureHandle handle, const FallbackTexture fallback) const noexcept;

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

    /// @brief Returns the geometry pool for writers outside the uploads (the ray tracing cuts' `Index32` ranges).
    /// @return The pool.
    [[nodiscard]] GeometryPool& getGeometryPool() noexcept;

    /// @brief Returns the virtual geometry page pool (`GeometryPagePool`) storing resident `<= 128 KiB` cluster pages.
    /// @return Mutable reference to the page pool.
    [[nodiscard]] GeometryPagePool& getPagePool() noexcept;

    /// @brief Returns the virtual geometry page pool (`GeometryPagePool`) for read-only pass binding.
    /// @return Const reference to the page pool.
    [[nodiscard]] const GeometryPagePool& getPagePool() const noexcept;

    /// @brief Registers a non-owning `PageStreamingManager` (owned by `RenderAssetBridge`) so render passes can bind
    ///        its active GPU feedback ring buffer. Pass `nullptr` before destroying the manager.
    /// @param[in] manager Active streaming manager, or `nullptr`.
    void setPageStreamingManager(PageStreamingManager* const manager) noexcept;

    /// @brief Returns the registered `PageStreamingManager`, or `nullptr` if virtual page streaming is not active.
    /// @return Non-owning pointer to the active streaming manager.
    [[nodiscard]] PageStreamingManager* getPageStreamingManager() const noexcept;

    /// @brief Returns the number of released resources still waiting for the frames in flight.
    /// @return Pending release count.
    [[nodiscard]] UInt32 getPendingReleaseCount() const noexcept;

private:
    /// @brief Sentinel indicating a `PendingRelease` does not carry a material table slot.
    static constexpr UInt32 kInvalidMaterialSlot = 0xFFFFFFFFu;

    /// @brief Stored material description paired with its stable GPU material table slot index.
    struct MaterialRecord
    {
        MaterialDesc desc{};
        UInt32 gpuSlot{ 0u };
    };

    /// @brief GPU memory kept alive until no frame in flight can read it.
    struct PendingRelease
    {
        UInt64 retireFrame{ 0u };                      //<! `m_frameIndex` value at which it is destroyed.
        GeometryAllocation geometry{};                 //<! Ranges to give back to the pool (invalid for a texture).
        rhi::resource::TextureRef texture{};           //<! Texture to drop (null for a mesh).
        rhi::view::ShaderResourceViewRef view{};       //<! Resident-mip view whose bindless slot frames may still read.
        UInt32 materialSlot{ kInvalidMaterialSlot };   //<! GPU material table slot to recycle after frames in flight.
    };

    /// @brief Allocates a GPU material table slot, reusing a retired slot when available.
    /// @return Zero-based material table slot index.
    [[nodiscard]] UInt32 allocateMaterialSlot() noexcept;

    /// @brief Rebuilds the resident-mip view of `texture` and points its bindless slot at it.
    /// @details Called whenever `minResidentMip` moves to a finer mip. The previous view is kept alive for
    ///          `rdg::kMaxFramesInFlight` frames, because a frame in flight may still sample through its descriptor.
    /// @param[in] handle Handle of `texture`.
    /// @param[in,out] texture Record with a valid RHI texture and a resident `minResidentMip`; receives the new view.
    void updateResidentView(const TextureHandle handle, GpuTexture& texture) noexcept;

    /// @brief Defers the release of a texture and its resident view until no frame in flight can read them.
    /// @param[in,out] texture Record whose RHI texture and view are moved out; both are null on return.
    void deferTextureRelease(GpuTexture& texture) noexcept;

    /// @brief Returns true if `handle` names a fallback texture.
    [[nodiscard]] bool isFallbackTexture(const TextureHandle handle) const noexcept;

    GeometryPool m_geometryPool;
    GeometryPagePool m_pagePool{};
    PageStreamingManager* m_pageStreamingManager{ nullptr };
    BindlessTable m_bindlessTable{};
    MaterialShaderManager m_materialShaders{};
    Float32 m_materialCollection[rendercore::kMaterialCollectionVectorCount][4]{};
    gp::SlotMap<GpuMesh, MeshTag> m_meshes{};
    gp::SlotMap<GpuTexture, TextureTag> m_textures{};
    gp::SlotMap<MaterialRecord, MaterialTag> m_materials{};
    gp::Vector<UInt32> m_freeMaterialSlots{};
    gp::Vector<PendingRelease> m_pendingReleases{};
    TextureHandle m_fallbackTextures[static_cast<UInt32>(FallbackTexture::Count)]{};
    MeshHandle m_emptyMesh{};
    MaterialHandle m_defaultMaterial{};
    UInt32 m_nextMaterialSlot{ 0u };
    UInt64 m_meshRevision{ 1u };
    UInt64 m_materialRevision{ 1u };
    UInt64 m_frameIndex{ 0u };
};

}   // namespace gp::renderer
