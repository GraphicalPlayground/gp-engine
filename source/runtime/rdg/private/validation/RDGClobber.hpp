// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "core/RDGHandle.hpp"
#include "CoreMinimal.hpp"   // IWYU pragma: keep
#include "maths/vector/Vector4.hpp"
#include "RDGBase.hpp"
#include "RDGForward.hpp"

namespace gp::rdg
{

/// @brief 32-bit pattern written into clobbered buffers and integer-format textures.
inline constexpr gp::UInt32 kClobberUIntValue = 0xDEADBEEFu;

/// @brief Checks whether `r.RDG.ClobberResources` asks for every new transient to be filled with garbage.
/// @details A transient's memory is recycled from earlier passes and earlier frames (and, with aliasing, from other
///          resources), so a pass that reads it before anything wrote it sees whatever was there last. That bug is
///          silent until the bytes change. Clobbering makes the garbage loud and identical every frame.
/// @note Sampled at each `createTexture()` / `createBuffer()`, so toggling it takes effect on the next resource.
/// @return True if the CVar is non-zero.
[[nodiscard]] GP_RDG_API bool isClobberResourcesEnabled() noexcept;

/// @brief Returns the clobber value of every non-integer UAV texture (a quiet NaN on each channel).
/// @return A `Vector4` of quiet NaNs; normalized formats store it as `0`, float formats keep the NaN.
[[nodiscard]] GP_RDG_API gp::math::Vector4<gp::Float32> getClobberFloatValue() noexcept;

/// @brief Adds the passes filling every mip of a new transient texture with the clobber value.
/// @details One `addClearUavPass` per mip: integer formats get `kClobberUIntValue`, every other format a quiet NaN.
///          The builder calls this right after `createTexture()`, so in declaration order the fill precedes every
///          pass that uses the texture, and the min-index Kahn sort keeps it there.
/// @note Only textures created with `TextureCreateFlags::UAV` and one sample can be filled.
///       shortcut: render targets and depth buffers without UAV usage are skipped; filling them needs a raster
///       clear pass with a per-pass clear value, add it when such a missing-clear bug needs hunting.
/// @param[in,out] builder Graph builder with an active graph and no pass setup open.
/// @param[in] texture Transient texture to fill.
/// @return Number of passes added (`0` when the texture cannot be filled).
GP_RDG_API gp::UInt32 addClobberPasses(RDGBuilder& builder, RDGTextureHandle texture) noexcept;

/// @brief Adds the pass filling a new transient buffer with `kClobberUIntValue`.
/// @note Only buffers created with `BufferUsageFlags::UnorderedAccess` can be filled.
/// @param[in,out] builder Graph builder with an active graph and no pass setup open.
/// @param[in] buffer Transient buffer to fill.
/// @return Number of passes added (`0` or `1`).
GP_RDG_API gp::UInt32 addClobberPasses(RDGBuilder& builder, RDGBufferHandle buffer) noexcept;

}   // namespace gp::rdg
