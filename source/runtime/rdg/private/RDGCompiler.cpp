// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "RDGCompiler.hpp"
#include "memory/MemoryBase.hpp"
#include "RDGPass.hpp"
#include "RDGResources.hpp"
#include "resources/TextureEnums.hpp"
#include "RHIPixelFormat.hpp"
#include "SubresourceStateTracker.hpp"
#include "sync/TransitionDesc.hpp"
#include <algorithm>
#include <functional>

namespace gp::rdg
{

namespace
{

/// @brief Initial capacity of the synthesized edge array when the graph has fewer passes than this.
constexpr gp::UInt32 kInitialEdgeCapacity = 32u;

/// @brief Access history of one subresource while edges are synthesized in declaration order.
struct SubresourceHistory
{
    /// @brief Declaration index of the last pass that wrote this subresource.
    gp::UInt32 lastWriter{ kInvalidPassOrder };

    /// @brief Head of the intrusive list of readers since `lastWriter` (index into the reader pool).
    gp::UInt32 readerHead{ kInvalidPassOrder };
};

/// @brief Intrusive singly linked reader list node carved from one exactly-sized pool.
struct ReaderLink
{
    /// @brief Declaration index of the reading pass.
    gp::UInt32 pass{ 0u };

    /// @brief Next reader in the list (`kInvalidPassOrder` terminates).
    gp::UInt32 next{ kInvalidPassOrder };
};

/// @brief Half-open subresource box `[begin, end)` per axis resolved from a `SubresourceRange`.
struct SubresourceBox
{
    gp::UInt16 mipBegin{ 0u };
    gp::UInt16 mipEnd{ 1u };
    gp::UInt16 sliceBegin{ 0u };
    gp::UInt16 sliceEnd{ 1u };
    gp::UInt16 planeBegin{ 0u };
    gp::UInt16 planeEnd{ 1u };

    /// @brief Returns the number of subresources covered by the box.
    /// @return Product of the three axis extents.
    [[nodiscard]] gp::UInt32 getCount() const noexcept
    {
        return static_cast<gp::UInt32>(mipEnd - mipBegin) * static_cast<gp::UInt32>(sliceEnd - sliceBegin) *
               static_cast<gp::UInt32>(planeEnd - planeBegin);
    }
};

/// @brief Allocates an uninitialized array of `count` trivially destructible elements from `arena`.
/// @param[in,out] arena Frame arena.
/// @param[in] count Element count (zero yields `nullptr` and succeeds).
/// @param[out] outData Receives the array.
/// @return False only when a non-empty allocation fails.
template <typename InElementType>
[[nodiscard]] bool
    allocateArray(gp::memory::IAllocator& arena, const gp::UInt32 count, InElementType*& outData) noexcept
{
    outData = nullptr;
    if (count == 0u)
    {
        return true;
    }

    const gp::UInt32 alignment = static_cast<gp::UInt32>(
        alignof(InElementType) > gp::memory::kMinimumAlignment ? alignof(InElementType) : gp::memory::kMinimumAlignment
    );
    outData =
        static_cast<InElementType*>(arena.allocate(static_cast<gp::USize>(count) * sizeof(InElementType), alignment));
    return outData != nullptr;
}

/// @brief Computes the subresource grid of a texture node (cube faces fold into array slices).
/// @param[in] node Texture node.
/// @return Mip x slice x plane layout.
[[nodiscard]] SubresourceLayout getTextureLayout(const RDGTextureNode& node) noexcept
{
    const gp::UInt32 faceCount = node.desc.isTextureCube() ? rhi::resource::kCubeFaceCount : 1u;
    return SubresourceLayout::forTexture(
        static_cast<gp::UInt16>(node.desc.numMips),
        static_cast<gp::UInt16>(static_cast<gp::UInt32>(node.desc.arraySize) * faceCount),
        static_cast<gp::UInt16>(rhi::isStencilFormat(node.desc.format) ? 2u : 1u)
    );
}

/// @brief Resolves one axis of a `SubresourceRange` against its extent.
/// @param[in] index Axis index or `SubresourceRange::kAllSubresources`.
/// @param[in] extent Axis extent.
/// @param[out] outBegin Receives the first covered index.
/// @param[out] outEnd Receives one past the last covered index.
/// @return False when `index` lies outside `[0, extent)`.
[[nodiscard]] bool
    resolveAxis(const gp::UInt16 index, const gp::UInt16 extent, gp::UInt16& outBegin, gp::UInt16& outEnd) noexcept
{
    if (index == rhi::sync::SubresourceRange::kAllSubresources)
    {
        outBegin = 0u;
        outEnd = extent;
        return true;
    }
    outBegin = index;
    outEnd = static_cast<gp::UInt16>(index + 1u);
    return index < extent;
}

/// @brief Edge resolved to a contiguous block of subresource history slots.
struct ResolvedEdge
{
    /// @brief First history slot of the edge's resource.
    gp::UInt32 slotBase{ 0u };

