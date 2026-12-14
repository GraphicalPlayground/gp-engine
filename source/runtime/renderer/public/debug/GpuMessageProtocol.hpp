// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"

// Layout of the GPU message buffer, shared by the shaders (`GpuMessaging.hlsli` mirrors every value) and the CPU
// reader (`GpuMessageDispatcher`). One `RWStructuredBuffer<uint>` per frame:
//   [0]                 writeTotal   Messages the GPU tried to send (may exceed the capacity).
//   [1]                 onceLatch    One bit per message id, set by `gpuMessageSendOncePerFrame`.
//   [2..3]              reserved     Zero.
//   [4 + 4 * i .. +3]   message i    `{ id, payload0, payload1, payload2 }`, for `i < min(writeTotal, capacity)`.

namespace gp::renderer
{

/// @brief Kind of a GPU message; selects the CPU handler.
/// @note Ids below 32 can be sent once per frame (one latch bit each). Keep `GpuMessaging.hlsli` in sync.
enum class GpuMessageId : gp::UInt32
{
    /// @brief The cluster DAG node queue could not hold a frontier. Payload: `{ appends tried, appends stored, 0 }`.
    ClusterDagNodeQueueOverflow = 0u,

    /// @brief The visible cluster list was full. Payload: `{ list capacity, 0, 0 }`.
    ClusterDagVisibleClusterOverflow = 1u,

    /// @brief The page feedback ring was full. Payload: `{ requests lost by the sender, 0, 0 }`.
    ClusterDagPageRingOverflow = 2u,

    /// @brief Number of ids; not a message.
    Count
};

/// @brief Number of message ids, and of handler slots in a dispatcher.
inline constexpr gp::UInt32 kGpuMessageIdCount = static_cast<gp::UInt32>(GpuMessageId::Count);

/// @brief Words before the first message.
inline constexpr gp::UInt32 kGpuMessageHeaderWords = 4u;

/// @brief Header word counting the messages the GPU tried to send.
inline constexpr gp::UInt32 kGpuMessageWriteTotalWord = 0u;

/// @brief Header word holding the once-per-frame latch bits.
inline constexpr gp::UInt32 kGpuMessageOnceLatchWord = 1u;

/// @brief Words per message.
inline constexpr gp::UInt32 kGpuMessageWords = 4u;

/// @brief Messages one frame can hold; later sends are counted in the header and dropped.
inline constexpr gp::UInt32 kGpuMessageCapacity = 256u;

/// @brief Words of one frame's buffer.
inline constexpr gp::UInt32 kGpuMessageBufferWords = kGpuMessageHeaderWords + kGpuMessageCapacity * kGpuMessageWords;

/// @brief Bytes of one frame's buffer.
inline constexpr gp::UInt32 kGpuMessageBufferBytes =
    kGpuMessageBufferWords * static_cast<gp::UInt32>(sizeof(gp::UInt32));

/// @brief One message as the GPU wrote it.
struct GpuMessage
{
    /// @brief Raw id (`GpuMessageId`); kept raw because a shader may write an id this build does not know.
    gp::UInt32 id{ 0u };

    /// @brief Id-specific values (see `GpuMessageId`).
    gp::UInt32 payload[3]{};
};

static_assert(sizeof(GpuMessage) == kGpuMessageWords * sizeof(gp::UInt32), "GpuMessage mirrors one HLSL record.");
static_assert(kGpuMessageIdCount <= 32u, "Once-per-frame latching keeps one bit per id in one header word.");

}   // namespace gp::renderer
