// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "compiler/RDGBarrierSolver.hpp"
#include "builder/RDGPass.hpp"
#include "commands/CommandListBase.hpp"
#include "compiler/RDGAsyncCompute.hpp"
#include "compiler/RDGCompiler.hpp"
#include "compiler/SubresourceStateTracker.hpp"
#include "concepts/Memory.hpp"
#include "device/DynamicRHI.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "resources/RDGResourcePool.hpp"
#include "resources/RDGResources.hpp"
#include "resources/RDGTransientAllocator.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "sync/Transition.hpp"
#include "validation/RDGDebugModes.hpp"
#include "views/ShaderResourceView.hpp"    // IWYU pragma: keep
#include "views/UnorderedAccessView.hpp"   // IWYU pragma: keep
#include <new>                             // IWYU pragma: keep

namespace gp::rdg
{

namespace
{

/// @brief Queue every resource starts and ends the graph on; async compute work forks from and joins back to it.
constexpr rhi::sync::PipelineStage kHomePipeline = rhi::sync::PipelineStage::Graphics;

/// @brief First capacity of the per-batch transition scratch buffer.
constexpr gp::UInt32 kInitialScratchCapacity = 64u;

// `TransitionInfo` is only non-trivial through `Optional<CommitResourceInfo>`; its payload owns nothing, so arena
// reset may reclaim batches without running destructors.
static_assert(
    gp::concepts::IsTriviallyDestructible<rhi::sync::CommitResourceInfo>,
    "TransitionInfo batches are reclaimed by arena reset without running destructors."
);

/// @brief Physical target of the diffs emitted for one tracked resource.
struct PhysicalTarget
{
    /// @brief Resource category selecting the active pointer below.
    RDGResourceKind kind{ RDGResourceKind::Texture };

    /// @brief Physical texture when `kind == Texture`.
    rhi::resource::Texture* texture{ nullptr };

    /// @brief Physical buffer when `kind == Buffer`.
    rhi::resource::Buffer* buffer{ nullptr };

    /// @brief Physical acceleration structure when `kind == AccelStruct`.
    rhi::resource::RayTracingAccelerationStructure* bvh{ nullptr };
};

/// @brief Everything the solver needs to know about one tracked resource, independent of its kind.
struct ResourceSlotInfo
{
    /// @brief Physical resource receiving the emitted transitions.
    PhysicalTarget target{};

    /// @brief Subresource grid tracked for the resource.
    SubresourceLayout layout{};

    /// @brief Ownership classification.
    RDGResourceLifetime lifetime{ RDGResourceLifetime::Transient };

    /// @brief State before the first pass.
    rhi::sync::ResourceAccess initialAccess{ rhi::sync::ResourceAccess::Unknown };

    /// @brief Required state after the last pass (`Unknown` keeps the last used state).
    rhi::sync::ResourceAccess finalAccess{ rhi::sync::ResourceAccess::Unknown };
};

/// @brief Checks whether `access` only names shader-resource read states, which every backend can hold together.
/// @param[in] access Read access to classify.
/// @return True if `access` is non-empty and a subset of `ResourceAccess::SRVMask`.
[[nodiscard]] constexpr bool isShaderResourceRead(const rhi::sync::ResourceAccess access) noexcept
{
    return access != rhi::sync::ResourceAccess::None &&
           (access & ~rhi::sync::ResourceAccess::SRVMask) == rhi::sync::ResourceAccess::None;
}

/// @brief Run of same-range reads accumulated by the reverse coalescing walk.
struct PendingRead
{
    /// @brief Subresource range shared by every read of the run.
    rhi::sync::SubresourceRange range{};

    /// @brief Union of the accesses of the run's reads that execute later.
    rhi::sync::ResourceAccess access{ rhi::sync::ResourceAccess::None };

    /// @brief Queue of the run's reads.
    rhi::sync::PipelineStage pipeline{ kHomePipeline };

    /// @brief False once a write ends the run (or before any read was seen).
    bool isValid{ false };
};

/// @brief Arena-grown scratch array collecting the entries of one batch.
/// @details Growth copies into a fresh arena block and abandons the old one; batches are copied out into exactly
///          sized slices by `commitBatch()`, so relocation never invalidates a published view.
/// @tparam InElement Copyable element reclaimed by arena reset without running destructors.
template <typename InElement>
class ArenaScratch final
{
public:
    /// @brief Binds the scratch buffer to the frame arena.
    /// @param[in,out] arena Frame arena backing every growth.
    explicit ArenaScratch(gp::memory::IAllocator& arena) noexcept
        : m_arena(arena)
    {}

    /// @brief Appends `element`, growing the storage when full.
    /// @param[in] element Entry to append.
    void push(const InElement& element) noexcept
    {
        if (m_count == m_capacity)
        {
            const gp::UInt32 newCapacity = (m_capacity == 0u) ? kInitialScratchCapacity : m_capacity * 2u;
            InElement* newData = nullptr;
            if (!allocateArray(m_arena, newCapacity, newData))
            {
                m_hasFailed = true;
                return;
            }
            for (gp::UInt32 i = 0u; i < m_count; ++i)
            {
                ::new (newData + i) InElement(m_data[i]);
            }
            m_data = newData;
            m_capacity = newCapacity;
        }
        ::new (m_data + m_count) InElement(element);
        ++m_count;
    }

    /// @brief Empties the buffer while keeping its storage for the next batch.
    void clear() noexcept
    {
        m_count = 0u;
    }

    /// @brief Returns the collected entries.
    /// @return Pointer to `getCount()` entries.
    [[nodiscard]] InElement* getData() const noexcept
    {
        return m_data;
    }

    /// @brief Returns the number of collected entries.
    /// @return Entry count.
    [[nodiscard]] gp::UInt32 getCount() const noexcept
    {
        return m_count;
    }

    /// @brief Reports whether a growth failed (some entries were dropped).
    /// @return True after arena exhaustion.
    [[nodiscard]] bool hasFailed() const noexcept
    {
        return m_hasFailed;
    }

private:
    gp::memory::IAllocator& m_arena;
    InElement* m_data{ nullptr };
    gp::UInt32 m_count{ 0u };
    gp::UInt32 m_capacity{ 0u };
    bool m_hasFailed{ false };
};

/// @brief Scratch batch of transition infos.
using TransitionInfoScratch = ArenaScratch<rhi::sync::TransitionInfo>;

/// @brief Transition info deferred into a split barrier, tagged with the pass after which it may begin.
struct SplitEntry
{
    /// @brief Exact transition entry.
    rhi::sync::TransitionInfo info{};

    /// @brief Compiled order of the last pass using the old state (`kInvalidPassOrder`: none in this graph).
    gp::UInt32 beginAfterOrder{ 0u };

    /// @brief Queue holding the old state, which records the begin half.
    rhi::sync::PipelineStage srcPipeline{ kHomePipeline };
};

/// @brief Context forwarded through `SubresourceStateTracker::transition()` to `emitDiff()`.
struct DiffEmitContext
{
    /// @brief Physical resource the diffs apply to.
    PhysicalTarget target{};

    /// @brief Batch receiving the converted transition infos that run right before the consumer.
    TransitionInfoScratch* scratch{ nullptr };

    /// @brief Batch receiving the infos that can begin earlier than the consumer's predecessor.
    ArenaScratch<SplitEntry>* splitScratch{ nullptr };

    /// @brief Compiled order of the consuming pass (`livePassCount` for the epilogue).
    gp::UInt32 consumerOrder{ kInvalidPassOrder };

