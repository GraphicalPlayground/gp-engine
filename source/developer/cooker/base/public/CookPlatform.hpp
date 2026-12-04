// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/views/StringView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"

namespace gp::cooker
{

/// @brief Target the cooked data is encoded for; it selects the texture block-compression family.
enum class CookPlatform : UInt8
{
    DesktopBC = 0,     //<! PC / console GPUs: BC4, BC5, BC6H, BC7.
    MobileASTC = 1,    //<! Mobile GPUs: ASTC LDR / HDR.
    Uncompressed = 2   //<! No block compression (RGBA8 / RGBA16F); fastest cook, for debugging and tools.
};

/// @brief Returns the name of a platform, as used in logs and cook settings.
/// @param[in] platform Platform to name.
/// @return Static string such as `"DesktopBC"`.
[[nodiscard]] constexpr gp::StringView toString(const CookPlatform platform) noexcept
{
    switch (platform)
    {
    case CookPlatform::DesktopBC:
        return "DesktopBC";
    case CookPlatform::MobileASTC:
        return "MobileASTC";
    case CookPlatform::Uncompressed:
        return "Uncompressed";
    default:
        break;
    }
    return "Unknown";
}

}   // namespace gp::cooker
