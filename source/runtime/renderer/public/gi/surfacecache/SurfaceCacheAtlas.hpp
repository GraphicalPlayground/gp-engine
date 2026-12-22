// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"      // IWYU pragma: keep
#include "containers/maps/Map.hpp"
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "gi/GiSceneData.hpp"
#include "gi/surfacecache/SurfaceCacheTypes.hpp"
#include "maths/matrix/Matrix3x4.hpp"
#include "maths/vector/Vector3.hpp"
#include "memory/pointers/RefCountedPtr.hpp"   // IWYU pragma: keep
#include "Renderer.hpp"
#include "resources/Buffer.hpp"
#include "resources/Texture.hpp"

namespace gp::rhi::command
{
class CommandListImmediate;
}   // namespace gp::rhi::command

namespace gp::renderer
{

/// @brief Persistent surface-cache card atlas (albedo, normal, emissive, depth) with LRU page allocation,
///        surface-cache feedback priority boosting, and strictly budgeted multi-view VG capture job generation.
/// @details Owns four persistent `Texture2D` physical atlases (`Albedo`, `Normal`, `Emissive`, `Depth`) subdivided
///          into `pageSize x pageSize` tiles. Each scene instance's cooked `ChunkType::SurfaceCards` (`<= 6` axis-
///          aligned cards) expands into world-space cards tracked in `m_cards`. On each frame:
///          1. `processFeedback()` ingests GPU feedback requests and boosts requested cards' priority and LRU recency.
///          2. `selectCaptureJobs()` sorts dirty/evicted cards by priority, allocates physical pages (with LRU
///             eviction when full), and emits `SurfaceCacheCaptureJob`s carrying P3.1 `rendercore::PackedView`s while
///             strictly honoring `maxCapturedTilesPerFrame` and `maxCapturedTexelsPerFrame`.
///          3. `syncCardsToGpu()` uploads the `StructuredBuffer<SurfaceCacheCardGpu>` table for shaders.
/// @note Render thread only. Not copyable or movable.
class GP_RENDERER_API SurfaceCacheAtlas final
{
public:
    /// @brief Constructs an uninitialized surface cache atlas with `desc`.
    /// @param[in] desc Atlas dimensions, tile size, and per-frame capture budgets.
    explicit SurfaceCacheAtlas(const SurfaceCacheAtlasDesc& desc = {}) noexcept;

    /// @brief Releases all owned GPU textures and buffers.
    ~SurfaceCacheAtlas() noexcept;

    SurfaceCacheAtlas(const SurfaceCacheAtlas&) = delete;
    SurfaceCacheAtlas& operator=(const SurfaceCacheAtlas&) = delete;
    SurfaceCacheAtlas(SurfaceCacheAtlas&&) = delete;
    SurfaceCacheAtlas& operator=(SurfaceCacheAtlas&&) = delete;

    /// @brief Lazily allocates the physical card atlas textures (`Albedo`, `Normal`, `Emissive`, `Depth`,
    ///        `DirectLighting`, `IndirectLighting`, `FinalLighting`).
    /// @return True when all 7 atlas textures exist.
    [[nodiscard]] bool initialize() noexcept;

    /// @brief Expands cooked `ChunkType::SurfaceCards` for `instanceKey` into world-space cards marked dirty.
    /// @param[in] instanceKey Unique instance identifier.
    /// @param[in] worldFromLocal Instance world transform.
    /// @param[in] cardsChunk Raw `ChunkType::SurfaceCards` bytes (validated via `rendercore::isValidMeshCardsChunk`).
    /// @return Number of cards added (`0` if the chunk is invalid).
    [[nodiscard]] UInt32 addInstanceCards(
        UInt32 instanceKey, const math::Matrix3x4F& worldFromLocal, gp::ConstVectorView<UInt8> cardsChunk
    ) noexcept;

    /// @brief Registers 6 axis-aligned world-space box cards for `instanceKey` around `(worldCenter, halfExtent)`.
    /// @details Fallback card generator for runtime instances whose cooked mesh has no `ChunkType::SurfaceCards` chunk.
    /// @param[in] instanceKey Unique instance identifier.
    /// @param[in] worldCenter World-space bounding center.
    /// @param[in] halfExtent World-space bounding half-extent (clamped to `>= 0.25` m).
    /// @return Number of cards added (`6` on success).
    [[nodiscard]] UInt32
        addInstanceBoxCards(UInt32 instanceKey, const math::Vector3F& worldCenter, Float32 halfExtent) noexcept;

