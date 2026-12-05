// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "AssetBlobWriter.hpp"
#include "CookerTexture.hpp"
#include "CookPlatform.hpp"
#include "CoreMinimal.hpp"
#include "ImageDescription.hpp"
#include "maths/color/PixelFormat.hpp"   // IWYU pragma: keep
#include "TextureCookSettings.hpp"

namespace gp::thread
{

class JobSystem;

}   // namespace gp::thread

namespace gp::cooker
{

/// @brief Version of the `GPTX` payload produced by `cookTexture`; bump it to invalidate every cached texture.
inline constexpr UInt32 kTextureCookerVersion = 1u;

/// @brief Picks the stored pixel format of a texture.
/// @details | Usage | DesktopBC | MobileASTC |
///          | BaseColor | BC7 | ASTC 4x4 |
///          | Normal | BC5 | ASTC 4x4 |
///          | Mask | BC7, or BC4 when single-channel | ASTC 6x6 |
///          | HDR | BC6H (unsigned) | ASTC 4x4 HDR |
///          | UI | RGBA8 | RGBA8 |
///          `Uncompressed` stores RGBA8, or RGBA16F for HDR. sRGB is a flag of the layout, not part of the format.
/// @param[in] settings Cook settings (usage, single-channel hint).
/// @param[in] platform Target platform.
/// @return The `PixelFormat` written to `TextureLayoutHeader::format`.
[[nodiscard]] GP_COOKER_TEXTURE_API math::PixelFormat
    selectTextureFormat(const TextureCookSettings& settings, const CookPlatform platform) noexcept;

/// @brief Cooks an image into the chunks of a `GPTX` blob.
/// @details Pipeline:
///          1. Convert to linear `Float32` RGBA (sRGB decoded before any filtering).
///          2. Build the mip chain with a 2x2 box filter in linear space; normal maps are renormalized per mip, and
///             alpha coverage at `alphaCoverageCutoff` is preserved by rescaling each mip's alpha.
///          3. Encode every mip in `selectTextureFormat(settings, platform)`.
///          4. Write `TextureLayout` (header + `MipEntry` per mip), one `MipLevel0 + n` chunk per mip of at least
///             `kMipTailMaxBytes`, and the remaining small mips in one `MipTail` chunk.
/// @param[in] image Source image.
/// @param[in] settings Cook settings.
/// @param[in] platform Target platform.
/// @param[in,out] writer Blob writer (created with `AssetType::Texture`) that receives the chunks.
/// @param[in,out] jobSystem Optional job system used to parallelize block compression; nullptr runs single-threaded.
/// @return False if the image is invalid or encoding failed.
[[nodiscard]] GP_COOKER_TEXTURE_API bool cookTexture(
    const ImageDescription& image,
    const TextureCookSettings& settings,
    const CookPlatform platform,
    AssetBlobWriter& writer,
    gp::thread::JobSystem* const jobSystem = nullptr
) noexcept;

}   // namespace gp::cooker
