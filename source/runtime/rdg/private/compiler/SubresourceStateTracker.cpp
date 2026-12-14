// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "compiler/SubresourceStateTracker.hpp"
#include "diagnostics/Assert.hpp"   // IWYU pragma: keep
#include "memory/allocators/PolymorphicAllocator.hpp"
#include "memory/MemoryBase.hpp"

namespace gp::rdg
{

namespace
{

constexpr gp::UInt32 kSubresourceStateAlignment = static_cast<gp::UInt32>(
    alignof(SubresourceState) > gp::memory::kMinimumAlignment ? alignof(SubresourceState)
                                                              : gp::memory::kMinimumAlignment
);

/// @brief Returns the greater of two valid pass order indices, ignoring `kInvalidPassOrder`.
[[nodiscard]] constexpr gp::UInt32 maxValidPassOrder(const gp::UInt32 lhs, const gp::UInt32 rhs) noexcept
{
    if (lhs == kInvalidPassOrder)
    {
        return rhs;
    }
    if (rhs == kInvalidPassOrder)
    {
        return lhs;
    }
    return (lhs > rhs) ? lhs : rhs;
}

/// @brief Computes whether transitioning `state` to `(requiredAccess, requiredPipeline)` requires a barrier diff,
///        updates `state` in place, and fills `outDiff` when a barrier is required.
[[nodiscard]] bool evaluateSingleTransition(
    SubresourceState& state,
    const rhi::sync::SubresourceRange& emitRange,
    const rhi::sync::ResourceAccess requiredAccess,
    const rhi::sync::PipelineStage requiredPipeline,
    const gp::UInt32 passOrder,
    const RDGEdgeFlags edgeFlags,
    SubresourceTransitionDiff& outDiff
) noexcept
{
    const bool discardBefore = (edgeFlags & RDGEdgeFlags::DiscardBefore) != RDGEdgeFlags::None;
    const bool noUAVBarrier = (edgeFlags & RDGEdgeFlags::NoUAVBarrier) != RDGEdgeFlags::None;
    const bool isExactState = (edgeFlags & RDGEdgeFlags::ExactState) != RDGEdgeFlags::None;

    const rhi::sync::ResourceAccess prevAccess = state.access;
    const rhi::sync::PipelineStage prevPipeline = state.pipeline;

    const bool prevIsReadOnly = rhi::sync::isReadOnlyAccess(prevAccess);
    const bool reqIsReadOnly = rhi::sync::isReadOnlyAccess(requiredAccess);
    const bool prevIsWritable = rhi::sync::isWritableAccess(prevAccess);
    const bool reqIsWritable = rhi::sync::isWritableAccess(requiredAccess);
    const bool prevIsDiscard = (prevAccess == rhi::sync::ResourceAccess::Discard);
    const bool reqIsDiscard = (requiredAccess == rhi::sync::ResourceAccess::Discard);
    const bool samePipeline = (prevPipeline == requiredPipeline);

    // Discard -> Discard on the same pipeline requires no barrier.
    if (samePipeline && prevIsDiscard && reqIsDiscard)
    {
        state.lastAccessPass = passOrder;
        return false;
    }

    // Same-pipeline read-only -> read-only subset is a zero-barrier no-op (e.g., SRVGraphics -> SRVGraphicsPixel).
    if (samePipeline && prevIsReadOnly && reqIsReadOnly && !discardBefore)
    {
        if ((prevAccess & requiredAccess) == requiredAccess && (!isExactState || prevAccess == requiredAccess))
        {
            state.lastAccessPass = passOrder;
            return false;
        }
    }

    // Explicit UAV overlap scope suppresses same-state UAV -> UAV barriers on the same pipeline.
    const bool prevIsUAV = (prevAccess & rhi::sync::ResourceAccess::UAVMask) != rhi::sync::ResourceAccess::None;
    const bool reqIsUAV = (requiredAccess & rhi::sync::ResourceAccess::UAVMask) != rhi::sync::ResourceAccess::None;
    if (samePipeline && prevIsUAV && reqIsUAV && prevAccess == requiredAccess && noUAVBarrier && !discardBefore)
    {
        state.lastWriterPass = passOrder;
        state.lastAccessPass = passOrder;
        return false;
    }

    // Determine producer pass for split-barrier scheduling: RAW/WAW depend on last writer; WAR depends on last access.
    gp::UInt32 producerPass = state.lastAccessPass;
    if (prevIsWritable && state.lastWriterPass != kInvalidPassOrder)
    {
        producerPass = state.lastWriterPass;
    }

    const bool effectiveDiscard = discardBefore && !prevIsDiscard;
    const rhi::sync::ResourceAccess emitBefore = effectiveDiscard ? rhi::sync::ResourceAccess::Discard : prevAccess;

    outDiff.subresource = emitRange;
    outDiff.accessBefore = emitBefore;
    outDiff.accessAfter = requiredAccess;
    outDiff.pipelineBefore = prevPipeline;
    outDiff.pipelineAfter = requiredPipeline;
    outDiff.producerPass = producerPass;
    outDiff.lastAccessPass = state.lastAccessPass;
    outDiff.isUAVBarrier = samePipeline && prevIsUAV && reqIsUAV && (prevAccess == requiredAccess) && !effectiveDiscard;
    outDiff.isDiscardBefore = effectiveDiscard || prevIsDiscard;

    // Advance tracked state to the post-barrier access/pipeline and update pass markers.
    state.access = requiredAccess;
    state.pipeline = requiredPipeline;
    state.lastAccessPass = passOrder;
    if (reqIsWritable)
    {
        state.lastWriterPass = passOrder;
    }

    return true;
}

}   // namespace

SubresourceStateTracker::~SubresourceStateTracker() noexcept
{
    reset();
}

SubresourceStateTracker::SubresourceStateTracker(SubresourceStateTracker&& other) noexcept
    : m_allocator(other.m_allocator)
    , m_subresourceStates(other.m_subresourceStates)
    , m_subresourceCapacity(other.m_subresourceCapacity)
    , m_layout(other.m_layout)
    , m_uniformState(other.m_uniformState)
    , m_isInitialized(other.m_isInitialized)
    , m_isUniform(other.m_isUniform)
{
    other.m_allocator = nullptr;
    other.m_subresourceStates = nullptr;
    other.m_subresourceCapacity = 0u;
    other.m_layout = SubresourceLayout{};
    other.m_uniformState = SubresourceState{};
    other.m_isInitialized = false;
    other.m_isUniform = true;
}

SubresourceStateTracker& SubresourceStateTracker::operator=(SubresourceStateTracker&& other) noexcept
{
    if (this != &other)
    {
        reset();

        m_allocator = other.m_allocator;
        m_subresourceStates = other.m_subresourceStates;
        m_subresourceCapacity = other.m_subresourceCapacity;
        m_layout = other.m_layout;
        m_uniformState = other.m_uniformState;
        m_isInitialized = other.m_isInitialized;
        m_isUniform = other.m_isUniform;

        other.m_allocator = nullptr;
        other.m_subresourceStates = nullptr;
        other.m_subresourceCapacity = 0u;
        other.m_layout = SubresourceLayout{};
        other.m_uniformState = SubresourceState{};
        other.m_isInitialized = false;
        other.m_isUniform = true;
    }
    return *this;
}

void SubresourceStateTracker::initialize(
    const SubresourceLayout& layout,
    const rhi::sync::ResourceAccess initialAccess,
    const rhi::sync::PipelineStage initialPipeline,
    gp::memory::IAllocator* const allocator
) noexcept
{
    reset();

#if GP_ENABLE_RDG_VALIDATION
    GP_CHECKF(
        initialAccess != rhi::sync::ResourceAccess::Unknown && rhi::sync::isValidAccess(initialAccess),
        "SubresourceStateTracker::initialize() requires an explicit valid initial ResourceAccess."
    );
    GP_CHECKF(
        rhi::sync::isSinglePipelineStage(initialPipeline),
        "SubresourceStateTracker::initialize() requires a single-bit PipelineStage."
    );
#endif

    m_allocator = (allocator != nullptr) ? allocator : &gp::memory::PolymorphicAllocator::getDefaultResource();
    m_layout = SubresourceLayout::forTexture(layout.mipCount, layout.arraySize, layout.planeCount);
    m_uniformState = SubresourceState{ .access = initialAccess,
                                       .pipeline = initialPipeline,
                                       .lastWriterPass = kInvalidPassOrder,
                                       .lastAccessPass = kInvalidPassOrder };
    m_isInitialized = true;
    m_isUniform = true;
}

void SubresourceStateTracker::reset() noexcept
{
    if (m_subresourceStates != nullptr && m_allocator != nullptr)
    {
        const gp::USize bytes = static_cast<gp::USize>(m_subresourceCapacity) * sizeof(SubresourceState);
        m_allocator->deallocate(m_subresourceStates, bytes, kSubresourceStateAlignment);
    }

    m_allocator = nullptr;
    m_subresourceStates = nullptr;
    m_subresourceCapacity = 0u;
    m_layout = SubresourceLayout{};
    m_uniformState = SubresourceState{};
    m_isInitialized = false;
    m_isUniform = true;
}

gp::UInt32 SubresourceStateTracker::transition(
    const rhi::sync::SubresourceRange& range,
    const rhi::sync::ResourceAccess requiredAccess,
    const rhi::sync::PipelineStage requiredPipeline,
    const gp::UInt32 passOrder,
    const RDGEdgeFlags edgeFlags,
    const DiffEmitFn emitFn,
    void* const userData
) noexcept
{
    if (!m_isInitialized) [[unlikely]]
    {
        return 0u;
    }

#if GP_ENABLE_RDG_VALIDATION
    GP_CHECKF(
        requiredAccess != rhi::sync::ResourceAccess::Unknown && rhi::sync::isValidAccess(requiredAccess),
        "SubresourceStateTracker::transition() requires an explicit valid ResourceAccess (never Unknown)."
    );
    GP_CHECKF(
        rhi::sync::isSinglePipelineStage(requiredPipeline),
        "SubresourceStateTracker::transition() requires a single-bit PipelineStage."
    );
#endif

    // Resolve inclusive-exclusive bounds for the target range.
    const gp::UInt16 mipBegin = range.isAllMips() ? 0u : range.mipIndex;
    const gp::UInt16 mipEnd = range.isAllMips() ? m_layout.mipCount : static_cast<gp::UInt16>(range.mipIndex + 1u);
    const gp::UInt16 sliceBegin = range.isAllArraySlices() ? 0u : range.arraySlice;
    const gp::UInt16 sliceEnd =
        range.isAllArraySlices() ? m_layout.arraySize : static_cast<gp::UInt16>(range.arraySlice + 1u);
    const gp::UInt16 planeBegin = range.isAllPlaneSlices() ? 0u : range.planeSlice;
    const gp::UInt16 planeEnd =
        range.isAllPlaneSlices() ? m_layout.planeCount : static_cast<gp::UInt16>(range.planeSlice + 1u);

#if GP_ENABLE_RDG_VALIDATION
    GP_CHECKF(
        mipBegin < m_layout.mipCount && mipEnd <= m_layout.mipCount,
        "SubresourceStateTracker mipIndex %u out of range [0, %u).",
        static_cast<gp::UInt32>(mipBegin),
        static_cast<gp::UInt32>(m_layout.mipCount)
    );
    GP_CHECKF(
        sliceBegin < m_layout.arraySize && sliceEnd <= m_layout.arraySize,
        "SubresourceStateTracker arraySlice %u out of range [0, %u).",
        static_cast<gp::UInt32>(sliceBegin),
        static_cast<gp::UInt32>(m_layout.arraySize)
    );
    GP_CHECKF(
        planeBegin < m_layout.planeCount && planeEnd <= m_layout.planeCount,
        "SubresourceStateTracker planeSlice %u out of range [0, %u).",
        static_cast<gp::UInt32>(planeBegin),
        static_cast<gp::UInt32>(m_layout.planeCount)
    );
#endif

    if (mipBegin >= m_layout.mipCount || sliceBegin >= m_layout.arraySize || planeBegin >= m_layout.planeCount)
        [[unlikely]]
    {
        return 0u;
    }

    const bool coversEntireResource = (mipBegin == 0u && mipEnd == m_layout.mipCount) &&
                                      (sliceBegin == 0u && sliceEnd == m_layout.arraySize) &&
                                      (planeBegin == 0u && planeEnd == m_layout.planeCount);

    // O(1) whole-resource fast path: zero per-subresource allocation and at most one emitted diff.
    if (m_isUniform && (coversEntireResource || m_layout.isSingleSubresource()))
    {
        SubresourceTransitionDiff diff{};
        if (evaluateSingleTransition(
                m_uniformState,
                rhi::sync::SubresourceRange{},
                requiredAccess,
                requiredPipeline,
                passOrder,
                edgeFlags,
                diff
            ))
        {
            if (emitFn != nullptr)
            {
                emitFn(diff, userData);
            }
            return 1u;
        }
        return 0u;
    }

    // Lazily materialize per-subresource array when splitting out of uniform state.
    if (m_isUniform)
    {
        if (!ensureSplitStorage()) [[unlikely]]
        {
            return 0u;
        }
    }

    // Check if every targeted subresource currently shares the exact same (access, pipeline) state so we can collapse
    // into a single range-level diff (e.g., whole depth plane, whole mip across slices, or whole array slice).
    const gp::UInt32 firstIdx = m_layout.getSubresourceIndex(mipBegin, sliceBegin, planeBegin);
    const SubresourceState& firstState = m_subresourceStates[firstIdx];
    bool rangeIsHomogeneous = true;
    gp::UInt32 maxWriterPass = firstState.lastWriterPass;
    gp::UInt32 maxAccessPass = firstState.lastAccessPass;

    for (gp::UInt16 plane = planeBegin; plane < planeEnd && rangeIsHomogeneous; ++plane)
    {
        for (gp::UInt16 slice = sliceBegin; slice < sliceEnd && rangeIsHomogeneous; ++slice)
        {
            for (gp::UInt16 mip = mipBegin; mip < mipEnd; ++mip)
            {
                const SubresourceState& cur = m_subresourceStates[m_layout.getSubresourceIndex(mip, slice, plane)];
                if (!cur.matchesSyncState(firstState))
                {
                    rangeIsHomogeneous = false;
                    break;
                }
                maxWriterPass = maxValidPassOrder(maxWriterPass, cur.lastWriterPass);
                maxAccessPass = maxValidPassOrder(maxAccessPass, cur.lastAccessPass);
            }
        }
    }

    gp::UInt32 emittedCount = 0u;

    if (rangeIsHomogeneous)
    {
        SubresourceState aggregateState = firstState;
        aggregateState.lastWriterPass = maxWriterPass;
        aggregateState.lastAccessPass = maxAccessPass;

        const rhi::sync::SubresourceRange emitRange = coversEntireResource ? rhi::sync::SubresourceRange{} : range;

        SubresourceTransitionDiff diff{};
        if (evaluateSingleTransition(
                aggregateState, emitRange, requiredAccess, requiredPipeline, passOrder, edgeFlags, diff
            ))
        {
            if (emitFn != nullptr)
            {
                emitFn(diff, userData);
            }
            emittedCount = 1u;
        }

        // Apply the updated post-transition state to every subresource in the targeted range.
        for (gp::UInt16 plane = planeBegin; plane < planeEnd; ++plane)
        {
            for (gp::UInt16 slice = sliceBegin; slice < sliceEnd; ++slice)
            {
                for (gp::UInt16 mip = mipBegin; mip < mipEnd; ++mip)
                {
                    m_subresourceStates[m_layout.getSubresourceIndex(mip, slice, plane)] = aggregateState;
                }
            }
        }
    }
    else
    {
        // Heterogeneous subresources: emit individual exact diffs only for subresources that need a transition.
        for (gp::UInt16 plane = planeBegin; plane < planeEnd; ++plane)
        {
            for (gp::UInt16 slice = sliceBegin; slice < sliceEnd; ++slice)
            {
                for (gp::UInt16 mip = mipBegin; mip < mipEnd; ++mip)
                {
                    SubresourceState& subState = m_subresourceStates[m_layout.getSubresourceIndex(mip, slice, plane)];
                    const rhi::sync::SubresourceRange subRange(mip, slice, plane);

                    SubresourceTransitionDiff diff{};
                    if (evaluateSingleTransition(
                            subState, subRange, requiredAccess, requiredPipeline, passOrder, edgeFlags, diff
                        ))
                    {
                        if (emitFn != nullptr)
                        {
                            emitFn(diff, userData);
                        }
                        ++emittedCount;
                    }
                }
            }
        }
    }

    tryMergeToUniform();
    return emittedCount;
}

SubresourceState SubresourceStateTracker::getSubresourceState(
    const gp::UInt16 mipIndex, const gp::UInt16 arraySlice, const gp::UInt16 planeSlice
) const noexcept
{
    if (!m_isInitialized) [[unlikely]]
    {
        return SubresourceState{};
    }

    if (m_isUniform)
    {
        return m_uniformState;
    }

#if GP_ENABLE_RDG_VALIDATION
    GP_CHECKF(
        mipIndex < m_layout.mipCount && arraySlice < m_layout.arraySize && planeSlice < m_layout.planeCount,
        "SubresourceStateTracker::getSubresourceState(%u, %u, %u) out of bounds.",
        static_cast<gp::UInt32>(mipIndex),
        static_cast<gp::UInt32>(arraySlice),
        static_cast<gp::UInt32>(planeSlice)
    );
#endif

    if (mipIndex >= m_layout.mipCount || arraySlice >= m_layout.arraySize || planeSlice >= m_layout.planeCount)
        [[unlikely]]
    {
        return SubresourceState{};
    }

    return m_subresourceStates[m_layout.getSubresourceIndex(mipIndex, arraySlice, planeSlice)];
}

bool SubresourceStateTracker::ensureSplitStorage() noexcept
{
    const gp::UInt32 totalCount = m_layout.getTotalSubresourceCount();
    if (m_subresourceStates == nullptr)
    {
        const gp::USize bytes = static_cast<gp::USize>(totalCount) * sizeof(SubresourceState);
        m_subresourceStates = static_cast<SubresourceState*>(m_allocator->allocate(bytes, kSubresourceStateAlignment));
        if (m_subresourceStates == nullptr) [[unlikely]]
        {
            return false;
        }
        m_subresourceCapacity = totalCount;
    }

    for (gp::UInt32 i = 0u; i < totalCount; ++i)
    {
        m_subresourceStates[i] = m_uniformState;
    }

    m_isUniform = false;
    return true;
}

void SubresourceStateTracker::tryMergeToUniform() noexcept
{
    if (m_isUniform || m_subresourceStates == nullptr)
    {
        return;
    }

    const gp::UInt32 totalCount = m_layout.getTotalSubresourceCount();
    const SubresourceState& first = m_subresourceStates[0u];
    gp::UInt32 maxWriterPass = first.lastWriterPass;
    gp::UInt32 maxAccessPass = first.lastAccessPass;

    for (gp::UInt32 i = 1u; i < totalCount; ++i)
    {
        if (!m_subresourceStates[i].matchesSyncState(first))
        {
            return;
        }
        maxWriterPass = maxValidPassOrder(maxWriterPass, m_subresourceStates[i].lastWriterPass);
        maxAccessPass = maxValidPassOrder(maxAccessPass, m_subresourceStates[i].lastAccessPass);
    }

    m_uniformState.access = first.access;
    m_uniformState.pipeline = first.pipeline;
    m_uniformState.lastWriterPass = maxWriterPass;
    m_uniformState.lastAccessPass = maxAccessPass;
    m_isUniform = true;
}

}   // namespace gp::rdg
