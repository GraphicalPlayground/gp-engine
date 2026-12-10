// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// GPU side of the virtual geometry streaming loop: page ranges, range residency, and deduplicated page requests.
//
// A DAG node that wants the children of a cluster requests every page of the child group's page range, resident or
// not. A resident page tells the CPU "the cut still uses me" (LRU refresh); a missing page gets fetched. A per-frame
// bitmask over virtual page ids keeps one ring entry per page, so request atomics scale with pages, not with
// `clusters x children`.
//
// The same range decides what draws: a group draws only when its whole range is resident; otherwise the parent
// cluster draws in its place. Parent and child read the identical predicate, so exactly one of them draws (no overlap,
// no hole), and a group split across pages never draws half loaded.
//
// Feedback ring slot layout (mirrors `PageFeedbackHeader` / `PageFeedbackEntry` in `PageStreamingManager.hpp`):
//   [0]                    uint  requestCount         Atomic append cursor (may run past `capacity`).
//   [4]                    uint  capacity             Entries that fit in this slot.
//   [8]                    uint  droppedCount         Appends that did not fit.
//   [12]                   uint  dedupMaskWordCount   Words in the dedup bitmask (`maxVirtualPages / 32`, rounded up).
//   [16]                   uint2 entries[capacity]    `(virtualPageId, priority)`.
//   [16 + capacity * 8]    uint  dedupMask[]          One bit per virtual page; the CPU zeroes it when it recycles
//                                                     the slot, together with the header.

#ifndef GP_VIRTUALGEOMETRY_PAGE_REQUESTS_HLSLI
#define GP_VIRTUALGEOMETRY_PAGE_REQUESTS_HLSLI

#include "/Engine/RenderCore/RenderCoreLayouts.hlsli"

static const uint kPageFeedbackHeaderBytes = 16u;
static const uint kPageFeedbackEntryBytes = 8u;
static const uint kPageFeedbackRequestCountOffset = 0u;
static const uint kPageFeedbackCapacityOffset = 4u;
static const uint kPageFeedbackDroppedCountOffset = 8u;
static const uint kPageFeedbackMaskWordCountOffset = 12u;

// Priority is `projectedError / threshold` in 24.8 fixed point; the ratio is clamped so the CPU's `priority + 1` per
// parent level can never wrap.
static const float kPageRequestPriorityScale = 256.0f;
static const float kPageRequestMaxPriorityRatio = 65535.0f;

/// Contiguous range of virtual pages holding the parts of one cluster group. `pageCount == 0`: the mesh is not paged.
struct PageRange
{
    uint firstPage;
    uint pageCount;
};

/// Per-call request counters, accumulated by the caller into its stats buffer.
struct PageRequestCounts
{
    uint requests;        // Page requests issued (before deduplication).
    uint dedupHits;       // Requests whose page was already requested this frame.
    uint ringOverflows;   // First requests that did not fit in the ring.
};

/// Returns the virtual page range of `group`.
/// The cooker packs a group's clusters in order into ascending pages (checked by `validateClusterPages`), so the
/// first and last cluster bound the range. The span is clamped to `GP_MAX_CLUSTERS_PER_GROUP` (one page per cluster at
/// most) so a corrupt table can never make a lane loop for long.
PageRange getClusterGroupPageRange(StructuredBuffer<ClusterPageFixupEntry> fixups, ClusterGroup group)
{
    PageRange range;
    range.firstPage = GP_CLUSTER_PAGE_INVALID_INDEX;
    range.pageCount = 0u;

    const uint clusterCount = getClusterGroupCount(group);
    if (clusterCount == 0u)
    {
        return range;
    }
    const uint firstPage = fixups[group.firstCluster].pageIndex;
    const uint lastPage = fixups[group.firstCluster + clusterCount - 1u].pageIndex;
    if (firstPage == GP_CLUSTER_PAGE_INVALID_INDEX || lastPage == GP_CLUSTER_PAGE_INVALID_INDEX || lastPage < firstPage)
    {
        return range;
    }
    range.firstPage = firstPage;
    range.pageCount = min(lastPage - firstPage + 1u, GP_MAX_CLUSTERS_PER_GROUP);
    return range;
}

/// Returns true when every page of `range` is resident (always true for an unpaged range).
bool isPageRangeResident(StructuredBuffer<PageResidencyEntry> residency, PageRange range)
{
    for (uint i = 0u; i < range.pageCount; ++i)
    {
        const PageResidencyEntry entry = residency[range.firstPage + i];
        if (entry.physicalSlot == GP_PAGE_RESIDENCY_INVALID_SLOT ||
            (entry.flags & GP_PAGE_RESIDENCY_FLAG_RESIDENT) == 0u)
        {
            return false;
        }
    }
    return true;
}

/// Quantizes a request priority: `projectedError / pixelThreshold` in 24.8 fixed point (higher = more urgent).
uint computePageRequestPriority(float projectedError, float pixelThreshold)
{
    const float ratio = projectedError / max(pixelThreshold, 1.0e-6f);
    return uint(clamp(ratio, 0.0f, kPageRequestMaxPriorityRatio) * kPageRequestPriorityScale);
}

/// Requests every page of `range` once per frame: the first lane to set a page's mask bit appends it to the ring.
/// shortcut: a duplicate request keeps the first requester's priority, not the max; the CPU still lifts parents to
/// `priority + 1`. Upgrade to a per-page priority buffer (`InterlockedMax`) if ordering under pressure needs it.
PageRequestCounts requestPageRange(RWByteAddressBuffer ring, PageRange range, uint priority)
{
    PageRequestCounts counts;
    counts.requests = 0u;
    counts.dedupHits = 0u;
    counts.ringOverflows = 0u;
    if (range.pageCount == 0u)
    {
        return counts;
    }

    const uint capacity = ring.Load(kPageFeedbackCapacityOffset);
    const uint maskWordCount = ring.Load(kPageFeedbackMaskWordCountOffset);
    const uint maskByteOffset = kPageFeedbackHeaderBytes + capacity * kPageFeedbackEntryBytes;
    for (uint i = 0u; i < range.pageCount; ++i)
    {
        const uint virtualPageId = range.firstPage + i;
        ++counts.requests;

        const uint maskWord = virtualPageId >> 5u;
        if (maskWord < maskWordCount)
        {
            const uint maskBit = 1u << (virtualPageId & 31u);
            uint previousBits = 0u;
            ring.InterlockedOr(maskByteOffset + maskWord * 4u, maskBit, previousBits);
            if ((previousBits & maskBit) != 0u)
            {
                ++counts.dedupHits;
                continue;
            }
        }

        uint slot = 0u;
        ring.InterlockedAdd(kPageFeedbackRequestCountOffset, 1u, slot);
        if (slot < capacity)
        {
            ring.Store2(kPageFeedbackHeaderBytes + slot * kPageFeedbackEntryBytes, uint2(virtualPageId, priority));
        }
        else
        {
            uint ignored = 0u;
            ring.InterlockedAdd(kPageFeedbackDroppedCountOffset, 1u, ignored);
            ++counts.ringOverflows;
        }
    }
    return counts;
}

#endif   // GP_VIRTUALGEOMETRY_PAGE_REQUESTS_HLSLI
