// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include <cstddef>

namespace gp::rendercore
{

/// @brief Largest byte range one parallel `GpuTlsfCopy.hlsl` workgroup copies (64 KiB, the sparse page size).
inline constexpr UInt32 kGpuTlsfCopyChunkSize = 64u * 1024u;

/// @brief Threads per `GpuTlsfCopy.hlsl` workgroup; each moves 16 bytes per step.
inline constexpr UInt32 kGpuTlsfCopyGroupSize = 64u;

/// @brief Bytes a workgroup moves per step (`64 threads x 16 B`).
inline constexpr UInt32 kGpuTlsfCopyStepBytes = kGpuTlsfCopyGroupSize * 16u;

/// @brief Byte alignment of every copy offset and size (`ByteAddressBuffer` word).
inline constexpr UInt32 kGpuTlsfCopyAlignment = 4u;

/// @brief `GpuTlsfCopyParams::mode`: every op is disjoint from every other; one workgroup per op (`size <= 64 KiB`).
inline constexpr UInt32 kGpuTlsfCopyModeParallel = 0u;

/// @brief `GpuTlsfCopyParams::mode`: one workgroup runs the ops in order, syncing between load and store steps, so a
///        move may overlap its own source on the left (`dstOffset < srcOffset < dstOffset + size`).
inline constexpr UInt32 kGpuTlsfCopyModeSequential = 1u;

/// @brief One byte-range copy inside a single buffer, read by `GpuTlsfCopy.hlsl` (16 bytes, std430).
/// @details Offsets and size are multiples of `kGpuTlsfCopyAlignment`; the shader copies 16-byte words and finishes
///          a size that is not a multiple of 16 with 4-byte words.
struct GpuTlsfCopyOpGpu
{
    UInt32 srcOffset{ 0u };   ///< First source byte.
    UInt32 dstOffset{ 0u };   ///< First destination byte (`<= srcOffset` for compaction moves).
    UInt32 size{ 0u };        ///< Bytes to copy.
    UInt32 padding{ 0u };     ///< Keeps the record 16 bytes.
};

static_assert(sizeof(GpuTlsfCopyOpGpu) == 16u, "GpuTlsfCopyOpGpu must be 16 bytes.");
static_assert(offsetof(GpuTlsfCopyOpGpu, srcOffset) == 0u);
static_assert(offsetof(GpuTlsfCopyOpGpu, dstOffset) == 4u);
static_assert(offsetof(GpuTlsfCopyOpGpu, size) == 8u);
static_assert(kGpuTlsfCopyChunkSize % kGpuTlsfCopyStepBytes == 0u, "A chunk must be a whole number of steps.");

}   // namespace gp::rendercore