    /// @brief Subresource grid of the resource.
    SubresourceLayout layout{};

    /// @brief Subresources touched by the edge.
    SubresourceBox box{};
};

/// @brief Frame-arena state shared by the edge synthesis passes.
class EdgeSynthesizer final
{
public:
    /// @brief Binds the synthesizer to the compile input and frame arena.
    /// @param[in] input Setup-phase tables.
    /// @param[in,out] arena Frame arena.
    EdgeSynthesizer(const RDGCompileInput& input, gp::memory::IAllocator& arena) noexcept
        : m_input(input)
        , m_arena(arena)
    {}

    /// @brief Validates every edge, sizes the history tables, and allocates them.
    /// @return `Success`, `InvalidHandle`, `ValidationFailed`, or `OutOfMemory`.
    [[nodiscard]] RDGCompileStatus prepare() noexcept
    {
        if (!allocateArray(m_arena, m_input.textureCount, m_textureSlotBase))
        {
            return RDGCompileStatus::OutOfMemory;
        }

        // Textures own a mip x slice x plane grid; buffers and BVHs a single slot each, laid out after the textures.
        gp::UInt32 slotCount = 0u;
        for (gp::UInt32 i = 0u; i < m_input.textureCount; ++i)
        {
            m_textureSlotBase[i] = slotCount;
            slotCount += getTextureLayout(m_input.textures[i]).getTotalSubresourceCount();
        }
        m_bufferSlotBase = slotCount;
        m_accelStructSlotBase = slotCount + m_input.bufferCount;
        slotCount += m_input.bufferCount + m_input.accelStructCount;

        // Exact reader pool size: every read edge pushes one link per covered subresource.
        gp::UInt32 readerLinkCount = 0u;
        for (gp::UInt32 passIndex = 0u; passIndex < m_input.passCount; ++passIndex)
        {
            const RDGPassNode& pass = m_input.passes[passIndex];
            for (const RDGResourceAccessEdge& edge: pass.reads)
            {
                ResolvedEdge resolved{};
                const RDGCompileStatus status = resolveEdge(edge, resolved);
                if (status != RDGCompileStatus::Success)
                {
                    return status;
                }
                readerLinkCount += resolved.box.getCount();
            }
            for (const RDGResourceAccessEdge& edge: pass.writes)
            {
                ResolvedEdge resolved{};
                const RDGCompileStatus status = resolveEdge(edge, resolved);
                if (status != RDGCompileStatus::Success)
                {
                    return status;
                }
            }
        }

        const gp::UInt32 edgeCapacity =
            m_input.passCount > kInitialEdgeCapacity ? m_input.passCount : kInitialEdgeCapacity;
        if (!allocateArray(m_arena, slotCount, m_history) || !allocateArray(m_arena, readerLinkCount, m_readers) ||
            !allocateArray(m_arena, m_input.passCount, m_stampConsumer) ||
            !allocateArray(m_arena, m_input.passCount, m_stampEdge) || !allocateArray(m_arena, edgeCapacity, m_edges))
        {
            return RDGCompileStatus::OutOfMemory;
        }

        for (gp::UInt32 i = 0u; i < slotCount; ++i)
        {
            m_history[i] = SubresourceHistory{};
        }
        for (gp::UInt32 i = 0u; i < m_input.passCount; ++i)
        {
            m_stampConsumer[i] = kInvalidPassOrder;
        }
        m_edgeCapacity = edgeCapacity;
        return RDGCompileStatus::Success;
    }

