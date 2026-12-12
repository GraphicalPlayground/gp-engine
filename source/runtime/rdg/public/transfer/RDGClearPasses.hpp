// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "core/RDGEnums.hpp"
#include "core/RDGHandle.hpp"
#include "core/ResourceForward.hpp"
#include "CoreMinimal.hpp"
#include "maths/vector/Vector4.hpp"
#include "RDGBase.hpp"
#include "RDGForward.hpp"

namespace gp::rdg
{

/// @brief Adds a compute pass filling every 32-bit word of `buffer` with `value`.
/// @details Declares one `UAVCompute` write on the whole buffer and records `clearUAVUint` through a UAV created over
///          it. A typed, raw, or structured view is picked from the buffer's usage flags; the backend clears the full
///          buffer whatever the view type (a fill of one repeated word).
/// @note `buffer` needs `BufferUsageFlags::UnorderedAccess`. The pass is culled like any other when nothing reads the
///       buffer afterwards and it is neither external nor extracted.
/// @param[in,out] builder Graph builder with an active graph.
/// @param[in] buffer Buffer to clear.
/// @param[in] value 32-bit pattern written to every word.
/// @param[in] extraFlags Flags added to `Compute` (`AsyncCompute` to clear on the async queue, `NeverCull`).
/// @return Handle of the clear pass, or invalid if the handle is stale or the pass could not be added.
GP_RDG_API RDGPassHandle addClearUavPass(
    RDGBuilder& builder, RDGBufferHandle buffer, gp::UInt32 value, RDGPassFlags extraFlags = RDGPassFlags::None
) noexcept;

/// @brief Adds a compute pass setting every texel of one mip of `texture` to the unsigned integer `value`.
/// @details Declares one `UAVCompute` write on `mipIndex` (all array slices) and records `clearUAVUint` through a UAV
///          of the texture's own dimension. Use it for integer formats; normalized and float formats take the float
///          overload.
/// @note `texture` needs `TextureCreateFlags::UAV`.
/// @param[in,out] builder Graph builder with an active graph.
/// @param[in] texture Texture to clear.
/// @param[in] value Per-channel clear value.
/// @param[in] mipIndex Mip level to clear.
/// @param[in] extraFlags Flags added to `Compute` (`AsyncCompute` to clear on the async queue, `NeverCull`).
/// @return Handle of the clear pass, or invalid if the handle is stale, the mip is out of range, or the pass could not
///         be added.
GP_RDG_API RDGPassHandle addClearUavPass(
    RDGBuilder& builder,
    RDGTextureHandle texture,
    const rhi::resource::UIntVector4& value,
    gp::UInt32 mipIndex = 0u,
    RDGPassFlags extraFlags = RDGPassFlags::None
) noexcept;

/// @brief Adds a compute pass setting every texel of one mip of `texture` to the float `value`.
/// @details Float counterpart of the `UIntVector4` overload, recording `clearUAVFloat`.
/// @note `texture` needs `TextureCreateFlags::UAV`.
/// @param[in,out] builder Graph builder with an active graph.
/// @param[in] texture Texture to clear.
/// @param[in] value Per-channel clear value.
/// @param[in] mipIndex Mip level to clear.
/// @param[in] extraFlags Flags added to `Compute` (`AsyncCompute` to clear on the async queue, `NeverCull`).
/// @return Handle of the clear pass, or invalid if the handle is stale, the mip is out of range, or the pass could not
///         be added.
GP_RDG_API RDGPassHandle addClearUavPass(
    RDGBuilder& builder,
    RDGTextureHandle texture,
    const gp::math::Vector4<gp::Float32>& value,
    gp::UInt32 mipIndex = 0u,
    RDGPassFlags extraFlags = RDGPassFlags::None
) noexcept;

}   // namespace gp::rdg