    /// @brief False for the epilogue, which only splits queue crossings.
    bool allowSamePipelineSplit{ true };
};

/// @brief `SubresourceStateTracker::DiffEmitFn` converting a diff into a physical `TransitionInfo`.
/// @param[in] diff Exact state diff.
/// @param[in,out] userData `DiffEmitContext*`.
void emitDiff(const SubresourceTransitionDiff& diff, void* const userData) noexcept
{
    DiffEmitContext* const ctx = static_cast<DiffEmitContext*>(userData);
    rhi::sync::TransitionInfo info{};
    switch (ctx->target.kind)
    {
    case RDGResourceKind::Texture:
        info = diff.toTextureTransitionInfo(ctx->target.texture);
        break;
    case RDGResourceKind::Buffer:
        info = diff.toBufferTransitionInfo(ctx->target.buffer);
        break;
    case RDGResourceKind::AccelStruct:
        info = diff.toBVHTransitionInfo(ctx->target.bvh);
        break;
    default:
        return;
    }

    // With at least one unrelated pass between the last user and the consumer, the GPU can resolve the barrier while
    // that pass runs; immediate neighbors gain nothing from a split and keep the cheaper single barrier. A queue
    // crossing always splits: its halves are recorded on different queues (fork signal, join wait).
    const bool isQueueCrossing = diff.pipelineBefore != diff.pipelineAfter;
    const bool canSplit = ctx->allowSamePipelineSplit && diff.lastAccessPass != kInvalidPassOrder &&
                          ctx->consumerOrder > diff.lastAccessPass + 1u;
    if (isQueueCrossing || canSplit)
    {
        ctx->splitScratch->push(
            SplitEntry{ .info = info, .beginAfterOrder = diff.lastAccessPass, .srcPipeline = diff.pipelineBefore }
        );
    }
    else
    {
        ctx->scratch->push(info);
    }
}

/// @brief Owns the in-place-constructed tracker array so every exit path destroys it.
struct TrackerArray final
{
    SubresourceStateTracker* data{ nullptr };
    gp::UInt32 count{ 0u };

    TrackerArray() noexcept = default;
    TrackerArray(const TrackerArray&) = delete;
    TrackerArray& operator=(const TrackerArray&) = delete;

