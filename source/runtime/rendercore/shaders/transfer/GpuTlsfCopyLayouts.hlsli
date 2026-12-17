// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Byte-range copy records of the GPU TLSF compaction. Mirrors `rendercore/public/transfer/GpuTlsfCopyLayouts.hpp`
// byte for byte; change both together.
//
// Mounted at `/Engine/RenderCore`; include it as `#include "/Engine/RenderCore/transfer/GpuTlsfCopyLayouts.hlsli"`.

#pragma once

#define GP_TLSF_COPY_CHUNK_SIZE      65536u
#define GP_TLSF_COPY_GROUP_SIZE      64u
#define GP_TLSF_COPY_STEP_BYTES      1024u
#define GP_TLSF_COPY_MODE_PARALLEL   0u
#define GP_TLSF_COPY_MODE_SEQUENTIAL 1u

/// One byte-range copy inside a single buffer (16 bytes, std430).
struct GpuTlsfCopyOp
{
    uint srcOffset;   // First source byte.
    uint dstOffset;   // First destination byte (`<= srcOffset` for compaction moves).
    uint size;        // Bytes to copy (multiple of 4).
    uint padding;     // Keeps the record 16 bytes.
};
