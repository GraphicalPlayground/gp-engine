// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "gi/surfacecache/SurfaceCacheAtlas.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "device/DynamicRHI.hpp"
#include "geometry/MeshCardsLayout.hpp"
#include "maths/base/Arithmetic.hpp"
#include "maths/geometry/primitives/Frustum.hpp"
#include "maths/matrix/Matrix4x4.hpp"
#include "memory/Memory.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "scene/GpuMatrixPacking.hpp"
#include "virtualgeometry/ClusterCulling.hpp"

namespace gp::renderer
{

namespace
{

/// @brief Candidate entry sorted by descending priority during `selectCaptureJobs()`.
struct CaptureCandidate
{
    UInt32 cardId{ kInvalidSurfaceCardId };
    Float32 priority{ 0.0f };
};

/// @brief Transforms a direction vector by the upper-left 3x3 of `m` (without translation).
[[nodiscard]] math::Vector3F transformVector3x3(const math::Matrix3x4F& m, const math::Vector3F& v) noexcept
{
    return math::Vector3F{
        m.m00 * v.x + m.m01 * v.y + m.m02 * v.z,
        m.m10 * v.x + m.m11 * v.y + m.m12 * v.z,
        m.m20 * v.x + m.m21 * v.y + m.m22 * v.z,
    };
}

}   // namespace

SurfaceCacheAtlas::SurfaceCacheAtlas(const SurfaceCacheAtlasDesc& desc) noexcept
{
    m_desc.pageSize = gp::math::clamp(desc.pageSize, 16u, 512u);
    m_desc.atlasWidth = gp::math::max(desc.atlasWidth, m_desc.pageSize);
    m_desc.atlasHeight = gp::math::max(desc.atlasHeight, m_desc.pageSize);
    m_pagesX = m_desc.atlasWidth / m_desc.pageSize;
    m_pagesY = m_desc.atlasHeight / m_desc.pageSize;
    m_desc.atlasWidth = m_pagesX * m_desc.pageSize;
    m_desc.atlasHeight = m_pagesY * m_desc.pageSize;
    m_desc.maxCapturedTilesPerFrame = gp::math::max(desc.maxCapturedTilesPerFrame, 1u);
    m_desc.maxCapturedTexelsPerFrame = gp::math::max(desc.maxCapturedTexelsPerFrame, m_desc.pageSize * m_desc.pageSize);

    m_maxPages = m_pagesX * m_pagesY;
    m_pages.resize(m_maxPages, PageState{});
    m_freePages.reserve(m_maxPages);
    for (UInt32 i = m_maxPages; i > 0u; --i)
    {
        m_freePages.pushBack(i - 1u);
    }
    m_lastStats.maxPageCount = m_maxPages;
}

SurfaceCacheAtlas::~SurfaceCacheAtlas() noexcept
{
    release();
}

bool SurfaceCacheAtlas::initialize() noexcept
{
    if (m_albedoAtlas.isValid() && m_normalAtlas.isValid() && m_emissiveAtlas.isValid() && m_depthAtlas.isValid() &&
        m_directLightingAtlas.isValid() && m_indirectLightingAtlas.isValid() && m_finalLightingAtlas.isValid())
    {
        return true;
    }
    if (!rhi::hasValidDynamicRHI())
    {
        return false;
    }

    using rhi::resource::TextureCreateDesc;
    using rhi::resource::TextureCreateFlags;
    constexpr TextureCreateFlags kAtlasFlags =
        TextureCreateFlags::RenderTargetable | TextureCreateFlags::ShaderResource | TextureCreateFlags::UAV;
    const Int32 w = static_cast<Int32>(m_desc.atlasWidth);
    const Int32 h = static_cast<Int32>(m_desc.atlasHeight);

    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    m_albedoAtlas = cmdList.createTexture(
        TextureCreateDesc::create2D("SurfaceCache.Albedo", w, h, rhi::PixelFormat::R8G8B8A8_UNorm)
            .setFlags(kAtlasFlags)
            .setInitialState(rhi::sync::ResourceAccess::SRVCompute)
    );
    m_normalAtlas = cmdList.createTexture(
        TextureCreateDesc::create2D("SurfaceCache.Normal", w, h, rhi::PixelFormat::R8G8B8A8_UNorm)
            .setFlags(kAtlasFlags)
            .setInitialState(rhi::sync::ResourceAccess::SRVCompute)
    );
    m_emissiveAtlas = cmdList.createTexture(
        TextureCreateDesc::create2D("SurfaceCache.Emissive", w, h, rhi::PixelFormat::R16G16B16A16_Float)
            .setFlags(kAtlasFlags)
            .setInitialState(rhi::sync::ResourceAccess::SRVCompute)
    );
    m_depthAtlas = cmdList.createTexture(
        TextureCreateDesc::create2D("SurfaceCache.Depth", w, h, rhi::PixelFormat::R16_UNorm)
            .setFlags(kAtlasFlags)
            .setInitialState(rhi::sync::ResourceAccess::SRVCompute)
    );
    m_directLightingAtlas = cmdList.createTexture(
        TextureCreateDesc::create2D("SurfaceCache.DirectLighting", w, h, rhi::PixelFormat::R16G16B16A16_Float)
            .setFlags(kAtlasFlags)
            .setInitialState(rhi::sync::ResourceAccess::SRVCompute)
    );
    m_indirectLightingAtlas = cmdList.createTexture(
        TextureCreateDesc::create2D("SurfaceCache.IndirectLighting", w, h, rhi::PixelFormat::R16G16B16A16_Float)
            .setFlags(kAtlasFlags)
            .setInitialState(rhi::sync::ResourceAccess::SRVCompute)
    );
    m_finalLightingAtlas = cmdList.createTexture(
        TextureCreateDesc::create2D("SurfaceCache.FinalLighting", w, h, rhi::PixelFormat::R16G16B16A16_Float)
            .setFlags(kAtlasFlags)
            .setInitialState(rhi::sync::ResourceAccess::SRVCompute)
    );

    return m_albedoAtlas.isValid() && m_normalAtlas.isValid() && m_emissiveAtlas.isValid() && m_depthAtlas.isValid() &&
           m_directLightingAtlas.isValid() && m_indirectLightingAtlas.isValid() && m_finalLightingAtlas.isValid();
}

UInt32 SurfaceCacheAtlas::addInstanceBoxCards(
    const UInt32 instanceKey, const math::Vector3F& worldCenter, const Float32 halfExtent
) noexcept
{
    const Float32 clampedExtent = gp::math::max(halfExtent, 0.25f);

    struct alignas(16) BoxCardsPayload
    {
        rendercore::MeshCardsHeader header{};
        rendercore::MeshCardDesc cards[rendercore::kMeshCardsMaxPerMesh]{};
    };

    BoxCardsPayload payload{};
    payload.header.localBoundsMin[0] = -1.0f;
    payload.header.localBoundsMin[1] = -1.0f;
    payload.header.localBoundsMin[2] = -1.0f;
    payload.header.localBoundsMax[0] = 1.0f;
    payload.header.localBoundsMax[1] = 1.0f;
    payload.header.localBoundsMax[2] = 1.0f;
    payload.header.cardCount = rendercore::kMeshCardsMaxPerMesh;
    payload.header.version = rendercore::kMeshCardsFormatVersion;
    payload.header.cardAxisMask = 0x3Fu;

    for (UInt32 axis = 0u; axis < rendercore::kMeshCardsMaxPerMesh; ++axis)
    {
        rendercore::MeshCardDesc& card = payload.cards[axis];
        card.localCenter[0] = 0.0f;
        card.localCenter[1] = 0.0f;
        card.localCenter[2] = 0.0f;
        card.axisDirection = axis;
        card.localExtent[0] = 1.0f;
        card.localExtent[1] = 1.0f;
        card.localExtent[2] = 1.0f;
        card.surfaceAreaWeight = 4.0f * clampedExtent * clampedExtent;
    }

    math::Matrix3x4F worldFromLocal{};
    worldFromLocal.m00 = clampedExtent;
    worldFromLocal.m11 = clampedExtent;
    worldFromLocal.m22 = clampedExtent;
    worldFromLocal.m03 = worldCenter.x;
    worldFromLocal.m13 = worldCenter.y;
    worldFromLocal.m23 = worldCenter.z;

    const gp::ConstVectorView<UInt8> chunkBytes(
        reinterpret_cast<const UInt8*>(&payload), sizeof(rendercore::MeshCardsHeader) + sizeof(payload.cards)
    );
    return addInstanceCards(instanceKey, worldFromLocal, chunkBytes);
}

bool SurfaceCacheAtlas::hasInstanceCards(const UInt32 instanceKey) const noexcept
{
    return m_instanceToCards.contains(instanceKey);
}

UInt32 SurfaceCacheAtlas::addInstanceCards(
    const UInt32 instanceKey, const math::Matrix3x4F& worldFromLocal, const gp::ConstVectorView<UInt8> cardsChunk
) noexcept
{
    if (!rendercore::isValidMeshCardsChunk(cardsChunk))
    {
        return 0u;
    }

    rendercore::MeshCardsHeader header{};
    gp::memory::copyMemory(&header, cardsChunk.data(), sizeof(header));

    // A moved instance keeps its card ids and pages: a new set each frame would grow the card table without bound.
    const gp::Vector<UInt32>* const previousCards = m_instanceToCards.findPtr(instanceKey);
    const bool isUpdate = previousCards != nullptr && static_cast<UInt32>(previousCards->size()) == header.cardCount;
    if (previousCards != nullptr && !isUpdate)
    {
        removeInstanceCards(instanceKey);
    }

    gp::Vector<UInt32> ownedCards{};
    ownedCards.reserve(header.cardCount);

    const UInt8* const cardPtr = cardsChunk.data() + sizeof(header);
    for (UInt32 i = 0u; i < header.cardCount; ++i)
    {
        rendercore::MeshCardDesc localCard{};
        gp::memory::copyMemory(
            &localCard, cardPtr + static_cast<USize>(i) * sizeof(rendercore::MeshCardDesc), sizeof(localCard)
        );

        Float32 r[3]{};
        Float32 u[3]{};
        Float32 n[3]{};
        rendercore::getMeshCardAxisBasis(static_cast<rendercore::MeshCardAxis>(localCard.axisDirection), r, u, n);

        const math::Vector3F worldCenter = worldFromLocal.transformPoint(
            math::Vector3F{ localCard.localCenter[0], localCard.localCenter[1], localCard.localCenter[2] }
        );
        const math::Vector3F worldRightVec =
            transformVector3x3(worldFromLocal, math::Vector3F{ r[0], r[1], r[2] } * localCard.localExtent[0]);
        const math::Vector3F worldUpVec =
            transformVector3x3(worldFromLocal, math::Vector3F{ u[0], u[1], u[2] } * localCard.localExtent[1]);
        const math::Vector3F worldNormalVec =
            transformVector3x3(worldFromLocal, math::Vector3F{ n[0], n[1], n[2] } * localCard.localExtent[2]);

        const Float32 halfW = gp::math::max(worldRightVec.length(), 1e-3f);
        const Float32 halfH = gp::math::max(worldUpVec.length(), 1e-3f);
        const Float32 halfD = gp::math::max(worldNormalVec.length(), 1e-3f);
        const math::Vector3F unitRight = worldRightVec / halfW;
        const math::Vector3F unitUp = worldUpVec / halfH;

        SurfaceCacheCardGpu gpuCard{};
        gpuCard.worldCenterAndHalfDepth[0] = worldCenter.x;
        gpuCard.worldCenterAndHalfDepth[1] = worldCenter.y;
        gpuCard.worldCenterAndHalfDepth[2] = worldCenter.z;
        gpuCard.worldCenterAndHalfDepth[3] = halfD;
        gpuCard.worldAxisXAndHalfWidth[0] = unitRight.x;
        gpuCard.worldAxisXAndHalfWidth[1] = unitRight.y;
        gpuCard.worldAxisXAndHalfWidth[2] = unitRight.z;
        gpuCard.worldAxisXAndHalfWidth[3] = halfW;
        gpuCard.worldAxisYAndHalfHeight[0] = unitUp.x;
        gpuCard.worldAxisYAndHalfHeight[1] = unitUp.y;
        gpuCard.worldAxisYAndHalfHeight[2] = unitUp.z;
        gpuCard.worldAxisYAndHalfHeight[3] = halfH;

        if (isUpdate)
        {
            const UInt32 cardId = (*previousCards)[i];
            gp::memory::copyMemory(
                gpuCard.atlasUvMinAndScale, m_cardsGpu[cardId].atlasUvMinAndScale, sizeof(gpuCard.atlasUvMinAndScale)
            );
            m_cardsGpu[cardId] = gpuCard;
            m_cards[cardId].surfaceAreaWeight = gp::math::max(localCard.surfaceAreaWeight, 1e-3f);
            m_cards[cardId].needsCapture = true;
            continue;
        }

        CardState state{};
        state.instanceKey = instanceKey;
        state.surfaceAreaWeight = gp::math::max(localCard.surfaceAreaWeight, 1e-3f);
        state.isLive = true;
        state.needsCapture = true;

        UInt32 cardId = static_cast<UInt32>(m_cards.size());
        if (!m_freeCards.isEmpty())
        {
            cardId = m_freeCards.back();
            m_freeCards.popBack();
            m_cards[cardId] = state;
            m_cardsGpu[cardId] = gpuCard;
        }
        else
        {
            m_cards.pushBack(state);
            m_cardsGpu.pushBack(gpuCard);
        }
        ownedCards.pushBack(cardId);
    }

    if (!isUpdate)
    {
        m_instanceToCards.insertOrAssign(instanceKey, std::move(ownedCards));
    }
    m_isCardsBufferDirty = true;
    return header.cardCount;
}

void SurfaceCacheAtlas::removeInstanceCards(const UInt32 instanceKey) noexcept
{
    gp::Vector<UInt32>* const cardIds = m_instanceToCards.findPtr(instanceKey);
    if (cardIds == nullptr)
    {
        return;
    }

    for (const UInt32 cardId: *cardIds)
    {
        if (cardId >= m_cards.size())
        {
            continue;
        }
        CardState& state = m_cards[cardId];
        if (state.pageSlot != kInvalidSurfaceCachePage && state.pageSlot < m_pages.size())
        {
            m_pages[state.pageSlot].ownerCardId = kInvalidSurfaceCardId;
            m_pages[state.pageSlot].lastUsedFrame = 0ULL;
            m_freePages.pushBack(state.pageSlot);
            state.pageSlot = kInvalidSurfaceCachePage;
        }
        state.isLive = false;
        state.needsCapture = false;
        m_cardsGpu[cardId] = SurfaceCacheCardGpu{};
        m_freeCards.pushBack(cardId);
    }

    static_cast<void>(m_instanceToCards.erase(instanceKey));
    m_isCardsBufferDirty = true;
}

void SurfaceCacheAtlas::selectOwners(
    const gp::ConstVectorView<GiInstanceRecord> instances,
    const math::Vector3F& viewPosition,
    const UInt32 maxOwners,
    gp::Vector<UInt32>& outOwners
) noexcept
{
    constexpr Float32 kMinRadius = 0.05f;
    constexpr Float32 kOwnerBonus = 1.25f;

    outOwners.clear();
    gp::Vector<Float32> distances{};
    distances.reserve(maxOwners);
    for (UInt32 i = 0u; i < static_cast<UInt32>(instances.size()) && maxOwners > 0u; ++i)
    {
        const GiInstanceRecord& instance = instances[i];
        const Float32 radius = instance.worldBounds[3];
        const math::Vector3F center(instance.worldBounds[0], instance.worldBounds[1], instance.worldBounds[2]);
        Float32 distance = (center - viewPosition).length() - radius;
        if (radius <= kMinRadius || distance <= 0.0f)
        {
            continue;
        }
        distance = hasInstanceCards(instance.handle.index) ? distance / kOwnerBonus : distance;

        // Insertion into a short sorted list: a scene has thousands of instances but only a handful of owners.
        const bool isFull = static_cast<UInt32>(outOwners.size()) == maxOwners;
        if (isFull && distance >= distances.back())
        {
            continue;
        }
        if (!isFull)
        {
            outOwners.pushBack(i);
            distances.pushBack(distance);
        }
        USize slot = distances.size() - 1u;
        for (; slot > 0u && distances[slot - 1u] > distance; --slot)
        {
            distances[slot] = distances[slot - 1u];
            outOwners[slot] = outOwners[slot - 1u];
        }
        distances[slot] = distance;
        outOwners[slot] = i;
    }

    for (USize cardId = 0u; cardId < m_cards.size(); ++cardId)
    {
        const UInt32 instanceKey = m_cards[cardId].instanceKey;
        bool isOwner = !m_cards[cardId].isLive;
        for (const UInt32 owner: outOwners)
        {
            isOwner = isOwner || instances[owner].handle.index == instanceKey;
        }
        if (!isOwner)
        {
            removeInstanceCards(instanceKey);
        }
    }
}

void SurfaceCacheAtlas::invalidateInstanceCards(const UInt32 instanceKey) noexcept
{
    const gp::Vector<UInt32>* const cardIds = m_instanceToCards.findPtr(instanceKey);
    if (cardIds == nullptr)
    {
        return;
    }
    for (const UInt32 cardId: *cardIds)
    {
        if (cardId < m_cards.size() && m_cards[cardId].isLive)
        {
            m_cards[cardId].needsCapture = true;
        }
    }
}

void SurfaceCacheAtlas::invalidateAllCards() noexcept
{
    for (CardState& card: m_cards)
    {
        card.needsCapture = card.needsCapture || card.isLive;
    }
}

void SurfaceCacheAtlas::processFeedback(
    const gp::ConstVectorView<SurfaceCacheFeedbackEntry> entries, const UInt64 frameIndex
) noexcept
{
    UInt32 processed = 0u;
    for (const SurfaceCacheFeedbackEntry& entry: entries)
    {
        if (entry.cardId >= m_cards.size() || !m_cards[entry.cardId].isLive)
        {
            continue;
        }
        CardState& card = m_cards[entry.cardId];
        const UInt32 priorityWeight = (entry.desiredResAndPriority >> 16u) & 0xFFFFu;
        const Float32 boost = 100.0f + static_cast<Float32>(priorityWeight);
        card.feedbackPriorityBoost = gp::math::max(card.feedbackPriorityBoost, boost);
        card.lastUsedFrame = frameIndex;

        if (card.pageSlot != kInvalidSurfaceCachePage && card.pageSlot < m_pages.size())
        {
            m_pages[card.pageSlot].lastUsedFrame = frameIndex;
        }
        else
        {
            card.needsCapture = true;
        }
        ++processed;
    }
    m_lastStats.feedbackRequestsProcessed = processed;
}

void SurfaceCacheAtlas::selectCaptureJobs(
    const math::Vector3F& focusPosition, const UInt64 frameIndex, gp::Vector<SurfaceCacheCaptureJob>& outJobs
) noexcept
{
    outJobs.clear();

    gp::Vector<CaptureCandidate> candidates{};
    for (UInt32 cardId = 0u; cardId < static_cast<UInt32>(m_cards.size()); ++cardId)
    {
        const CardState& state = m_cards[cardId];
        if (!state.isLive || !state.needsCapture)
        {
            continue;
        }

        const SurfaceCacheCardGpu& gpu = m_cardsGpu[cardId];
        const Float32 dx = gpu.worldCenterAndHalfDepth[0] - focusPosition.x;
        const Float32 dy = gpu.worldCenterAndHalfDepth[1] - focusPosition.y;
        const Float32 dz = gpu.worldCenterAndHalfDepth[2] - focusPosition.z;
        const Float32 distSq = dx * dx + dy * dy + dz * dz;
        const Float32 distancePriority = 10.0f / (1.0f + distSq);
        const Float32 priority = state.feedbackPriorityBoost + distancePriority;

        candidates.pushBack(CaptureCandidate{ cardId, priority });
    }

    candidates.sort(
        [](const CaptureCandidate& lhs, const CaptureCandidate& rhs) noexcept -> bool
    {
        if (lhs.priority != rhs.priority)
        {
            return lhs.priority > rhs.priority;
        }
        return lhs.cardId < rhs.cardId;
    }
    );

    const UInt32 tileTexels = m_desc.pageSize * m_desc.pageSize;
    UInt32 capturedTiles = 0u;
    UInt32 capturedTexels = 0u;
    UInt32 evictedCount = 0u;

    const Float32 invAtlasW = 1.0f / static_cast<Float32>(m_desc.atlasWidth);
    const Float32 invAtlasH = 1.0f / static_cast<Float32>(m_desc.atlasHeight);
    const Float32 uvScaleX = static_cast<Float32>(m_desc.pageSize) * invAtlasW;
    const Float32 uvScaleY = static_cast<Float32>(m_desc.pageSize) * invAtlasH;

    for (const CaptureCandidate& cand: candidates)
    {
        if (capturedTiles >= m_desc.maxCapturedTilesPerFrame ||
            (capturedTexels + tileTexels) > m_desc.maxCapturedTexelsPerFrame)
        {
            break;
        }

        CardState& state = m_cards[cand.cardId];
        UInt32 pageSlot = state.pageSlot;
        if (pageSlot == kInvalidSurfaceCachePage)
        {
            pageSlot = allocatePage(cand.cardId, frameIndex, evictedCount);
            if (pageSlot == kInvalidSurfaceCachePage)
            {
                break;
            }
            state.pageSlot = pageSlot;
        }
        else
        {
            m_pages[pageSlot].lastUsedFrame = frameIndex;
        }

        const UInt32 pageX = (pageSlot % m_pagesX) * m_desc.pageSize;
        const UInt32 pageY = (pageSlot / m_pagesX) * m_desc.pageSize;

        SurfaceCacheCardGpu& gpu = m_cardsGpu[cand.cardId];
        gpu.atlasUvMinAndScale[0] = static_cast<Float32>(pageX) * invAtlasW;
        gpu.atlasUvMinAndScale[1] = static_cast<Float32>(pageY) * invAtlasH;
        gpu.atlasUvMinAndScale[2] = uvScaleX;
        gpu.atlasUvMinAndScale[3] = uvScaleY;

        state.needsCapture = false;
        state.lastUsedFrame = frameIndex;
        state.feedbackPriorityBoost = 0.0f;
        m_isCardsBufferDirty = true;

        SurfaceCacheCaptureJob job{};
        job.cardId = cand.cardId;
        job.instanceKey = state.instanceKey;
        job.pageSlot = pageSlot;
        job.pageOriginX = pageX;
        job.pageOriginY = pageY;
        job.resolution = m_desc.pageSize;
        job.priority = cand.priority;
        job.packedView = buildCardPackedView(gpu, m_desc.pageSize);
        outJobs.pushBack(job);

        ++capturedTiles;
        capturedTexels += tileTexels;
    }

    // Refresh aggregate stats.
    UInt32 totalLive = 0u;
    UInt32 resident = 0u;
    UInt32 stillDirty = 0u;
    for (const CardState& state: m_cards)
    {
        if (!state.isLive)
        {
            continue;
        }
        ++totalLive;
        if (state.pageSlot != kInvalidSurfaceCachePage)
        {
            ++resident;
        }
        if (state.needsCapture)
        {
            ++stillDirty;
        }
    }

    m_lastStats.totalCardCount = totalLive;
    m_lastStats.residentCardCount = resident;
    m_lastStats.maxPageCount = m_maxPages;
    m_lastStats.allocatedPageCount = m_maxPages - static_cast<UInt32>(m_freePages.size());
    m_lastStats.dirtyCardCount = stillDirty;
    m_lastStats.capturedCardsThisFrame = capturedTiles;
    m_lastStats.capturedTexelsThisFrame = capturedTexels;
    m_lastStats.budgetDeferredCardCount =
        (candidates.size() > capturedTiles) ? static_cast<UInt32>(candidates.size() - capturedTiles) : 0u;
    m_lastStats.evictedPagesThisFrame = evictedCount;
}

bool SurfaceCacheAtlas::syncCardsToGpu(rhi::command::CommandListImmediate& cmdList) noexcept
{
    if (!m_isCardsBufferDirty && m_cardsGpuBuffer.isValid())
    {
        return true;
    }

    using rhi::resource::BufferUsageFlags;
    const UInt32 needed = gp::math::max(1u, static_cast<UInt32>(m_cardsGpu.size()));
    if (!m_cardsGpuBuffer.isValid() || needed > m_cardsGpuCapacity)
    {
        UInt32 nextCap = (m_cardsGpuCapacity > 0u) ? m_cardsGpuCapacity : 64u;
        while (nextCap < needed)
        {
            nextCap *= 2u;
        }
        m_cardsGpuBuffer = cmdList.createBuffer(
            rhi::resource::BufferCreateDesc::create(
                "SurfaceCacheCards",
                nextCap * sizeof(SurfaceCacheCardGpu),
                sizeof(SurfaceCacheCardGpu),
                BufferUsageFlags::Static | BufferUsageFlags::StructuredBuffer | BufferUsageFlags::ShaderResource
            )
                .setInitialState(rhi::sync::ResourceAccess::SRVCompute)
        );
        if (!m_cardsGpuBuffer.isValid())
        {
            return false;
        }
        m_cardsGpuCapacity = nextCap;
    }

    if (!m_cardsGpu.isEmpty())
    {
        const USize byteSize = m_cardsGpu.size() * sizeof(SurfaceCacheCardGpu);
        void* const dst = cmdList.lockBuffer(
            m_cardsGpuBuffer.get(), 0u, static_cast<UInt32>(byteSize), rhi::resource::ResourceLockMode::WriteOnly
        );
        if (dst == nullptr)
        {
            return false;
        }
        gp::memory::copyMemory(dst, m_cardsGpu.data(), byteSize);
        cmdList.unlockBuffer(m_cardsGpuBuffer.get());
    }

    m_isCardsBufferDirty = false;
    return true;
}

void SurfaceCacheAtlas::release() noexcept
{
    m_albedoAtlas.reset();
    m_normalAtlas.reset();
    m_emissiveAtlas.reset();
    m_depthAtlas.reset();
    m_directLightingAtlas.reset();
    m_indirectLightingAtlas.reset();
    m_finalLightingAtlas.reset();
    m_cardsGpuBuffer.reset();
    m_cardsGpuCapacity = 0u;
    m_cards.clear();
    m_cardsGpu.clear();
    m_instanceToCards.clear();
    m_pages.clear();
    m_pages.resize(m_maxPages, PageState{});
    m_freePages.clear();
    m_freeCards.clear();
    m_freePages.reserve(m_maxPages);
    for (UInt32 i = m_maxPages; i > 0u; --i)
    {
        m_freePages.pushBack(i - 1u);
    }
    m_isCardsBufferDirty = false;
    m_lastStats = SurfaceCacheStats{};
    m_lastStats.maxPageCount = m_maxPages;
}

const SurfaceCacheAtlasDesc& SurfaceCacheAtlas::getDesc() const noexcept
{
    return m_desc;
}

SurfaceCacheStats SurfaceCacheAtlas::getStats() const noexcept
{
    return m_lastStats;
}

rhi::resource::Texture* SurfaceCacheAtlas::getAlbedoAtlas() const noexcept
{
    return m_albedoAtlas.get();
}

rhi::resource::Texture* SurfaceCacheAtlas::getNormalAtlas() const noexcept
{
    return m_normalAtlas.get();
}

rhi::resource::Texture* SurfaceCacheAtlas::getEmissiveAtlas() const noexcept
{
    return m_emissiveAtlas.get();
}

rhi::resource::Texture* SurfaceCacheAtlas::getDepthAtlas() const noexcept
{
    return m_depthAtlas.get();
}

rhi::resource::Texture* SurfaceCacheAtlas::getDirectLightingAtlas() const noexcept
{
    return m_directLightingAtlas.get();
}

rhi::resource::Texture* SurfaceCacheAtlas::getIndirectLightingAtlas() const noexcept
{
    return m_indirectLightingAtlas.get();
}

rhi::resource::Texture* SurfaceCacheAtlas::getFinalLightingAtlas() const noexcept
{
    return m_finalLightingAtlas.get();
}

void SurfaceCacheAtlas::gatherResidentCardDispatches(
    gp::Vector<SurfaceCacheResidentCardDispatch>& outDispatches
) const noexcept
{
    outDispatches.clear();
    for (UInt32 cardId = 0u; cardId < static_cast<UInt32>(m_cards.size()); ++cardId)
    {
        const CardState& state = m_cards[cardId];
        if (!state.isLive || state.pageSlot == kInvalidSurfaceCachePage)
        {
            continue;
        }
        SurfaceCacheResidentCardDispatch entry{};
        entry.cardId = cardId;
        entry.pageOriginX = (state.pageSlot % m_pagesX) * m_desc.pageSize;
        entry.pageOriginY = (state.pageSlot / m_pagesX) * m_desc.pageSize;
        entry.resolution = m_desc.pageSize;
        outDispatches.pushBack(entry);
    }
}

rhi::resource::Buffer* SurfaceCacheAtlas::getCardsGpuBuffer() const noexcept
{
    return m_cardsGpuBuffer.get();
}

gp::ConstVectorView<SurfaceCacheCardGpu> SurfaceCacheAtlas::getCardsGpuData() const noexcept
{
    return gp::ConstVectorView<SurfaceCacheCardGpu>(m_cardsGpu.data(), m_cardsGpu.size());
}

UInt32 SurfaceCacheAtlas::allocatePage(const UInt32 cardId, const UInt64 frameIndex, UInt32& outEvictedCount) noexcept
{
    if (!m_freePages.isEmpty())
    {
        const UInt32 slot = m_freePages.back();
        m_freePages.popBack();
        m_pages[slot].ownerCardId = cardId;
        m_pages[slot].lastUsedFrame = frameIndex;
        return slot;
    }

    if (m_pages.isEmpty())
    {
        return kInvalidSurfaceCachePage;
    }

    // Evict the least-recently-used physical page.
    UInt32 victimSlot = 0u;
    UInt64 oldestFrame = gp::NumericLimits<UInt64>::max();
    for (UInt32 i = 0u; i < static_cast<UInt32>(m_pages.size()); ++i)
    {
        if (m_pages[i].lastUsedFrame < oldestFrame)
        {
            oldestFrame = m_pages[i].lastUsedFrame;
            victimSlot = i;
        }
    }

    const UInt32 oldOwner = m_pages[victimSlot].ownerCardId;
    if (oldOwner < m_cards.size())
    {
        m_cards[oldOwner].pageSlot = kInvalidSurfaceCachePage;
        m_cards[oldOwner].needsCapture = true;
        m_cardsGpu[oldOwner].atlasUvMinAndScale[0] = 0.0f;
        m_cardsGpu[oldOwner].atlasUvMinAndScale[1] = 0.0f;
        m_cardsGpu[oldOwner].atlasUvMinAndScale[2] = 0.0f;
        m_cardsGpu[oldOwner].atlasUvMinAndScale[3] = 0.0f;
    }

    m_pages[victimSlot].ownerCardId = cardId;
    m_pages[victimSlot].lastUsedFrame = frameIndex;
    ++outEvictedCount;
    return victimSlot;
}

rendercore::PackedView
    SurfaceCacheAtlas::buildCardPackedView(const SurfaceCacheCardGpu& card, const UInt32 resolution) noexcept
{
    const math::Vector3F center{ card.worldCenterAndHalfDepth[0],
                                 card.worldCenterAndHalfDepth[1],
                                 card.worldCenterAndHalfDepth[2] };
    const math::Vector3F right{ card.worldAxisXAndHalfWidth[0],
                                card.worldAxisXAndHalfWidth[1],
                                card.worldAxisXAndHalfWidth[2] };
    const math::Vector3F up{ card.worldAxisYAndHalfHeight[0],
                             card.worldAxisYAndHalfHeight[1],
                             card.worldAxisYAndHalfHeight[2] };
    const math::Vector3F normal = right.cross(up).getSafeNormal();

    const Float32 halfW = card.worldAxisXAndHalfWidth[3];
    const Float32 halfH = card.worldAxisYAndHalfHeight[3];
    const Float32 halfD = card.worldCenterAndHalfDepth[3];

    const math::Vector3F eye = center + normal * halfD;
    const math::Matrix4x4F view = math::Matrix4x4F::lookAtLH(eye, center, up);
    const math::Matrix4x4F proj =
        math::Matrix4x4F::orthographicReverseZLH(2.0f * halfW, 2.0f * halfH, 0.0f, 2.0f * halfD);
    const math::Matrix4x4F viewProj = proj * view;

    rendercore::PackedView packed{};
    rendercore::toGpuColumnMajor(viewProj, packed.viewProj);
    rendercore::toGpuColumnMajor(viewProj, packed.hzbViewProj);

    const math::Frustum frustum = math::Frustum::fromViewProjection(viewProj.toSimd());
    for (UInt32 p = 0u; p < 6u; ++p)
    {
        const math::Plane& plane = frustum.planes[p];
        packed.frustumPlanes[p][0] = plane.normal.x;
        packed.frustumPlanes[p][1] = plane.normal.y;
        packed.frustumPlanes[p][2] = plane.normal.z;
        packed.frustumPlanes[p][3] = plane.distance;
    }

    packed.cameraPosition[0] = eye.x;
    packed.cameraPosition[1] = eye.y;
    packed.cameraPosition[2] = eye.z;
    packed.cameraPosition[3] = 0.0f;

    const Float32 resF = static_cast<Float32>(resolution);
    packed.viewportSize[0] = resF;
    packed.viewportSize[1] = resF;
    packed.viewportSize[2] = 0.0f;
    packed.viewportSize[3] = 0.0f;

    packed.lodParams[0] = resF * 0.5f / gp::math::max(halfH, 1e-3f);
    packed.lodParams[1] = 2.0f;
    packed.cullFlags = static_cast<UInt32>(ClusterCullFlags::Frustum | ClusterCullFlags::NormalCone);
    packed.viewFlags = 0u;
    packed.hzbIndex = rendercore::kPackedViewNoHzb;
    packed.hzbMaxMip = 0u;
    return packed;
}

}   // namespace gp::renderer
