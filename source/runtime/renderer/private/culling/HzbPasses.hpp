// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "deferred/DeferredRendererInternal.hpp"

namespace gp::renderer::deferred
{

/// @brief Promotes the Hi-Z extracted by the previous executed frame to the history, and drops a stale history.
/// @details `inOutPending` (queued for extraction by last frame's `BuildHZB`) replaces `inOutHistory`, whose texture
///          goes back to the pool. A history whose extent differs from this frame's Hi-Z is released too: its texels no
///          longer map onto this frame's pixels.
/// @param[in,out] pool Pool owning the extracted textures.
/// @param[in] hzbWidth This frame's Hi-Z mip-0 width.
/// @param[in] hzbHeight This frame's Hi-Z mip-0 height.
/// @param[in] historyWidth Mip-0 width the history was built with.
/// @param[in] historyHeight Mip-0 height the history was built with.
/// @param[in,out] inOutPending Pending extraction slot; cleared once promoted.
/// @param[in,out] inOutHistory History slot; invalid when no usable history remains.
void rotateHzbHistory(
    gp::rdg::RDGResourcePool& pool,
    gp::UInt32 hzbWidth,
    gp::UInt32 hzbHeight,
    gp::UInt32 historyWidth,
    gp::UInt32 historyHeight,
    gp::rdg::RDGPooledTextureHandle& inOutPending,
    gp::rdg::RDGPooledTextureHandle& inOutHistory
) noexcept;

/// @brief Imports the previous frame's Hi-Z for Pass 1 occlusion, or a 1x1 fallback when there is none.
/// @details The fallback keeps `gHZB` bound to a valid SRV image on frame 0; culling then disables its Hi-Z test.
/// @param[in,out] builder Graph the texture is imported into.
/// @param[in] pool Pool owning the history, or null without a host.
/// @param[in] history Extracted history (may be invalid).
/// @param[out] outHasHistory Receives true when the real history was imported.
/// @return The texture culling binds as `gHZB`.
[[nodiscard]] RDGTextureHandle importHzbHistory(
    gp::rdg::RDGBuilder& builder,
    const gp::rdg::RDGResourcePool* pool,
    gp::rdg::RDGPooledTextureHandle history,
    bool& outHasHistory
) noexcept;

/// @brief Creates the single `UInt32` workgroup counter of the single-pass `BuildHZB` (zeroed by `SceneUpload`).
/// @param[in,out] builder Graph the buffer is created in.
/// @return The counter buffer.
[[nodiscard]] RDGBufferHandle createHzbSpdCounter(gp::rdg::RDGBuilder& builder) noexcept;

}   // namespace gp::renderer::deferred
