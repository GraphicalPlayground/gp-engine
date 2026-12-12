// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// NDC <-> framebuffer UV convention of every pass. The Vulkan backend draws with a negated-height viewport
// (`VulkanPendingGfxState`), so NDC `y = +1` is the top row (`uv.y = 0`) and NDC `y = -1` the bottom row (`uv.y = 1`).
// Culling, deferred shading and post-processing all project through these two functions, so a pixel tested by the HZB
// is the pixel the rasterizer writes.
//
// Mounted at `/Engine/RenderCore`; include it as `#include "/Engine/RenderCore/scene/ScreenSpace.hlsli"`.

#pragma once

/// Converts top-left framebuffer UV `[0, 1]^2` to NDC `[-1, 1]^2` (flipped Y).
float2 uvToNDC(float2 uv)
{
    return float2(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f);
}

/// Converts NDC `[-1, 1]^2` to top-left framebuffer UV `[0, 1]^2` (inverse of `uvToNDC`).
float2 ndcToUV(float2 ndc)
{
    return float2(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f);
}