    ~TrackerArray() noexcept
    {
        for (gp::UInt32 i = 0u; i < count; ++i)
        {
            data[i].~SubresourceStateTracker();
        }
    }
};

/// @brief Maps an edge to its flat tracker slot: textures, then buffers, then acceleration structures.
/// @param[in] input Stage B tables.
/// @param[in] edge Stage-A-validated edge.
/// @return Slot index in `[0, textureCount + bufferCount + accelStructCount)`.
[[nodiscard]] gp::UInt32 getResourceSlot(const RDGStageBInput& input, const RDGResourceAccessEdge& edge) noexcept
{
    switch (edge.resourceKind)
    {
    case RDGResourceKind::Texture:
        return edge.resourceIndex;
    case RDGResourceKind::Buffer:
        return input.textureCount + edge.resourceIndex;
    case RDGResourceKind::AccelStruct:
    default:
        return input.textureCount + input.bufferCount + edge.resourceIndex;
    }
}

/// @brief Describes the resource behind `slot` in kind-independent terms.
/// @param[in] input Stage B tables.
/// @param[in] slot Flat tracker slot.
/// @return Physical target, layout, lifetime, and boundary states.
[[nodiscard]] ResourceSlotInfo describeSlot(const RDGStageBInput& input, const gp::UInt32 slot) noexcept
{
    ResourceSlotInfo info{};
    if (slot < input.textureCount)
    {
        const RDGTextureNode& node = input.textures[slot];
        info.target.kind = RDGResourceKind::Texture;
        info.target.texture = node.physicalTexture;
        info.layout = getTextureLayout(node);
        info.lifetime = node.lifetime;
        info.initialAccess = node.initialAccess;
        info.finalAccess = node.finalAccess;
        return info;
    }

    const gp::UInt32 bufferIndex = slot - input.textureCount;
    if (bufferIndex < input.bufferCount)
    {
        const RDGBufferNode& node = input.buffers[bufferIndex];
        info.target.kind = RDGResourceKind::Buffer;
        info.target.buffer = node.physicalBuffer;
        info.layout = SubresourceLayout::forBuffer();
        info.lifetime = node.lifetime;
        info.initialAccess = node.initialAccess;
        info.finalAccess = node.finalAccess;
        return info;
    }

    const RDGAccelStructNode& node = input.accelStructs[bufferIndex - input.bufferCount];
    info.target.kind = RDGResourceKind::AccelStruct;
    info.target.bvh = node.physicalAccelStruct;
    info.layout = SubresourceLayout::forBuffer();
    info.lifetime = node.lifetime;
    info.initialAccess = node.initialAccess;
    info.finalAccess = node.finalAccess;
    return info;
}

/// @brief Compares two subresource ranges coordinate by coordinate.
/// @param[in] lhs First range.
/// @param[in] rhs Second range.
/// @return True if both address the same mips, slices, and planes.
[[nodiscard]] bool isSameRange(const rhi::sync::SubresourceRange& lhs, const rhi::sync::SubresourceRange& rhs) noexcept
{
    return lhs.mipIndex == rhs.mipIndex && lhs.arraySlice == rhs.arraySlice && lhs.planeSlice == rhs.planeSlice;
}

/// @brief Returns the pool's tracked state for a freshly leased resource, never `Unknown`.
/// @param[in] access State recorded by the pool.
/// @return `access`, or `Discard` when the pool has no defined state (transient contents are undefined anyway).
[[nodiscard]] rhi::sync::ResourceAccess resolvePooledInitialAccess(const rhi::sync::ResourceAccess access) noexcept
{
    return (access == rhi::sync::ResourceAccess::Unknown) ? rhi::sync::ResourceAccess::Discard : access;
}

/// @brief Leases physical resources for every used transient/extracted texture and buffer that has none yet.
[[nodiscard]] RDGCompileStatus leasePhysicalResources(
    const RDGStageBInput& input, const bool* isUsed, RDGResourcePool& pool, rhi::command::CommandListBase& cmdList
) noexcept
{
    for (gp::UInt32 i = 0u; i < input.textureCount; ++i)
    {
        RDGTextureNode& node = input.textures[i];
        if (!isUsed[i] || node.lifetime == RDGResourceLifetime::External || node.physicalTexture != nullptr)
        {
            continue;
        }

        // `Unknown` lets the backend pick its default creation state, which the pool then records exactly.
        const rhi::resource::TextureCreateDesc createDesc(
            node.desc, rhi::sync::ResourceAccess::Unknown, node.name.baseView()
        );
        node.physicalTexture = pool.acquireTexture(cmdList, createDesc, node.pooledHandle);
        if (node.physicalTexture == nullptr)
        {
            return RDGCompileStatus::ResourceCreationFailed;
        }
        node.initialAccess = resolvePooledInitialAccess(pool.getTexturePool().getLastAccess(node.pooledHandle));
    }

    for (gp::UInt32 i = 0u; i < input.bufferCount; ++i)
    {
        RDGBufferNode& node = input.buffers[i];
        if (!isUsed[input.textureCount + i] || node.lifetime == RDGResourceLifetime::External ||
            node.physicalBuffer != nullptr)
        {
            continue;
        }

        const rhi::resource::BufferCreateDesc createDesc(node.name.baseView(), node.desc);
        node.physicalBuffer = pool.acquireBuffer(cmdList, createDesc, node.pooledHandle);
        if (node.physicalBuffer == nullptr)
        {
            return RDGCompileStatus::ResourceCreationFailed;
        }
        node.initialAccess = resolvePooledInitialAccess(pool.getBufferPool().getLastAccess(node.pooledHandle));
    }
    return RDGCompileStatus::Success;
}

/// @brief Returns the `RDGTransientAllocator` entry of the texture or buffer behind `slot`.
/// @return Entry index, or `RDGTransientAllocator::kInvalidEntry` when the slot is not aliased.
[[nodiscard]] gp::UInt32 getTransientEntry(const RDGStageBInput& input, const gp::UInt32 slot) noexcept
{
    if (slot < input.textureCount)
    {
        return input.textures[slot].transientEntry;
    }
    if (slot < input.textureCount + input.bufferCount)
    {
        return input.buffers[slot - input.textureCount].transientEntry;
    }
    return RDGTransientAllocator::kInvalidEntry;
}

/// @brief Packs every aliasable transient texture and buffer onto the transient heaps and binds the placed RHI
///        resources.
/// @details A texture or buffer slot is aliasable when a live pass uses it, it is `Transient` (not extracted), has no
///          declared final state, and has an acquire order. Its lifetime runs from `firstOrder` (the acquire, on
///          graphics) to `discardOrder`, the graphics pass (or epilogue) whose prologue discards it. Resources that
///          fit no heap, or that the backend rejects (CPU-written buffers), stay unbound and fall back to committed
///          pooled resources in `leasePhysicalResources()`.
[[nodiscard]] RDGCompileStatus placeTransientResources(
    const RDGStageBInput& input,
    RDGTransientAllocator& allocator,
    gp::memory::IAllocator& arena,
    const bool* const isUsed,
    const gp::UInt32* const firstOrder,
    const gp::UInt32* const discardOrder
) noexcept
{
    const gp::UInt32 slotCount = input.textureCount + input.bufferCount;
    const auto isAliasable = [&input, isUsed, firstOrder](const gp::UInt32 slot) -> bool
    {
        if (!isUsed[slot] || firstOrder[slot] == kInvalidPassOrder)
        {
            return false;
        }
        if (slot < input.textureCount)
        {
            const RDGTextureNode& node = input.textures[slot];
            return node.lifetime == RDGResourceLifetime::Transient && node.physicalTexture == nullptr &&
                   node.finalAccess == rhi::sync::ResourceAccess::Unknown;
        }
        const RDGBufferNode& node = input.buffers[slot - input.textureCount];
        return node.lifetime == RDGResourceLifetime::Transient && node.physicalBuffer == nullptr &&
               node.finalAccess == rhi::sync::ResourceAccess::Unknown;
    };

    gp::UInt32 candidateCount = 0u;
    for (gp::UInt32 slot = 0u; slot < slotCount; ++slot)
    {
        candidateCount += isAliasable(slot) ? 1u : 0u;
    }
    gp::UInt32* candidates = nullptr;
    RDGTransientInterval* intervals = nullptr;
    RDGTransientPlacement* placements = nullptr;
    if (!allocateArray(arena, candidateCount, candidates) || !allocateArray(arena, candidateCount, intervals) ||
        !allocateArray(arena, candidateCount, placements))
    {
        return RDGCompileStatus::OutOfMemory;
    }

    gp::UInt32 count = 0u;
    for (gp::UInt32 slot = 0u; slot < slotCount; ++slot)
    {
        if (!isAliasable(slot))
        {
            continue;
        }
        RDGTransientInterval interval{ .firstOrder = firstOrder[slot], .lastOrder = discardOrder[slot] };
        const bool hasRequirements =
            (slot < input.textureCount)
                ? allocator.getRequirements(input.textures[slot].desc, interval)
                : allocator.getRequirements(input.buffers[slot - input.textureCount].desc, interval);
        if (hasRequirements)
        {
            candidates[count] = slot;
            ::new (intervals + count) RDGTransientInterval(interval);
            ++count;
        }
    }
    if (!packTransientIntervals(
            gp::ConstVectorView<RDGTransientInterval>(intervals, count), allocator.getHeapSize(), arena, placements
        ))
    {
        return RDGCompileStatus::OutOfMemory;
    }

    for (gp::UInt32 c = 0u; c < count; ++c)
    {
        if (placements[c].heapIndex == kInvalidTransientHeap)
        {
            continue;
        }
        const gp::UInt32 slot = candidates[c];
        if (slot < input.textureCount)
        {
            RDGTextureNode& node = input.textures[slot];
            const gp::UInt32 entry =
                allocator.acquireTexture(node.desc, node.name.baseView(), placements[c], intervals[c]);
            if (entry != RDGTransientAllocator::kInvalidEntry)
            {
                node.physicalTexture = allocator.getTexture(entry);
                node.transientEntry = entry;
                node.initialAccess = rhi::sync::ResourceAccess::Discard;
            }
        }
        else
        {
            RDGBufferNode& node = input.buffers[slot - input.textureCount];
            const gp::UInt32 entry =
                allocator.acquireBuffer(node.desc, node.name.baseView(), placements[c], intervals[c]);
            if (entry != RDGTransientAllocator::kInvalidEntry)
            {
                node.physicalBuffer = allocator.getBuffer(entry);
                node.transientEntry = entry;
                node.initialAccess = rhi::sync::ResourceAccess::Discard;
            }
        }
    }
    return RDGCompileStatus::Success;
}

/// @brief Creates the physical SRV/UAV of every view node whose parent resource is physically resolved.
[[nodiscard]] RDGCompileStatus
    createPhysicalViews(const RDGStageBInput& input, rhi::command::CommandListBase& cmdList) noexcept
{
    rhi::DynamicRHI* const dynamicRHI = rhi::getDynamicRHI();
    for (gp::UInt32 i = 0u; i < input.viewCount; ++i)
    {
        RDGViewNode& view = input.views[i];
        const bool isTexture = view.parentKind == RDGResourceKind::Texture;
        rhi::resource::Texture* const texture = isTexture ? input.textures[view.parentIndex].physicalTexture : nullptr;
        rhi::resource::Buffer* const buffer = isTexture ? nullptr : input.buffers[view.parentIndex].physicalBuffer;
        const bool hasParent = texture != nullptr || buffer != nullptr;
        const bool needsSRV = view.desc.isSRV() && view.physicalSRV == nullptr;
        const bool needsUAV = view.desc.isUAV() && view.physicalUAV == nullptr;
        if (!hasParent || (!needsSRV && !needsUAV))
        {
            // A view over a culled or unused resource is never bound, so it is never created.
            continue;
        }
        if (dynamicRHI == nullptr)
        {
            return RDGCompileStatus::ResourceCreationFailed;
        }

        if (needsSRV)
        {
            rhi::view::ShaderResourceViewRef srv =
                isTexture ? dynamicRHI->createShaderResourceView(cmdList, texture, view.desc)
                          : dynamicRHI->createShaderResourceView(cmdList, buffer, view.desc);
            if (!srv.isValid())
            {
                return RDGCompileStatus::ResourceCreationFailed;
            }
            view.physicalSRV = srv.detach();
        }
        else
        {
            rhi::view::UnorderedAccessViewRef uav =
                isTexture ? dynamicRHI->createUnorderedAccessView(cmdList, texture, view.desc)
                          : dynamicRHI->createUnorderedAccessView(cmdList, buffer, view.desc);
            if (!uav.isValid())
            {
                return RDGCompileStatus::ResourceCreationFailed;
            }
            view.physicalUAV = uav.detach();
        }
    }
    return RDGCompileStatus::Success;
}

/// @brief Binds the physical attachments of `pass` into its `renderPassInfo`.
void bindRenderPassTargets(const RDGStageBInput& input, RDGPassNode& pass) noexcept
{
    for (gp::UInt32 slot = 0u; slot < rhi::kMaxSimultaneousRenderTargets; ++slot)
    {
        rhi::command::RenderPassInfo::ColorEntry& entry = pass.renderPassInfo.colorRenderTargets[slot];
        if (pass.colorTargets[slot].isValid())
        {
            entry.renderTarget = input.textures[pass.colorTargets[slot].getIndex()].physicalTexture;
        }
        if (pass.colorResolveTargets[slot].isValid())
        {
            entry.resolveTarget = input.textures[pass.colorResolveTargets[slot].getIndex()].physicalTexture;
        }
    }
    if (pass.depthStencilTarget.isValid())
    {
        pass.renderPassInfo.depthStencilRenderTarget.depthStencilTarget =
            input.textures[pass.depthStencilTarget.getIndex()].physicalTexture;
    }
}

/// @brief Retires a transition that was never recorded and clears the pointer.
/// @param[in,out] transition Transition slot; reset to `nullptr`.
/// @param[in] srcPipeline Queue the transition was created to begin on.
/// @param[in] dstPipeline Queue the transition was created to end on.
void retireTransition(
    rhi::sync::Transition*& transition,
    const rhi::sync::PipelineStage srcPipeline,
    const rhi::sync::PipelineStage dstPipeline
) noexcept
{
    if (transition != nullptr)
    {
        rhi::sync::TransitionController::markBegin(transition, srcPipeline);
        rhi::sync::TransitionController::markEnd(transition, dstPipeline);
        transition = nullptr;
    }
}

/// @brief Allocates an exact arena slice for `count` infos; the caller fills it before `createBatchTransition()`.
/// @return Slice pointer, or `nullptr` when the arena is exhausted.
[[nodiscard]] rhi::sync::TransitionInfo*
    allocateInfoSlice(gp::memory::IAllocator& arena, const gp::UInt32 count) noexcept
{
    rhi::sync::TransitionInfo* infos = nullptr;
    return allocateArray(arena, count, infos) ? infos : nullptr;
}

/// @brief Creates the `Transition` covering an already filled info slice, from `srcPipeline` to `dstPipeline`.
/// @details Distinct pipelines make a cross-queue transition: the backend signals on the source queue at begin and
///          waits on the destination queue at end.
[[nodiscard]] RDGCompileStatus createBatchTransition(
    const rhi::sync::TransitionInfo* const infos,
    const gp::UInt32 count,
    const rhi::sync::PipelineStage srcPipeline,
    const rhi::sync::PipelineStage dstPipeline,
    rhi::sync::Transition*& outTransition,
    gp::ConstVectorView<rhi::sync::TransitionInfo>& outInfos,
    gp::UInt32& inOutTransitionCount,
    const gp::ConstVectorView<rhi::sync::TransientAliasingInfo> aliasingInfos = {}
) noexcept
{
    outInfos = gp::ConstVectorView<rhi::sync::TransitionInfo>(infos, count);
    const rhi::sync::TransitionCreateInfo createInfo(
        srcPipeline, dstPipeline, rhi::sync::TransitionCreateFlags::None, outInfos, aliasingInfos
    );
    outTransition = rhi::sync::TransitionController::create(createInfo);
    if (outTransition == nullptr)
    {
        return RDGCompileStatus::ResourceCreationFailed;
    }
    inOutTransitionCount += count;
    return RDGCompileStatus::Success;
}

/// @brief Scratch batch of transient acquire/discard entries riding on a prologue or the epilogue.
using AliasingInfoScratch = ArenaScratch<rhi::sync::TransientAliasingInfo>;

/// @brief Copies the scratch batch into an exact arena slice and creates its single-queue `Transition` on `pipeline`
///        (none when both the batch and `aliasScratch` are empty).
[[nodiscard]] RDGCompileStatus commitBatch(
    TransitionInfoScratch& scratch,
    AliasingInfoScratch& aliasScratch,
    gp::memory::IAllocator& arena,
    const rhi::sync::PipelineStage pipeline,
    rhi::sync::Transition*& outTransition,
    gp::ConstVectorView<rhi::sync::TransitionInfo>& outInfos,
    gp::UInt32& inOutTransitionCount
) noexcept
{
    outTransition = nullptr;
    outInfos = {};
    if (scratch.hasFailed() || aliasScratch.hasFailed())
    {
        return RDGCompileStatus::OutOfMemory;
    }

    const gp::UInt32 count = scratch.getCount();
    const gp::UInt32 aliasCount = aliasScratch.getCount();
    if (count == 0u && aliasCount == 0u)
    {
        return RDGCompileStatus::Success;
    }

    rhi::sync::TransitionInfo* const infos = allocateInfoSlice(arena, count);
    rhi::sync::TransientAliasingInfo* aliasInfos = nullptr;
    if ((count != 0u && infos == nullptr) || !allocateArray(arena, aliasCount, aliasInfos))
    {
        return RDGCompileStatus::OutOfMemory;
    }
    for (gp::UInt32 i = 0u; i < count; ++i)
    {
        ::new (infos + i) rhi::sync::TransitionInfo(scratch.getData()[i]);
    }
    for (gp::UInt32 i = 0u; i < aliasCount; ++i)
    {
        ::new (aliasInfos + i) rhi::sync::TransientAliasingInfo(aliasScratch.getData()[i]);
    }
    scratch.clear();
    aliasScratch.clear();
    return createBatchTransition(
        infos,
        count,
        pipeline,
        pipeline,
        outTransition,
        outInfos,
        inOutTransitionCount,
        gp::ConstVectorView<rhi::sync::TransientAliasingInfo>(aliasInfos, aliasCount)
    );
}

/// @brief Turns the consumer's deferred entries into one split `Transition` per distinct begin pass.
/// @details Entries are stably sorted by `beginAfterOrder` (insertion sort: a pass rarely defers more than a handful)
///          so each run shares one batch that begins after its producer and ends before `consumerOrder` on
///          `consumerPipeline`. A run whose producer ran on another queue becomes a cross-queue fork/join.
[[nodiscard]] RDGCompileStatus commitSplitBatches(
    ArenaScratch<SplitEntry>& splitScratch,
    ArenaScratch<RDGSplitTransition>& outSplits,
    gp::memory::IAllocator& arena,
    const gp::UInt32 consumerOrder,
    const rhi::sync::PipelineStage consumerPipeline,
    gp::UInt32& inOutTransitionCount
) noexcept
{
    if (splitScratch.hasFailed())
    {
        return RDGCompileStatus::OutOfMemory;
    }

    SplitEntry* const entries = splitScratch.getData();
    const gp::UInt32 count = splitScratch.getCount();
    for (gp::UInt32 i = 1u; i < count; ++i)
    {
        const SplitEntry entry = entries[i];
        gp::UInt32 j = i;
        for (; j > 0u && entries[j - 1u].beginAfterOrder > entry.beginAfterOrder; --j)
        {
            entries[j] = entries[j - 1u];
        }
        entries[j] = entry;
    }

    for (gp::UInt32 runBegin = 0u; runBegin < count;)
    {
        gp::UInt32 runEnd = runBegin + 1u;
        while (runEnd < count && entries[runEnd].beginAfterOrder == entries[runBegin].beginAfterOrder &&
               entries[runEnd].srcPipeline == entries[runBegin].srcPipeline)
        {
            ++runEnd;
        }

        const gp::UInt32 runCount = runEnd - runBegin;
        rhi::sync::TransitionInfo* const infos = allocateInfoSlice(arena, runCount);
        if (infos == nullptr)
        {
            return RDGCompileStatus::OutOfMemory;
        }
        for (gp::UInt32 i = 0u; i < runCount; ++i)
        {
            ::new (infos + i) rhi::sync::TransitionInfo(entries[runBegin + i].info);
        }

        RDGSplitTransition split{};
        split.beginAfterOrder = entries[runBegin].beginAfterOrder;
        split.endBeforeOrder = consumerOrder;
        split.srcPipeline = entries[runBegin].srcPipeline;
        split.dstPipeline = consumerPipeline;
        const RDGCompileStatus status = createBatchTransition(
            infos, runCount, split.srcPipeline, split.dstPipeline, split.transition, split.infos, inOutTransitionCount
        );
        if (status != RDGCompileStatus::Success)
        {
            return status;
        }
        outSplits.push(split);
        if (outSplits.hasFailed())
        {
            retireTransition(split.transition, split.srcPipeline, split.dstPipeline);
            return RDGCompileStatus::OutOfMemory;
        }
        runBegin = runEnd;
    }
    splitScratch.clear();
    return RDGCompileStatus::Success;
}

/// @brief Checks whether one attachment can stay bound across the boundary from `first` into `second`.
/// @details The merged pass keeps `first`'s load and store actions, so `second` must not clear or resolve, and
///          anything `second` loads or stores must already be stored by `first`.
[[nodiscard]] constexpr bool areAttachmentActionsMergeable(
    const rhi::command::RenderTargetActions first, const rhi::command::RenderTargetActions second
) noexcept
{
    using rhi::command::RenderTargetLoadAction;
    using rhi::command::RenderTargetStoreAction;
    const RenderTargetStoreAction firstStore = rhi::command::getStoreAction(first);
    const RenderTargetLoadAction secondLoad = rhi::command::getLoadAction(second);
    const RenderTargetStoreAction secondStore = rhi::command::getStoreAction(second);
    if (secondLoad == RenderTargetLoadAction::Clear || firstStore == RenderTargetStoreAction::MultisampleResolve ||
        secondStore == RenderTargetStoreAction::MultisampleResolve)
    {
        return false;
    }
    const bool secondNeedsContents =
        secondLoad == RenderTargetLoadAction::Load || secondStore == RenderTargetStoreAction::Store;
    return !secondNeedsContents || firstStore == RenderTargetStoreAction::Store;
}

/// @brief Checks whether a pass opens its own hardware render pass during execution.
[[nodiscard]] bool opensRenderPass(const RDGPassNode& pass) noexcept
{
    return (pass.flags & RDGPassFlags::Raster) != RDGPassFlags::None &&
           (pass.flags & RDGPassFlags::SkipRenderPass) == RDGPassFlags::None;
}

/// @brief Checks whether every prologue entry of `pass` only re-enters the attachment state it already holds.
/// @details Such a same-state write-after-write barrier is subsumed by rasterization order once both passes share one
///          render pass, so merging may drop it.
[[nodiscard]] bool isAttachmentSelfBarrierOnly(const RDGPassNode& pass) noexcept
{
    constexpr rhi::sync::ResourceAccess kAttachmentMask =
        rhi::sync::ResourceAccess::RTV | rhi::sync::ResourceAccess::DSVRead | rhi::sync::ResourceAccess::DSVWrite;
    const rhi::command::RenderPassInfo& info = pass.renderPassInfo;
    for (const rhi::sync::TransitionInfo& entry: pass.prologueTransitionInfos)
    {
        if (entry.type != rhi::sync::TransitionResourceType::Texture || entry.accessBefore != entry.accessAfter ||
            (entry.accessAfter & ~kAttachmentMask) != rhi::sync::ResourceAccess::None)
        {
            return false;
        }
        bool isAttachment = entry.texture == info.depthStencilRenderTarget.depthStencilTarget;
        for (gp::UInt32 slot = 0u; slot < rhi::kMaxSimultaneousRenderTargets && !isAttachment; ++slot)
        {
            isAttachment = entry.texture == info.colorRenderTargets[slot].renderTarget;
        }
        if (!isAttachment)
        {
            return false;
        }
    }
    return true;
}

/// @brief Checks whether `second` can continue the hardware render pass of `first`, its predecessor in order.
/// @details Requires identical attachments with no resolves, no queries or shading-rate image, and no barrier at the
///          boundary (a barrier cannot be recorded inside a render pass).
[[nodiscard]] bool
    canMergeRasterPasses(const RDGPassNode& first, const RDGPassNode& second, const bool hasBoundaryBarrier) noexcept
{
    if (hasBoundaryBarrier || !opensRenderPass(first) || !opensRenderPass(second))
    {
        return false;
    }

    const rhi::command::RenderPassInfo& a = first.renderPassInfo;
    const rhi::command::RenderPassInfo& b = second.renderPassInfo;
    if (a.occlusionQueries || b.occlusionQueries || a.multiViewCount != b.multiViewCount ||
        a.shadingRateTexture.isValid() || b.shadingRateTexture.isValid())
    {
        return false;
    }

    bool hasAttachment = false;
    for (gp::UInt32 slot = 0u; slot < rhi::kMaxSimultaneousRenderTargets; ++slot)
    {
        const rhi::command::RenderPassInfo::ColorEntry& ca = a.colorRenderTargets[slot];
        const rhi::command::RenderPassInfo::ColorEntry& cb = b.colorRenderTargets[slot];
        if (ca.renderTarget != cb.renderTarget || ca.arraySlice != cb.arraySlice || ca.mipIndex != cb.mipIndex ||
            ca.resolveTarget != nullptr || cb.resolveTarget != nullptr)
        {
            return false;
        }
        if (ca.renderTarget != nullptr)
        {
            hasAttachment = true;
            if (!areAttachmentActionsMergeable(ca.action, cb.action))
            {
                return false;
            }
        }
    }

    const rhi::command::RenderPassInfo::DepthStencilEntry& da = a.depthStencilRenderTarget;
    const rhi::command::RenderPassInfo::DepthStencilEntry& db = b.depthStencilRenderTarget;
    if (da.depthStencilTarget != db.depthStencilTarget || da.resolveTarget != nullptr || db.resolveTarget != nullptr ||
        da.exclusiveDepthStencil != db.exclusiveDepthStencil)
    {
        return false;
    }
    if (da.depthStencilTarget != nullptr)
    {
        hasAttachment = true;
        if (!areAttachmentActionsMergeable(
                rhi::command::getDepthActions(da.action), rhi::command::getDepthActions(db.action)
            ) ||
            !areAttachmentActionsMergeable(
                rhi::command::getStencilActions(da.action), rhi::command::getStencilActions(db.action)
            ))
        {
            return false;
        }
    }
    return hasAttachment;
}

/// @brief Moves every subresource still owned by another queue back to `kHomePipeline`, keeping its access.
/// @details The join that lets the pool, the next graph, and deferred deletion assume graphics-queue ownership.
void joinToHomePipeline(
    SubresourceStateTracker& tracker, const SubresourceLayout& layout, DiffEmitContext& emitContext
) noexcept
{
    const auto join = [&tracker, &emitContext](
                          const rhi::sync::SubresourceRange& range, const rhi::sync::ResourceAccess access
                      ) -> void
    {
        static_cast<void>(tracker.transition(
            range, access, kHomePipeline, kInvalidPassOrder, RDGEdgeFlags::NoUAVBarrier, &emitDiff, &emitContext
        ));
    };

    if (tracker.isUniform())
    {
        const SubresourceState state = tracker.getUniformState();
        if (state.pipeline != kHomePipeline)
        {
            join(rhi::sync::SubresourceRange{}, state.access);
        }
        return;
    }
    for (gp::UInt16 plane = 0u; plane < layout.planeCount; ++plane)
    {
        for (gp::UInt16 slice = 0u; slice < layout.arraySize; ++slice)
        {
            for (gp::UInt16 mip = 0u; mip < layout.mipCount; ++mip)
            {
                const SubresourceState state = tracker.getSubresourceState(mip, slice, plane);
                if (state.pipeline != kHomePipeline)
                {
                    join(rhi::sync::SubresourceRange(mip, slice, plane), state.access);
                }
            }
        }
    }
}

}   // namespace

RDGCompileStatus compileGraphStageB(
    const RDGStageBInput& input,
    RDGCompiledGraph& graph,
    RDGResourcePool& pool,
    rhi::command::CommandListBase& cmdList,
    gp::memory::IAllocator& frameArena,
    gp::UInt32& outTransitionCount
) noexcept
{
    outTransitionCount = 0u;
    releaseCompiledTransitions(input, graph);
    graph.epilogueTransitionInfos = {};
    graph.mergedPassCount = 0u;
    graph.asyncComputePassCount = 0u;
    graph.transientRequestedBytes = 0u;
    graph.transientAliasedBytes = 0u;
    for (gp::UInt32 i = 0u; i < input.passCount; ++i)
    {
        input.passes[i].prologueTransitionInfos = {};
        input.passes[i].isMergedWithPrevious = false;
        input.passes[i].pipeline = kHomePipeline;
    }
    const bool isAsyncEnabled = isAsyncComputeEnabled();
    // Serialized debug modes wait or bisect between passes: no barrier half or render pass may span a pass boundary.
    const bool isSerialized = isSerializedExecutionEnabled();
    for (gp::UInt32 order = 0u; order < graph.livePassCount; ++order)
    {
        RDGPassNode& pass = input.passes[graph.passOrder[order]];
        pass.pipeline = resolvePassPipeline(pass.flags, isAsyncEnabled);
        if (pass.pipeline != kHomePipeline)
        {
            ++graph.asyncComputePassCount;
        }
    }

    const gp::UInt32 slotCount = input.textureCount + input.bufferCount + input.accelStructCount;
    bool* isUsed = nullptr;
    PendingRead* pendingReads = nullptr;
    gp::UInt32* readBase = nullptr;
    if (!allocateArray(frameArena, slotCount, isUsed) || !allocateArray(frameArena, slotCount, pendingReads) ||
        !allocateArray(frameArena, input.passCount, readBase))
    {
        return RDGCompileStatus::OutOfMemory;
    }
    for (gp::UInt32 slot = 0u; slot < slotCount; ++slot)
    {
        isUsed[slot] = false;
        ::new (pendingReads + slot) PendingRead{};
    }

    // Texture and buffer lifetimes in compiled order drive transient aliasing: acquire at `firstOrder`, discard at
    // `discardOrder`, both on graphics (indexed by slot; acceleration structures are never transient).
    const gp::UInt32 aliasSlotCount = input.textureCount + input.bufferCount;
    gp::UInt32* firstOrder = nullptr;
    gp::UInt32* lastOrder = nullptr;
    gp::UInt32* discardOrder = nullptr;
    gp::UInt32* nextHomeOrder = nullptr;
    gp::UInt32* prevHomeOrder = nullptr;
    bool* hasAliasingOps = nullptr;
    if (!allocateArray(frameArena, aliasSlotCount, firstOrder) ||
        !allocateArray(frameArena, aliasSlotCount, lastOrder) ||
        !allocateArray(frameArena, aliasSlotCount, discardOrder) ||
        !allocateArray(frameArena, graph.livePassCount + 1u, nextHomeOrder) ||
        !allocateArray(frameArena, graph.livePassCount + 1u, prevHomeOrder) ||
        !allocateArray(frameArena, graph.livePassCount + 1u, hasAliasingOps))
    {
        return RDGCompileStatus::OutOfMemory;
    }
    for (gp::UInt32 slot = 0u; slot < aliasSlotCount; ++slot)
    {
        firstOrder[slot] = kInvalidPassOrder;
        lastOrder[slot] = 0u;
    }

    // Only resources touched by a live pass get physical memory, views, and state tracking.
    gp::UInt32 totalReadCount = 0u;
    for (gp::UInt32 order = 0u; order < graph.livePassCount; ++order)
    {
        const RDGPassNode& pass = input.passes[graph.passOrder[order]];
        readBase[graph.passOrder[order]] = totalReadCount;
        totalReadCount += static_cast<gp::UInt32>(pass.reads.size());
        const auto markUsed = [&](const RDGResourceAccessEdge& edge) -> void
        {
            const gp::UInt32 slot = getResourceSlot(input, edge);
            isUsed[slot] = true;
            if (slot < aliasSlotCount)
            {
                firstOrder[slot] = (firstOrder[slot] == kInvalidPassOrder) ? order : firstOrder[slot];
                lastOrder[slot] = order;
            }
        };
        for (const RDGResourceAccessEdge& edge: pass.reads)
        {
            markUsed(edge);
        }
        for (const RDGResourceAccessEdge& edge: pass.writes)
        {
            markUsed(edge);
        }
    }
    nextHomeOrder[graph.livePassCount] = graph.livePassCount;
    for (gp::UInt32 order = graph.livePassCount; order-- > 0u;)
    {
        const bool isHome = input.passes[graph.passOrder[order]].pipeline == kHomePipeline;
        nextHomeOrder[order] = isHome ? order : nextHomeOrder[order + 1u];
        hasAliasingOps[order] = false;
    }
    hasAliasingOps[graph.livePassCount] = false;
    gp::UInt32 lastHomeOrder = kInvalidPassOrder;
    for (gp::UInt32 order = 0u; order <= graph.livePassCount; ++order)
    {
        prevHomeOrder[order] = lastHomeOrder;
        const bool isHome =
            order < graph.livePassCount && input.passes[graph.passOrder[order]].pipeline == kHomePipeline;
        lastHomeOrder = isHome ? order : lastHomeOrder;
    }
    const auto isAsyncOrder = [&input, &graph](const gp::UInt32 order) -> bool
    {
        return input.passes[graph.passOrder[order]].pipeline != kHomePipeline;
    };
    for (gp::UInt32 slot = 0u; slot < aliasSlotCount; ++slot)
    {
        if (firstOrder[slot] == kInvalidPassOrder)
        {
            discardOrder[slot] = kInvalidPassOrder;
            continue;
        }
        // Fork: an async compute first user acquires on graphics at the last graphics pass before it; its first
        // transition is then a queue crossing that waits on that pass. Without one, the slot stays committed.
        if (isAsyncOrder(firstOrder[slot]))
        {
            firstOrder[slot] = prevHomeOrder[firstOrder[slot]];
        }
        // Join: the epilogue already waits on every queue, so an async compute last user is discarded there rather
        // than making the next graphics pass wait on the compute queue mid-frame.
        discardOrder[slot] = isAsyncOrder(lastOrder[slot]) ? graph.livePassCount : nextHomeOrder[lastOrder[slot] + 1u];
    }

    RDGTransientAllocator& transientAllocator = pool.getTransientAllocator();
    RDGCompileStatus status = RDGCompileStatus::Success;
    if (transientAllocator.beginCompile())
    {
        status = placeTransientResources(input, transientAllocator, frameArena, isUsed, firstOrder, discardOrder);
        if (status != RDGCompileStatus::Success)
        {
            return status;
        }
    }
    const auto isAliased = [&input, isUsed](const gp::UInt32 slot) -> bool
    {
        return isUsed[slot] && getTransientEntry(input, slot) != RDGTransientAllocator::kInvalidEntry;
    };

    // Telemetry: one allocation per aliased resource versus the bytes their heaps actually span.
    gp::UInt64* heapHighWater = nullptr;
    const gp::UInt32 heapCount = transientAllocator.getHeapCount();
    if (!allocateArray(frameArena, heapCount, heapHighWater))
    {
        return RDGCompileStatus::OutOfMemory;
    }
    for (gp::UInt32 heap = 0u; heap < heapCount; ++heap)
    {
        heapHighWater[heap] = 0u;
    }
    for (gp::UInt32 slot = 0u; slot < aliasSlotCount; ++slot)
    {
        if (!isAliased(slot))
        {
            continue;
        }
        const gp::UInt32 entry = getTransientEntry(input, slot);
        const RDGTransientPlacement placement = transientAllocator.getPlacement(entry);
        const gp::UInt64 end = placement.offset + transientAllocator.getSize(entry);
        graph.transientRequestedBytes += transientAllocator.getSize(entry);
        if (placement.heapIndex < heapCount && end > heapHighWater[placement.heapIndex])
        {
            heapHighWater[placement.heapIndex] = end;
        }
    }
    for (gp::UInt32 heap = 0u; heap < heapCount; ++heap)
    {
        graph.transientAliasedBytes += heapHighWater[heap];
    }

    status = leasePhysicalResources(input, isUsed, pool, cmdList);
    if (status != RDGCompileStatus::Success)
    {
        return status;
    }
    status = createPhysicalViews(input, cmdList);
    if (status != RDGCompileStatus::Success)
    {
        return status;
    }
    for (gp::UInt32 order = 0u; order < graph.livePassCount; ++order)
    {
        bindRenderPassTargets(input, input.passes[graph.passOrder[order]]);
    }

    // Reverse walk: each read takes the union of the same-range reads after it on its queue, up to the next write of
    // its resource. A queue crossing emits its own transition, and the compute queue rejects graphics stages.
    rhi::sync::ResourceAccess* coalescedReads = nullptr;
    if (!allocateArray(frameArena, totalReadCount, coalescedReads))
    {
        return RDGCompileStatus::OutOfMemory;
    }
    for (gp::UInt32 order = graph.livePassCount; order-- > 0u;)
    {
        const gp::UInt32 passIndex = graph.passOrder[order];
        const RDGPassNode& pass = input.passes[passIndex];
        for (const RDGResourceAccessEdge& edge: pass.writes)
        {
            pendingReads[getResourceSlot(input, edge)].isValid = false;
        }
        for (gp::UInt32 i = 0u; i < static_cast<gp::UInt32>(pass.reads.size()); ++i)
        {
            const RDGResourceAccessEdge& edge = pass.reads[i];
            PendingRead& run = pendingReads[getResourceSlot(input, edge)];
            rhi::sync::ResourceAccess access = edge.access;
            // Only shader-resource reads share one layout; copy/present/indirect reads need their own state.
            if (run.isValid && run.pipeline == pass.pipeline && isSameRange(run.range, edge.subresource) &&
                isShaderResourceRead(access) && isShaderResourceRead(run.access))
            {
                access = access | run.access;
            }
            coalescedReads[readBase[passIndex] + i] = access;
            run.range = edge.subresource;
            run.access = access;
            run.pipeline = pass.pipeline;
            run.isValid = true;
        }
    }

    TrackerArray trackers{};
    if (!allocateArray(frameArena, slotCount, trackers.data))
    {
        return RDGCompileStatus::OutOfMemory;
    }
    for (gp::UInt32 slot = 0u; slot < slotCount; ++slot)
    {
        ::new (trackers.data + slot) SubresourceStateTracker();
        ++trackers.count;
        if (!isUsed[slot])
        {
            continue;
        }

        const ResourceSlotInfo info = describeSlot(input, slot);
        if (info.initialAccess == rhi::sync::ResourceAccess::Unknown)
        {
            // An imported resource must declare its real state; guessing would emit an `Unknown` barrier.
            return RDGCompileStatus::ValidationFailed;
        }
        trackers.data[slot].initialize(info.layout, info.initialAccess, kHomePipeline, &frameArena);
    }

    TransitionInfoScratch scratch(frameArena);
    AliasingInfoScratch aliasScratch(frameArena);
    ArenaScratch<SplitEntry> splitScratch(frameArena);
    ArenaScratch<RDGSplitTransition> splits(frameArena);
    DiffEmitContext emitContext{};
    emitContext.scratch = &scratch;
    emitContext.splitScratch = &splitScratch;
    emitContext.allowSamePipelineSplit = !isSerialized;
    const auto solveEdge = [&input, &trackers, &emitContext](
                               const RDGResourceAccessEdge& edge,
                               const rhi::sync::ResourceAccess access,
                               const rhi::sync::PipelineStage pipeline,
                               const gp::UInt32 passOrder
                           ) -> void
    {
        const gp::UInt32 slot = getResourceSlot(input, edge);
        emitContext.target = describeSlot(input, slot).target;
        static_cast<void>(trackers.data[slot].transition(
            edge.subresource, access, pipeline, passOrder, edge.flags, &emitDiff, &emitContext
        ));
    };

    // Discards ride on the prologue at `discardOrder`, acquires on the prologue at `firstOrder` (the first use, or the
    // fork before an async compute first use). Packing keeps the
    // next occupant of the same bytes strictly after the discard, so every overlap has finished discarding.
    const auto emitAliasingOps = [&](const gp::UInt32 order) -> RDGCompileStatus
    {
        const bool previousAllowSplit = emitContext.allowSamePipelineSplit;
        emitContext.allowSamePipelineSplit = false;
        for (gp::UInt32 slot = 0u; slot < aliasSlotCount; ++slot)
        {
            if (!isAliased(slot) || discardOrder[slot] != order)
            {
                continue;
            }
            const PhysicalTarget target = describeSlot(input, slot).target;
            emitContext.target = target;
            static_cast<void>(trackers.data[slot].transition(
                rhi::sync::SubresourceRange{},
                rhi::sync::ResourceAccess::Discard,
                kHomePipeline,
                order,
                RDGEdgeFlags::NoUAVBarrier,
                &emitDiff,
                &emitContext
            ));
            aliasScratch.push(
                target.kind == RDGResourceKind::Texture ? rhi::sync::TransientAliasingInfo::discard(target.texture)
                                                        : rhi::sync::TransientAliasingInfo::discard(target.buffer)
            );
            transientAllocator.markDiscarded(getTransientEntry(input, slot));
        }
        emitContext.allowSamePipelineSplit = previousAllowSplit;

        for (gp::UInt32 slot = 0u; slot < aliasSlotCount; ++slot)
        {
            if (!isAliased(slot) || firstOrder[slot] != order)
            {
                continue;
            }
            const rhi::sync::TransientAliasingInfo acquire =
                transientAllocator.buildAcquire(getTransientEntry(input, slot), frameArena);
            if (acquire.resource == nullptr)
            {
                return RDGCompileStatus::OutOfMemory;
            }
            aliasScratch.push(acquire);
            // Barrier-free Discard -> Discard touch stamping `order` as the last access, so a first use on async
            // compute begins its queue crossing after this acquire.
            emitContext.target = describeSlot(input, slot).target;
            static_cast<void>(trackers.data[slot].transition(
                rhi::sync::SubresourceRange{},
                rhi::sync::ResourceAccess::Discard,
                kHomePipeline,
                order,
                RDGEdgeFlags::NoUAVBarrier,
                &emitDiff,
                &emitContext
            ));
        }
        hasAliasingOps[order] = aliasScratch.getCount() != 0u;
        return RDGCompileStatus::Success;
    };

    for (gp::UInt32 order = 0u; order < graph.livePassCount; ++order)
    {
        const gp::UInt32 passIndex = graph.passOrder[order];
        RDGPassNode& pass = input.passes[passIndex];
        emitContext.consumerOrder = order;
        status = emitAliasingOps(order);
        if (status != RDGCompileStatus::Success)
        {
            return status;
        }
        for (gp::UInt32 i = 0u; i < static_cast<gp::UInt32>(pass.reads.size()); ++i)
        {
            solveEdge(pass.reads[i], coalescedReads[readBase[passIndex] + i], pass.pipeline, order);
        }
        for (const RDGResourceAccessEdge& edge: pass.writes)
        {
            solveEdge(edge, edge.access, pass.pipeline, order);
        }
        status = commitBatch(
            scratch,
            aliasScratch,
            frameArena,
            pass.pipeline,
            pass.prologueTransition,
            pass.prologueTransitionInfos,
            outTransitionCount
        );
        if (status != RDGCompileStatus::Success)
        {
            return status;
        }
        // Publish after every commit so a later failure still lets `releaseCompiledTransitions()` retire them.
        status = commitSplitBatches(splitScratch, splits, frameArena, order, pass.pipeline, outTransitionCount);
        graph.splitTransitions = splits.getData();
        graph.splitTransitionCount = splits.getCount();
        if (status != RDGCompileStatus::Success)
        {
            return status;
        }
    }

    // Epilogue: honor declared final states, join async compute work back to graphics, and re-unify split pooled
    // resources so the pool can record one state. Queue crossings become splits ending before the epilogue.
    emitContext.consumerOrder = graph.livePassCount;
    emitContext.allowSamePipelineSplit = false;
    status = emitAliasingOps(graph.livePassCount);
    if (status != RDGCompileStatus::Success)
    {
        return status;
    }
    for (gp::UInt32 slot = 0u; slot < slotCount; ++slot)
    {
        // Aliased resources end discarded on graphics; they have no pool lease to update.
        if (!isUsed[slot] || isAliased(slot))
        {
            continue;
        }

        SubresourceStateTracker& tracker = trackers.data[slot];
        const ResourceSlotInfo info = describeSlot(input, slot);
        emitContext.target = info.target;
        rhi::sync::ResourceAccess finalAccess = info.finalAccess;
        if (finalAccess == rhi::sync::ResourceAccess::Unknown && info.lifetime != RDGResourceLifetime::External &&
            !tracker.isUniform())
        {
            finalAccess = tracker.getSubresourceState(0u, 0u, 0u).access;
        }
        if (finalAccess != rhi::sync::ResourceAccess::Unknown)
        {
            static_cast<void>(tracker.transition(
                rhi::sync::SubresourceRange{},
                finalAccess,
                kHomePipeline,
                kInvalidPassOrder,
                // The epilogue only changes state: a subresource already in its final UAV state needs no barrier, and
                // a wider read state must still narrow to the declared final access the next import assumes.
                RDGEdgeFlags::NoUAVBarrier | RDGEdgeFlags::ExactState,
                &emitDiff,
                &emitContext
            ));
        }
        joinToHomePipeline(tracker, info.layout, emitContext);

        const SubresourceState& endState = tracker.getUniformState();
        if (info.target.kind == RDGResourceKind::Texture && info.lifetime != RDGResourceLifetime::External)
        {
            static_cast<void>(pool.getTexturePool().updateTrackedState(
                input.textures[slot].pooledHandle, endState.access, endState.pipeline
            ));
        }
        else if (info.target.kind == RDGResourceKind::Buffer && info.lifetime != RDGResourceLifetime::External)
        {
            static_cast<void>(pool.getBufferPool().updateTrackedState(
                input.buffers[slot - input.textureCount].pooledHandle, endState.access, endState.pipeline
            ));
        }
    }
    status =
        commitSplitBatches(splitScratch, splits, frameArena, graph.livePassCount, kHomePipeline, outTransitionCount);
    graph.splitTransitions = splits.getData();
    graph.splitTransitionCount = splits.getCount();
    if (status != RDGCompileStatus::Success)
    {
        return status;
    }

    // Splits are produced in consumer order; a counting sort by producer gives the executor its begin sequence.
    // Begin slot 0 holds splits beginning before the first pass; slot `order + 1` those beginning after `order`.
    const auto getBeginSlot = [](const gp::UInt32 beginAfterOrder) -> gp::UInt32
    {
        return (beginAfterOrder == kInvalidPassOrder) ? 0u : beginAfterOrder + 1u;
    };
    gp::UInt32* beginOrder = nullptr;
    gp::UInt32* beginCursor = nullptr;
    if (!allocateArray(frameArena, graph.splitTransitionCount, beginOrder) ||
        !allocateArray(frameArena, graph.livePassCount + 2u, beginCursor))
    {
        return RDGCompileStatus::OutOfMemory;
    }
    for (gp::UInt32 slot = 0u; slot <= graph.livePassCount + 1u; ++slot)
    {
        beginCursor[slot] = 0u;
    }
    for (gp::UInt32 i = 0u; i < graph.splitTransitionCount; ++i)
    {
        ++beginCursor[getBeginSlot(graph.splitTransitions[i].beginAfterOrder) + 1u];
    }
    for (gp::UInt32 slot = 1u; slot <= graph.livePassCount + 1u; ++slot)
    {
        beginCursor[slot] += beginCursor[slot - 1u];
    }
    // One entry per pass plus the epilogue boundary.
    bool* hasSplitBoundary = nullptr;
    if (!allocateArray(frameArena, graph.livePassCount + 1u, hasSplitBoundary))
    {
        return RDGCompileStatus::OutOfMemory;
    }
    for (gp::UInt32 order = 0u; order <= graph.livePassCount; ++order)
    {
        hasSplitBoundary[order] = false;
    }
    for (gp::UInt32 i = 0u; i < graph.splitTransitionCount; ++i)
    {
        const RDGSplitTransition& split = graph.splitTransitions[i];
        const gp::UInt32 beginSlot = getBeginSlot(split.beginAfterOrder);
        beginOrder[beginCursor[beginSlot]++] = i;
        // A boundary sits before each pass: ending before `endBeforeOrder`, or beginning after its predecessor.
        hasSplitBoundary[split.endBeforeOrder] = true;
        hasSplitBoundary[beginSlot] = true;
    }
    graph.splitBeginOrder = beginOrder;

    // Adjacent raster passes drawing into the same attachments share one hardware render pass.
    for (gp::UInt32 order = 1u; order < graph.livePassCount; ++order)
    {
        RDGPassNode& pass = input.passes[graph.passOrder[order]];
        const bool hasBoundaryBarrier =
            hasSplitBoundary[order] || hasAliasingOps[order] || !isAttachmentSelfBarrierOnly(pass);
        if (!isSerialized && canMergeRasterPasses(input.passes[graph.passOrder[order - 1u]], pass, hasBoundaryBarrier))
        {
            outTransitionCount -= static_cast<gp::UInt32>(pass.prologueTransitionInfos.size());
            retireTransition(pass.prologueTransition, pass.pipeline, pass.pipeline);
            pass.prologueTransitionInfos = {};
            pass.isMergedWithPrevious = true;
            ++graph.mergedPassCount;
        }
    }

    return commitBatch(
        scratch,
        aliasScratch,
        frameArena,
        kHomePipeline,
        graph.epilogueTransition,
        graph.epilogueTransitionInfos,
        outTransitionCount
    );
}

void releaseCompiledTransitions(const RDGStageBInput& input, RDGCompiledGraph& graph) noexcept
{
    for (gp::UInt32 i = 0u; i < input.passCount; ++i)
    {
        retireTransition(input.passes[i].prologueTransition, input.passes[i].pipeline, input.passes[i].pipeline);
    }
    retireTransition(graph.epilogueTransition, kHomePipeline, kHomePipeline);
    for (gp::UInt32 i = 0u; i < graph.splitTransitionCount; ++i)
    {
        RDGSplitTransition& split = graph.splitTransitions[i];
        retireTransition(split.transition, split.srcPipeline, split.dstPipeline);
    }
    // The split table lives in the frame arena; forget it so a later frame never walks reclaimed memory.
    graph.splitTransitions = nullptr;
    graph.splitBeginOrder = nullptr;
    graph.splitTransitionCount = 0u;
}

void releasePhysicalViews(const RDGStageBInput& input) noexcept
{
    for (gp::UInt32 i = 0u; i < input.viewCount; ++i)
    {
        RDGViewNode& view = input.views[i];
        rhi::view::ShaderResourceViewRef srv{};
        srv.adopt(view.physicalSRV);
        rhi::view::UnorderedAccessViewRef uav{};
        uav.adopt(view.physicalUAV);
        view.physicalSRV = nullptr;
        view.physicalUAV = nullptr;
    }
}

}   // namespace gp::rdg
