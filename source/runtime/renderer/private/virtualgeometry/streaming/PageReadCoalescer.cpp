// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "virtualgeometry/streaming/PageReadCoalescer.hpp"
#include "maths/base/Arithmetic.hpp"

namespace gp::renderer
{

void coalescePageReads(
    gp::Vector<PageReadItem>& inOutItems,
    const PageReadCoalesceSettings& settings,
    gp::Vector<CoalescedPageRead>& outBatches
) noexcept
{
    outBatches.clear();
    if (inOutItems.isEmpty())
    {
        return;
    }

    const UInt32 maxPages = (settings.maxPagesPerBatch > 0u) ? settings.maxPagesPerBatch : 1u;

    inOutItems.sort(
        [](const PageReadItem& a, const PageReadItem& b) noexcept -> bool
    {
        if (a.meshId != b.meshId)
        {
            return a.meshId < b.meshId;
        }
        if (a.fileOffset != b.fileOffset)
        {
            return a.fileOffset < b.fileOffset;
        }
        return a.virtualPageId < b.virtualPageId;
    }
    );

    const UInt32 itemCount = static_cast<UInt32>(inOutItems.size());
    UInt32 i = 0u;
    while (i < itemCount)
    {
        const PageReadItem& first = inOutItems[i];
        CoalescedPageRead batch{};
        batch.meshId = first.meshId;
        batch.maxPriority = first.priority;
        batch.fileOffset = first.fileOffset;
        batch.totalBytes = first.storedSize;
        batch.firstItem = i;
        batch.itemCount = 1u;

        UInt64 batchEnd = first.fileOffset + first.storedSize;
        UInt32 j = i + 1u;
        while (j < itemCount && batch.itemCount < maxPages)
        {
            const PageReadItem& next = inOutItems[j];
            if (next.meshId != batch.meshId || next.fileOffset < batchEnd)
            {
                break;
            }
            const UInt64 gap = next.fileOffset - batchEnd;
            const UInt64 nextEnd = next.fileOffset + next.storedSize;
            const UInt64 candidateTotal = nextEnd - batch.fileOffset;
            if (gap > settings.maxGapBytes || candidateTotal > settings.maxBatchBytes)
            {
                break;
            }

            batchEnd = nextEnd;
            batch.totalBytes = candidateTotal;
            batch.maxPriority = gp::math::max(batch.maxPriority, next.priority);
            ++batch.itemCount;
            ++j;
        }

        outBatches.pushBack(batch);
        i = j;
    }

    outBatches.sort(
        [](const CoalescedPageRead& a, const CoalescedPageRead& b) noexcept -> bool
    {
        if (a.maxPriority != b.maxPriority)
        {
            return a.maxPriority > b.maxPriority;
        }
        if (a.meshId != b.meshId)
        {
            return a.meshId < b.meshId;
        }
        return a.fileOffset < b.fileOffset;
    }
    );
}

}   // namespace gp::renderer
