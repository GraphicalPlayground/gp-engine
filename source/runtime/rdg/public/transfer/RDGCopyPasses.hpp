// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "commands/CommandTypes.hpp"
#include "core/RDGHandle.hpp"
#include "CoreMinimal.hpp"
#include "RDGBase.hpp"
#include "RDGForward.hpp"

namespace gp::rdg
{

/// @brief Adds a copy pass moving `numBytes` from `source` at `sourceOffset` to `dest` at `destOffset`.
/// @details Declares a `CopySrc` read on `source` and a `CopyDest` write on `dest` (whole buffers: buffers have no
///          subresources), then records one `copyBufferRegion`. Several region copies into disjoint ranges of one
///          destination are ordered by the graph's write-after-write edges.
/// @note `source` and `dest` must differ: the pass builder rejects a read and a write of the same resource in one
///       pass. Ranges are validated against both buffer sizes at setup time.
/// @param[in,out] builder Graph builder with an active graph.
/// @param[in] source Buffer read by the copy.
/// @param[in] sourceOffset Byte offset of the first copied byte in `source`.
/// @param[in] dest Buffer written by the copy.
/// @param[in] destOffset Byte offset of the first written byte in `dest`.
/// @param[in] numBytes Bytes to copy; must be non-zero.
/// @return Handle of the copy pass, or invalid if a handle is stale, a range is out of bounds, or the pass could not
///         be added.
GP_RDG_API RDGPassHandle addCopyBufferPass(
    RDGBuilder& builder,
    RDGBufferHandle source,
    gp::UInt64 sourceOffset,
    RDGBufferHandle dest,
    gp::UInt64 destOffset,
    gp::UInt64 numBytes
) noexcept;

/// @brief Adds a copy pass moving the first `min(source size, dest size)` bytes of `source` into `dest`.
/// @param[in,out] builder Graph builder with an active graph.
/// @param[in] source Buffer read by the copy.
/// @param[in] dest Buffer written by the copy.
/// @return Handle of the copy pass, or invalid on the failures listed by the region overload.
GP_RDG_API RDGPassHandle addCopyBufferPass(RDGBuilder& builder, RDGBufferHandle source, RDGBufferHandle dest) noexcept;

/// @brief Adds a copy pass recording `copyTexture(source, dest, copyInfo)`.
/// @details Declares a `CopySrc` read on `source` and a `CopyDest` write on `dest`, both over the whole texture: the
///          extra subresources only cost a layout transition and keep their content.
/// @note `source` and `dest` must differ. The default `copyInfo` copies mip 0, slice 0, full extent.
/// @param[in,out] builder Graph builder with an active graph.
/// @param[in] source Texture read by the copy.
/// @param[in] dest Texture written by the copy.
/// @param[in] copyInfo Boxes, slices, and mips to copy.
/// @return Handle of the copy pass, or invalid if a handle is stale or the pass could not be added.
GP_RDG_API RDGPassHandle addCopyTexturePass(
    RDGBuilder& builder,
    RDGTextureHandle source,
    RDGTextureHandle dest,
    const rhi::command::CopyTextureInfo& copyInfo = rhi::command::CopyTextureInfo{}
) noexcept;

/// @brief Adds a copy pass recording `copyBufferToTexture(source, sourceOffset, dest, copyInfo)`.
/// @details Declares a `CopySrc` read on `source` and a `CopyDest` write on `dest`, supporting both color and depth
///          (`D32_Float`) destination textures.
/// @param[in,out] builder Graph builder with an active graph.
/// @param[in] source Buffer containing tightly packed texels.
/// @param[in] dest Destination texture.
/// @param[in] sourceOffset Byte offset into `source`.
/// @param[in] copyInfo Destination region, mip, and slice parameters (default copies full mip 0, slice 0).
/// @return Handle of the copy pass, or invalid if a handle is stale or the pass could not be added.
GP_RDG_API RDGPassHandle addCopyBufferToTexturePass(
    RDGBuilder& builder,
    RDGBufferHandle source,
    RDGTextureHandle dest,
    gp::UInt64 sourceOffset = 0u,
    const rhi::command::CopyTextureInfo& copyInfo = rhi::command::CopyTextureInfo{}
) noexcept;

}   // namespace gp::rdg