    /// @brief Returns true when `instanceKey` already has registered cards in this atlas.
    /// @param[in] instanceKey Unique instance identifier.
    /// @return True if registered.
    [[nodiscard]] bool hasInstanceCards(UInt32 instanceKey) const noexcept;

    /// @brief Removes all cards belonging to `instanceKey` and returns their physical atlas pages to the free list.
    /// @param[in] instanceKey Instance identifier previously passed to `addInstanceCards()`.
    void removeInstanceCards(UInt32 instanceKey) noexcept;

    /// @brief Picks the instances that deserve cards and removes the cards of every other instance.
    /// @details Ranks by distance to the bounding sphere. A current owner counts 25% closer, so two instances at
    /// similar
    ///          distances do not swap cards, and recapture, each time the camera moves a little.
    /// @note Skips instances whose sphere holds the camera: those are street-sized meshes, too sparse for a 128-texel
    ///       tile. shortcut: they get no cards at all, split them into several cooked cards to cover them.
    /// @param[in] instances Instances of the scene; their `handle.index` is the instance key.
    /// @param[in] viewPosition World-space camera position.
    /// @param[in] maxOwners Most instances that may own cards.
    /// @param[out] outOwners Receives indices into `instances`, nearest first.
    void selectOwners(
        gp::ConstVectorView<GiInstanceRecord> instances,
        const math::Vector3F& viewPosition,
        UInt32 maxOwners,
        gp::Vector<UInt32>& outOwners
    ) noexcept;

    /// @brief Marks every card owned by `instanceKey` dirty so it is re-captured under the per-frame budget.
    /// @param[in] instanceKey Instance identifier.
    void invalidateInstanceCards(UInt32 instanceKey) noexcept;

    /// @brief Marks every live card dirty: a material, texture or material shader change can touch any of them.
    void invalidateAllCards() noexcept;

    /// @brief Ingests GPU surface-cache feedback requests, boosting card priority and refreshing LRU recency.
    /// @param[in] entries Feedback entries read back from the GPU.
    /// @param[in] frameIndex Current render-graph frame index.
    void processFeedback(gp::ConstVectorView<SurfaceCacheFeedbackEntry> entries, UInt64 frameIndex) noexcept;

    /// @brief Selects up to `maxCapturedTilesPerFrame` / `maxCapturedTexelsPerFrame` highest-priority dirty cards,
    ///        allocates physical atlas pages (evicting LRU pages when full), and emits P3.1 multi-view `PackedView`
    ///        capture jobs.
    /// @param[in] focusPosition World-space focus point (camera position) for distance-based prioritization.
    /// @param[in] frameIndex Current render-graph frame index.
    /// @param[out] outJobs Receives the budgeted capture jobs (cleared first).
    void selectCaptureJobs(
        const math::Vector3F& focusPosition, UInt64 frameIndex, gp::Vector<SurfaceCacheCaptureJob>& outJobs
    ) noexcept;

    /// @brief Uploads dirty `SurfaceCacheCardGpu` descriptors to the GPU structured buffer.
    /// @param[in,out] cmdList Immediate command list receiving the buffer upload.
    /// @return True when the GPU cards buffer is valid and up to date.
    [[nodiscard]] bool syncCardsToGpu(rhi::command::CommandListImmediate& cmdList) noexcept;

    /// @brief Releases all atlas textures, the GPU cards buffer, and all CPU card/page tables.
    void release() noexcept;

    /// @brief Enumerates all currently resident cards for batched direct-lighting and radiosity dispatches.
    /// @param[out] outDispatches Receives one entry per resident card (cleared first).
    void gatherResidentCardDispatches(gp::Vector<SurfaceCacheResidentCardDispatch>& outDispatches) const noexcept;

    /// @brief Returns the active atlas configuration.
    /// @return Const reference to `SurfaceCacheAtlasDesc`.
    [[nodiscard]] const SurfaceCacheAtlasDesc& getDesc() const noexcept;

    /// @brief Returns the latest surface cache telemetry snapshot.
    /// @return `SurfaceCacheStats` copy.
    [[nodiscard]] SurfaceCacheStats getStats() const noexcept;

    /// @brief Returns the Albedo atlas texture (`R8G8B8A8_UNorm`), or null before `initialize()`.
    [[nodiscard]] rhi::resource::Texture* getAlbedoAtlas() const noexcept;

    /// @brief Returns the Normal atlas texture (`R8G8B8A8_UNorm`), or null before `initialize()`.
    [[nodiscard]] rhi::resource::Texture* getNormalAtlas() const noexcept;