    /// @brief Replays every pass's accesses in declaration order, emitting RAW/WAW/WAR edges.
    /// @return `Success` or `OutOfMemory`.
    [[nodiscard]] RDGCompileStatus run() noexcept
    {
        for (gp::UInt32 passIndex = 0u; passIndex < m_input.passCount; ++passIndex)
        {
            const RDGPassNode& pass = m_input.passes[passIndex];

            // A pass never reads and writes the same subresource (enforced at setup), so reads and writes can be
            // replayed independently.
            for (const RDGResourceAccessEdge& edge: pass.reads)
            {
                if (!forEachSlot(
                        edge,
                        [this, passIndex](SubresourceHistory& history) -> bool
                {
                    if (history.lastWriter != kInvalidPassOrder && !addEdge(history.lastWriter, passIndex, true))
                    {
                        return false;
                    }
                    m_readers[m_readerCount] = ReaderLink{ passIndex, history.readerHead };
                    history.readerHead = m_readerCount++;
                    return true;
                }
                    ))
                {
                    return RDGCompileStatus::OutOfMemory;
                }
            }

            for (const RDGResourceAccessEdge& edge: pass.writes)
            {
                const bool preservesContents = (edge.flags & RDGEdgeFlags::DiscardBefore) == RDGEdgeFlags::None;
                if (!forEachSlot(
                        edge,
                        [this, passIndex, preservesContents](SubresourceHistory& history) -> bool
                {
                    for (gp::UInt32 link = history.readerHead; link != kInvalidPassOrder; link = m_readers[link].next)
                    {
                        if (!addEdge(m_readers[link].pass, passIndex, false))
                        {
                            return false;
                        }
                    }
                    if (history.lastWriter != kInvalidPassOrder &&
                        !addEdge(history.lastWriter, passIndex, preservesContents))
                    {
                        return false;
                    }
                    history.readerHead = kInvalidPassOrder;
                    history.lastWriter = passIndex;
                    return true;
                }
                    ))
                {
                    return RDGCompileStatus::OutOfMemory;
                }
            }
        }
        return RDGCompileStatus::Success;
    }

    /// @brief Returns the synthesized edges.
    /// @return View over the frame-arena edge array.
    [[nodiscard]] gp::ConstVectorView<RDGDependencyEdge> getEdges() const noexcept
    {
        return gp::ConstVectorView<RDGDependencyEdge>(m_edges, m_edgeCount);
    }

private:
    /// @brief Bounds-checks `edge` and resolves its history slots.
    [[nodiscard]] RDGCompileStatus
        resolveEdge(const RDGResourceAccessEdge& edge, ResolvedEdge& outResolved) const noexcept
    {
        switch (edge.resourceKind)
        {
        case RDGResourceKind::Texture:
            if (edge.resourceIndex >= m_input.textureCount)
            {
                return RDGCompileStatus::InvalidHandle;
            }
            outResolved.slotBase = m_textureSlotBase[edge.resourceIndex];
            outResolved.layout = getTextureLayout(m_input.textures[edge.resourceIndex]);
            break;
        case RDGResourceKind::Buffer:
            if (edge.resourceIndex >= m_input.bufferCount)
            {
                return RDGCompileStatus::InvalidHandle;
            }
            outResolved.slotBase = m_bufferSlotBase + edge.resourceIndex;
            outResolved.layout = SubresourceLayout::forBuffer();
            break;
        case RDGResourceKind::AccelStruct:
            if (edge.resourceIndex >= m_input.accelStructCount)
            {
                return RDGCompileStatus::InvalidHandle;
            }
            outResolved.slotBase = m_accelStructSlotBase + edge.resourceIndex;
            outResolved.layout = SubresourceLayout::forBuffer();
            break;
        default:
            return RDGCompileStatus::InvalidHandle;
        }

        SubresourceBox& box = outResolved.box;
        const SubresourceLayout& layout = outResolved.layout;
        const bool isInRange =
            resolveAxis(edge.subresource.mipIndex, layout.mipCount, box.mipBegin, box.mipEnd) &&
            resolveAxis(edge.subresource.arraySlice, layout.arraySize, box.sliceBegin, box.sliceEnd) &&
            resolveAxis(edge.subresource.planeSlice, layout.planeCount, box.planeBegin, box.planeEnd);
        return isInRange ? RDGCompileStatus::Success : RDGCompileStatus::ValidationFailed;
    }

