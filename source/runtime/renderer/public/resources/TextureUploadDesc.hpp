// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/views/StringView.hpp"   // IWYU pragma: keep
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "texture/TextureLayout.hpp"

namespace gp::renderer
{

/// @brief Non-owning description of one cooked texture: its layout and the bytes of the mips loaded so far.
/// @details `mips[i]` holds mip `i`, all layers, tightly packed in `layout.format` (`computeMipByteSize`). An empty
///          view means the mip is not loaded yet: the texture is created with every mip and the missing ones arrive
///          later through streaming, so a texture is usable as soon as its mip tail is in.
/// @note The views only need to outlive the call they are passed to; the renderer copies what it keeps.
struct TextureUploadDesc
{
    /// @brief Debug label of the texture.
    gp::StringView debugName{};

    /// @brief Size, format, dimension, usage and mip count of the texture.
    rendercore::TextureLayoutHeader layout{};

    /// @brief `layout.mipCount` byte views, mip 0 first; empty for a mip not loaded yet.
    gp::ConstVectorView<gp::ConstVectorView<UInt8>> mips{};
};

}   // namespace gp::renderer
