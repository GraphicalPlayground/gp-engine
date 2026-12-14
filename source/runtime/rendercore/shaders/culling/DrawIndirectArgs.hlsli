// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Indirect draw argument records that culling passes write and draw passes consume. The layout is fixed by the
// graphics APIs, so the C++ twins live in the RHI: `rhi::command::DrawIndirectParameters` and
// `rhi::command::DrawIndexedIndirectParameters` (`rhi/base/public/commands/CommandTypes.hpp`).
//
// Mounted at `/Engine/RenderCore`; include it as `#include "/Engine/RenderCore/culling/DrawIndirectArgs.hlsli"`.

#pragma once

/// Non-indexed indirect draw (16 bytes). Cluster passes store the `VisibleCluster` slot in `startInstanceLocation`.
struct DrawIndirectArgs
{
    uint vertexCountPerInstance;
    uint instanceCount;
    uint startVertexLocation;
    uint startInstanceLocation;
};

/// Indexed indirect draw (20 bytes). Instance culling stores the GPU Scene draw slot in `startInstanceLocation`.
struct DrawIndexedIndirectArgs
{
    uint indexCountPerInstance;
    uint instanceCount;
    uint startIndexLocation;
    int baseVertexLocation;
    uint startInstanceLocation;
};