    /// @brief Invokes `visitFn(SubresourceHistory&)` for every subresource touched by an already-validated `edge`.
    /// @return False as soon as `visitFn` fails.
    template <typename InVisitFn>
    [[nodiscard]] bool forEachSlot(const RDGResourceAccessEdge& edge, InVisitFn&& visitFn) noexcept
    {
        ResolvedEdge resolved{};
        static_cast<void>(resolveEdge(edge, resolved));
        const SubresourceBox& box = resolved.box;
        for (gp::UInt16 plane = box.planeBegin; plane < box.planeEnd; ++plane)
        {
            for (gp::UInt16 slice = box.sliceBegin; slice < box.sliceEnd; ++slice)
            {
                for (gp::UInt16 mip = box.mipBegin; mip < box.mipEnd; ++mip)
                {
                    const gp::UInt32 slot = resolved.slotBase + resolved.layout.getSubresourceIndex(mip, slice, plane);
                    if (!visitFn(m_history[slot]))
                    {
                        return false;
                    }
                }
            }
        }
        return true;
    }

    /// @brief Appends `producer -> consumer`, merging it into an existing edge between the same pair.
    /// @details Consumers are processed in ascending order, so remembering the last consumer each producer fed
    ///          (`m_stampConsumer`) is enough to dedupe in O(1) without a hash set.
    /// @return False on arena exhaustion.
    [[nodiscard]] bool addEdge(const gp::UInt32 producer, const gp::UInt32 consumer, const bool isDataEdge) noexcept
    {
        if (producer == consumer)
        {
            return true;
        }
        if (m_stampConsumer[producer] == consumer)
        {
            RDGDependencyEdge& merged = m_edges[m_stampEdge[producer]];
            merged.isDataEdge = merged.isDataEdge || isDataEdge;
            return true;
        }

        if (m_edgeCount == m_edgeCapacity)
        {
            // Grow geometrically; the old block is abandoned to the arena reset.
            RDGDependencyEdge* grown = nullptr;
            if (!allocateArray(m_arena, m_edgeCapacity * 2u, grown))
            {
                return false;
            }
            for (gp::UInt32 i = 0u; i < m_edgeCount; ++i)
            {
                grown[i] = m_edges[i];
            }
            m_edges = grown;
            m_edgeCapacity *= 2u;
        }

        m_stampConsumer[producer] = consumer;
        m_stampEdge[producer] = m_edgeCount;
        m_edges[m_edgeCount++] = RDGDependencyEdge{ producer, consumer, isDataEdge };
        return true;
    }

private:
    const RDGCompileInput& m_input;
    gp::memory::IAllocator& m_arena;
    gp::UInt32* m_textureSlotBase{ nullptr };
    gp::UInt32 m_bufferSlotBase{ 0u };
    gp::UInt32 m_accelStructSlotBase{ 0u };
    SubresourceHistory* m_history{ nullptr };
    ReaderLink* m_readers{ nullptr };
    gp::UInt32 m_readerCount{ 0u };
    gp::UInt32* m_stampConsumer{ nullptr };
    gp::UInt32* m_stampEdge{ nullptr };
    RDGDependencyEdge* m_edges{ nullptr };
    gp::UInt32 m_edgeCount{ 0u };
    gp::UInt32 m_edgeCapacity{ 0u };
};

/// @brief Checks whether `pass` must survive culling regardless of downstream consumers.
/// @param[in] input Setup-phase tables (edges already validated).
/// @param[in] pass Pass to classify.
/// @return True for `NeverCull` / `Readback` passes and passes writing an external or extracted resource.
[[nodiscard]] bool isCullingRoot(const RDGCompileInput& input, const RDGPassNode& pass) noexcept
{
    if ((pass.flags & (RDGPassFlags::NeverCull | RDGPassFlags::Readback)) != RDGPassFlags::None)
    {
        return true;
    }

    for (const RDGResourceAccessEdge& edge: pass.writes)
    {
        switch (edge.resourceKind)
        {
        case RDGResourceKind::Texture:
            if (input.textures[edge.resourceIndex].lifetime != RDGResourceLifetime::Transient)
            {
                return true;
            }
            break;
        case RDGResourceKind::Buffer:
            if (input.buffers[edge.resourceIndex].lifetime != RDGResourceLifetime::Transient)
            {
                return true;
            }
            break;
        case RDGResourceKind::AccelStruct:
            return true;   // Acceleration structures are always external.
        default:
            break;
        }
    }
    return false;
}

}   // namespace

RDGCompileStatus compileGraphStageA(
    const RDGCompileInput& input, gp::memory::IAllocator& frameArena, RDGCompiledGraph& outGraph
) noexcept
{
    outGraph = {};
    for (gp::UInt32 i = 0u; i < input.passCount; ++i)
    {
        if (input.passes[i].hasValidationError)
        {
            return RDGCompileStatus::ValidationFailed;
        }
    }

    EdgeSynthesizer synthesizer(input, frameArena);
    RDGCompileStatus status = synthesizer.prepare();
    if (status != RDGCompileStatus::Success)
    {
        return status;
    }
    status = synthesizer.run();
    if (status != RDGCompileStatus::Success)
    {
        return status;
    }

    for (gp::UInt32 i = 0u; i < input.passCount; ++i)
    {
        input.passes[i].refCount = isCullingRoot(input, input.passes[i]) ? 1u : 0u;
    }
    return scheduleGraph(input.passes, input.passCount, synthesizer.getEdges(), frameArena, outGraph);
}

RDGCompileStatus synthesizeDependencyEdges(
    const RDGCompileInput& input, gp::memory::IAllocator& frameArena, gp::ConstVectorView<RDGDependencyEdge>& outEdges
) noexcept
{
    outEdges = {};
    EdgeSynthesizer synthesizer(input, frameArena);
    RDGCompileStatus status = synthesizer.prepare();
    if (status == RDGCompileStatus::Success)
    {
        status = synthesizer.run();
    }
    if (status == RDGCompileStatus::Success)
    {
        outEdges = synthesizer.getEdges();
    }
    return status;
}

RDGCompileStatus scheduleGraph(
    RDGPassNode* const passes,
    const gp::UInt32 passCount,
    const gp::ConstVectorView<RDGDependencyEdge> edges,
    gp::memory::IAllocator& frameArena,
    RDGCompiledGraph& outGraph
) noexcept
{
    outGraph = {};
    for (gp::UInt32 i = 0u; i < passCount; ++i)
    {
        RDGPassNode& pass = passes[i];
        pass.compiledOrder = kInvalidPassOrder;
        pass.waveLevel = 0u;
        pass.csrEdgeOffset = 0u;
        pass.csrEdgeCount = 0u;
        pass.prereqCount = 0u;
    }
    if (passCount == 0u)
    {
        return RDGCompileStatus::EmptyGraph;
    }

    gp::UInt32 dataEdgeCount = 0u;
    for (const RDGDependencyEdge& edge: edges)
    {
        if (edge.producerPass >= passCount || edge.consumerPass >= passCount)
        {
            return RDGCompileStatus::InvalidHandle;
        }
        if (edge.producerPass == edge.consumerPass)
        {
            return RDGCompileStatus::CycleDetected;
        }
        dataEdgeCount += edge.isDataEdge ? 1u : 0u;
    }

    gp::UInt32* producerOffsets = nullptr;   // reverse data-edge CSR, indexed by consumer
    gp::UInt32* producers = nullptr;
    gp::UInt32* cursor = nullptr;
    gp::UInt32* stack = nullptr;
    bool* isLive = nullptr;
    if (!allocateArray(frameArena, passCount + 1u, producerOffsets) ||
        !allocateArray(frameArena, dataEdgeCount, producers) || !allocateArray(frameArena, passCount, cursor) ||
        !allocateArray(frameArena, passCount, stack) || !allocateArray(frameArena, passCount, isLive))
    {
        return RDGCompileStatus::OutOfMemory;
    }

    // 1. Refcount culling over data edges only: a WAR reader must not be kept alive by the writer that follows it.
    for (gp::UInt32 i = 0u; i <= passCount; ++i)
    {
        producerOffsets[i] = 0u;
    }
    for (const RDGDependencyEdge& edge: edges)
    {
        if (edge.isDataEdge)
        {
            ++producerOffsets[edge.consumerPass + 1u];
            ++passes[edge.producerPass].refCount;
        }
    }
    for (gp::UInt32 i = 0u; i < passCount; ++i)
    {
        producerOffsets[i + 1u] += producerOffsets[i];
        cursor[i] = producerOffsets[i];
    }
    for (const RDGDependencyEdge& edge: edges)
    {
        if (edge.isDataEdge)
        {
            producers[cursor[edge.consumerPass]++] = edge.producerPass;
        }
    }

    gp::UInt32 stackSize = 0u;
    for (gp::UInt32 i = 0u; i < passCount; ++i)
    {
        isLive[i] = true;
        if (passes[i].refCount == 0u)
        {
            stack[stackSize++] = i;
        }
    }
    gp::UInt32 livePassCount = passCount;
    while (stackSize > 0u)
    {
        const gp::UInt32 dead = stack[--stackSize];
        isLive[dead] = false;
        --livePassCount;
        for (gp::UInt32 i = producerOffsets[dead]; i < producerOffsets[dead + 1u]; ++i)
        {
            if (--passes[producers[i]].refCount == 0u)
            {
                stack[stackSize++] = producers[i];
            }
        }
    }
    if (livePassCount == 0u)
    {
        return RDGCompileStatus::EmptyGraph;
    }

    // 2. Forward CSR over live edges, counting-sorted by producer.
    gp::UInt32 liveEdgeCount = 0u;
    for (const RDGDependencyEdge& edge: edges)
    {
        if (isLive[edge.producerPass] && isLive[edge.consumerPass])
        {
            ++passes[edge.producerPass].csrEdgeCount;
            ++passes[edge.consumerPass].prereqCount;
            ++liveEdgeCount;
        }
    }
    gp::UInt32* dependents = nullptr;
    gp::UInt32* passOrder = nullptr;
    gp::UInt32* readyHeap = nullptr;
    if (!allocateArray(frameArena, liveEdgeCount, dependents) || !allocateArray(frameArena, livePassCount, passOrder) ||
        !allocateArray(frameArena, livePassCount, readyHeap))
    {
        return RDGCompileStatus::OutOfMemory;
    }

    gp::UInt32 offset = 0u;
    for (gp::UInt32 i = 0u; i < passCount; ++i)
    {
        passes[i].csrEdgeOffset = offset;
        cursor[i] = offset;
        offset += passes[i].csrEdgeCount;
    }
    for (const RDGDependencyEdge& edge: edges)
    {
        if (isLive[edge.producerPass] && isLive[edge.consumerPass])
        {
            dependents[cursor[edge.producerPass]++] = edge.consumerPass;
        }
    }

    // 3. Kahn's algorithm; the min-heap keyed by declaration index makes the order deterministic.
    const std::greater<gp::UInt32> isLater{};
    gp::UInt32 heapSize = 0u;
    for (gp::UInt32 i = 0u; i < passCount; ++i)
    {
        cursor[i] = passes[i].prereqCount;   // remaining unscheduled prerequisites
        if (isLive[i] && cursor[i] == 0u)
        {
            readyHeap[heapSize++] = i;   // ascending insertion already satisfies the heap property
        }
    }

    gp::UInt32 scheduledCount = 0u;
    gp::UInt32 maxWaveLevel = 0u;
    while (heapSize > 0u)
    {
        std::pop_heap(readyHeap, readyHeap + heapSize, isLater);
        const gp::UInt32 passIndex = readyHeap[--heapSize];
        RDGPassNode& pass = passes[passIndex];
        pass.compiledOrder = scheduledCount;
        passOrder[scheduledCount++] = passIndex;
        maxWaveLevel = pass.waveLevel > maxWaveLevel ? pass.waveLevel : maxWaveLevel;

        for (gp::UInt32 i = pass.csrEdgeOffset; i < pass.csrEdgeOffset + pass.csrEdgeCount; ++i)
        {
            RDGPassNode& dependent = passes[dependents[i]];
            dependent.waveLevel = dependent.waveLevel > pass.waveLevel + 1u ? dependent.waveLevel : pass.waveLevel + 1u;
            if (--cursor[dependents[i]] == 0u)
            {
                readyHeap[heapSize++] = dependents[i];
                std::push_heap(readyHeap, readyHeap + heapSize, isLater);
            }
        }
    }

    // 4. Passes never released by Kahn sit on (or behind) a cycle.
    if (scheduledCount != livePassCount)
    {
        for (gp::UInt32 i = 0u; i < passCount; ++i)
        {
            passes[i].compiledOrder = kInvalidPassOrder;
        }
        return RDGCompileStatus::CycleDetected;
    }

    outGraph.passOrder = passOrder;
    outGraph.dependents = dependents;
    outGraph.livePassCount = livePassCount;
    outGraph.edgeCount = liveEdgeCount;
    outGraph.waveCount = maxWaveLevel + 1u;
    return RDGCompileStatus::Success;
}

}   // namespace gp::rdg
