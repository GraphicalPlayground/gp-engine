// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// One view of a multi-view culling dispatch. Mirrors `rendercore/public/scene/PackedView.hpp` byte for byte; change
// both together.
//
// A dispatch binds a `StructuredBuffer<PackedView>` and every work item carries the index of the view it is tested
// against, so the main camera and the shadow cascades share one dispatch instead of one dispatch each.
//
// Mounted at `/Engine/RenderCore`; include it as `#include "/Engine/RenderCore/scene/PackedView.hlsli"`.

#pragma once

#include "/Engine/RenderCore/culling/CullingCommon.hlsli"

#define GP_PACKED_VIEW_NO_HZB          0xFFFFFFFFu   // `hzbIndex` of a view without Hi-Z.
#define GP_PACKED_VIEW_FLAG_SW_RASTER  (1u << 0u)    // Small clusters of this view go to the software rasterizer.

/// One view (288 bytes). Matrices are column-major, Reverse-Z, unjittered.
struct PackedView
{
    float4x4 viewProj;          // View-projection of the frustum, cone and subpixel tests.
    float4x4 hzbViewProj;       // View-projection the Hi-Z was built with (previous frame in pass 1).
    float4 frustumPlanes[6];    // Inward unit planes of `viewProj`.
    float4 cameraPosition;      // `xyz`: LOD origin and normal-cone eye.
    float4 viewportSize;        // `xy`: render size in pixels, `zw`: Hi-Z mip-0 size.
    float4 lodParams;           // `x`: projection scale, `y`: pixel error threshold.
    uint cullFlags;             // Enabled culling tests (`ClusterCullFlags` bits).
    uint viewFlags;             // `GP_PACKED_VIEW_FLAG_*` bits.
    uint hzbIndex;              // Hi-Z of the view, or `GP_PACKED_VIEW_NO_HZB`.
    uint hzbMaxMip;             // Coarsest Hi-Z mip.
};

/// Returns the culling inputs of `view` in the form every `CullingCommon.hlsli` test reads.
CullingViewParams makePackedViewCulling(PackedView view)
{
    CullingViewParams culling = (CullingViewParams)0;
    culling.viewProj = view.viewProj;
    culling.hzbViewProj = view.hzbViewProj;
    culling.frustumPlanes = view.frustumPlanes;
    culling.cameraPosition = view.cameraPosition.xyz;
    culling.viewportSize = view.viewportSize.xy;
    culling.hzbSize = view.viewportSize.zw;
    culling.hzbMaxMip = float(view.hzbMaxMip);
    return culling;
}

/// True when `view` has a Hi-Z its occlusion test may sample.
bool hasPackedViewHzb(PackedView view)
{
    return view.hzbIndex != GP_PACKED_VIEW_NO_HZB;
}
