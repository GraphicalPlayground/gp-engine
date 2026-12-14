// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Byte layout of one page-streaming feedback ring slot. DAG traversal appends requests with byte-address atomics, so
// shaders address the slot through the `GP_PAGE_FEEDBACK_*` offsets; the structs document the same bytes and let the
// reflection test compare them with `rendercore/public/geometry/ClusterPageFeedback.hpp`. Change both together.
//
//   [0]                    PageFeedbackHeader                    16 bytes
//   [16]                   PageFeedbackEntry entries[capacity]   8 bytes each
//   [16 + capacity * 8]    uint dedupMask[dedupMaskWordCount]    One bit per virtual page.
//
// Mounted at `/Engine/RenderCore`; include it as `#include "/Engine/RenderCore/geometry/ClusterPageFeedback.hlsli"`.

#pragma once

#define GP_PAGE_FEEDBACK_HEADER_BYTES           16u
#define GP_PAGE_FEEDBACK_ENTRY_BYTES            8u
#define GP_PAGE_FEEDBACK_REQUEST_COUNT_OFFSET   0u
#define GP_PAGE_FEEDBACK_CAPACITY_OFFSET        4u
#define GP_PAGE_FEEDBACK_DROPPED_COUNT_OFFSET   8u
#define GP_PAGE_FEEDBACK_MASK_WORD_COUNT_OFFSET 12u

/// Slot header (16 bytes).
struct PageFeedbackHeader
{
    uint requestCount;         // Atomic append cursor (may run past `capacity`).
    uint capacity;             // Entries that fit in this slot.
    uint droppedCount;         // Appends that did not fit.
    uint dedupMaskWordCount;   // Words in the dedup bitmask.
};

/// One page request (8 bytes).
struct PageFeedbackEntry
{
    uint virtualPageId;
    uint priority;   // `projectedError / threshold` in 24.8 fixed point.
};
