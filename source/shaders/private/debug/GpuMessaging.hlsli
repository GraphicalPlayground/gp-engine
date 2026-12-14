// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// GPU -> CPU messages (`renderer/debug/GpuMessaging.hpp`). A shader appends `{ id, payload0, payload1, payload2 }`
// records to the frame's message buffer; the CPU reads the buffer back a few frames later and calls the handler
// registered for each id. Layout (`GpuMessageProtocol.hpp` mirrors every value):
//   [0]                 writeTotal   Sends attempted this frame (may exceed the capacity).
//   [1]                 onceLatch    One bit per id, set by `gpuMessageSendOncePerFrame`.
//   [2..3]              reserved
//   [4 + 4 * i .. +3]   message i
// The buffer is passed in, not declared here, so each shader picks its own binding.

#pragma once

static const uint kGpuMessageHeaderWords = 4u;
static const uint kGpuMessageWriteTotalWord = 0u;
static const uint kGpuMessageOnceLatchWord = 1u;
static const uint kGpuMessageWords = 4u;
static const uint kGpuMessageCapacity = 256u;

// Message ids: mirror `GpuMessageId`.
static const uint kGpuMessageClusterDagNodeQueueOverflow = 0u;
static const uint kGpuMessageClusterDagVisibleClusterOverflow = 1u;
static const uint kGpuMessageClusterDagPageRingOverflow = 2u;

/// Appends one message. A send past the capacity is counted in the header and dropped.
void gpuMessageSend(RWStructuredBuffer<uint> messages, uint id, uint3 payload)
{
    uint slot = 0u;
    InterlockedAdd(messages[kGpuMessageWriteTotalWord], 1u, slot);
    if (slot >= kGpuMessageCapacity)
    {
        return;
    }
    const uint base = kGpuMessageHeaderWords + slot * kGpuMessageWords;
    messages[base] = id;
    messages[base + 1u] = payload.x;
    messages[base + 2u] = payload.y;
    messages[base + 3u] = payload.z;
}

/// Appends one message unless a message with the same id was already sent this frame (by any thread or dispatch).
/// For conditions every thread may hit at once, such as a full buffer. `id` must be below 32.
void gpuMessageSendOncePerFrame(RWStructuredBuffer<uint> messages, uint id, uint3 payload)
{
    const uint bit = 1u << id;
    uint previous = 0u;
    InterlockedOr(messages[kGpuMessageOnceLatchWord], bit, previous);
    if ((previous & bit) == 0u)
    {
        gpuMessageSend(messages, id, payload);
    }
}
