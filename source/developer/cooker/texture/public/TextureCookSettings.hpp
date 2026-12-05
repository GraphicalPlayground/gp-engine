// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "texture/TextureLayout.hpp"
#include <type_traits>

namespace gp::cooker
{

/// @brief Knobs of the texture cooker that change its output (they are hashed into the DDC key).
struct TextureCookSettings
{
public:
    rendercore::TextureUsage usage{
        rendercore::TextureUsage::BaseColor
    };   //<! Sampling intent; drives filtering and format.
    bool shouldGenerateMips{ true };       //<! False keeps mip 0 only.
    bool isSingleChannel{ false };         //<! Only R carries data (a `Mask` such as occlusion): BC4 on desktop.
    UInt8 reserved{ 0u };                  //<! Padding; always 0 (hashed).
    Float32 alphaCoverageCutoff{ 0.0f };   //<! Alpha-test threshold whose coverage every mip keeps; 0 disables.
    Float32 compressionQuality{
        0.1f
    };   //<! Block-encoder quality in `[0, 1]` (BC7; higher trades cook time for PSNR).
};

static_assert(std::is_trivially_copyable_v<TextureCookSettings>, "Settings are hashed as raw bytes.");

}   // namespace gp::cooker