    /// @brief Returns the Emissive atlas texture (`R16G16B16A16_Float`), or null before `initialize()`.
    [[nodiscard]] rhi::resource::Texture* getEmissiveAtlas() const noexcept;

    /// @brief Returns the Depth atlas texture (`R16_UNorm`), or null before `initialize()`.
    [[nodiscard]] rhi::resource::Texture* getDepthAtlas() const noexcept;

    /// @brief Returns the DirectLighting atlas texture (`R16G16B16A16_Float`), or null before `initialize()`.
    [[nodiscard]] rhi::resource::Texture* getDirectLightingAtlas() const noexcept;

    /// @brief Returns the IndirectLighting (radiosity) atlas texture (`R16G16B16A16_Float`), or null before
    ///        `initialize()`.
    [[nodiscard]] rhi::resource::Texture* getIndirectLightingAtlas() const noexcept;

    /// @brief Returns the FinalLighting (`Direct + Indirect + Emissive`) atlas texture (`R16G16B16A16_Float`), or
    ///        null before `initialize()`.
    [[nodiscard]] rhi::resource::Texture* getFinalLightingAtlas() const noexcept;

    /// @brief Returns the GPU `StructuredBuffer<SurfaceCacheCardGpu>`, or null before `syncCardsToGpu()`.
    [[nodiscard]] rhi::resource::Buffer* getCardsGpuBuffer() const noexcept;

    /// @brief Returns the CPU mirror of all card slots (`[0, count)`).
    [[nodiscard]] gp::ConstVectorView<SurfaceCacheCardGpu> getCardsGpuData() const noexcept;

private:
    struct CardState
    {
        UInt32 instanceKey{ 0u };
        UInt32 pageSlot{ kInvalidSurfaceCachePage };
        UInt64 lastUsedFrame{ 0ULL };
        Float32 feedbackPriorityBoost{ 0.0f };
        Float32 surfaceAreaWeight{ 1.0f };
        bool isLive{ false };
        bool needsCapture{ false };
    };

    struct PageState
    {
        UInt32 ownerCardId{ kInvalidSurfaceCardId };
        UInt64 lastUsedFrame{ 0ULL };
    };

    /// @brief Allocates a physical atlas page slot (reusing free slots first, else evicting the oldest LRU page).
    /// @param[in] cardId Card claiming the page.
    /// @param[in] frameIndex Current frame index.
    /// @param[in,out] outEvictedCount Incremented when an LRU eviction occurred.
    /// @return Physical page slot index, or `kInvalidSurfaceCachePage` if capacity is 0.
    [[nodiscard]] UInt32 allocatePage(UInt32 cardId, UInt64 frameIndex, UInt32& outEvictedCount) noexcept;

    /// @brief Builds a P3.1 orthographic Reverse-Z `rendercore::PackedView` for `card`.
    /// @param[in] card World-space card descriptor.
    /// @param[in] resolution Tile edge resolution in texels.
    /// @return Populated `rendercore::PackedView`.
    [[nodiscard]] static rendercore::PackedView
        buildCardPackedView(const SurfaceCacheCardGpu& card, UInt32 resolution) noexcept;

    SurfaceCacheAtlasDesc m_desc{};
    UInt32 m_pagesX{ 0u };
    UInt32 m_pagesY{ 0u };
    UInt32 m_maxPages{ 0u };

    gp::Vector<CardState> m_cards{};
    gp::Vector<SurfaceCacheCardGpu> m_cardsGpu{};
    gp::Vector<PageState> m_pages{};
    gp::Vector<UInt32> m_freePages{};
    gp::Vector<UInt32> m_freeCards{};   ///< Card table slots of removed instances, reused first.
    gp::Map<UInt32, gp::Vector<UInt32>> m_instanceToCards{};

    rhi::resource::TextureRef m_albedoAtlas{};
    rhi::resource::TextureRef m_normalAtlas{};
    rhi::resource::TextureRef m_emissiveAtlas{};
    rhi::resource::TextureRef m_depthAtlas{};
    rhi::resource::TextureRef m_directLightingAtlas{};
    rhi::resource::TextureRef m_indirectLightingAtlas{};
    rhi::resource::TextureRef m_finalLightingAtlas{};
    rhi::resource::BufferRef m_cardsGpuBuffer{};
    UInt32 m_cardsGpuCapacity{ 0u };
    bool m_isCardsBufferDirty{ false };

    SurfaceCacheStats m_lastStats{};
};

}   // namespace gp::renderer
