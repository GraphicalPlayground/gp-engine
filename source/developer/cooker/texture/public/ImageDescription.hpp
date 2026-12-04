// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"      // IWYU pragma: keep
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CookerTexture.hpp"
#include "CoreMinimal.hpp"

namespace gp::cooker
{

/// @brief Transfer function of an image's stored values.
enum class ImageColorSpace : UInt8
{
    Linear = 0,   //<! Values are linear (data maps, normal maps, HDR).
    SRGB = 1      //<! RGB is sRGB-encoded; alpha is always linear.
};

/// @brief Storage type of each channel.
enum class ImagePixelType : UInt8
{
    UInt8 = 0,    //<! 4 bytes per texel, `UNorm8` RGBA.
    Float32 = 1   //<! 16 bytes per texel, `Float32` RGBA.
};

/// @brief Decoded, importer-agnostic 2D image: always 4 channels (RGBA), tightly packed rows.
struct ImageDescription
{
public:
    UInt32 width{ 0u };                                    //<! Width in texels.
    UInt32 height{ 0u };                                   //<! Height in texels.
    ImagePixelType pixelType{ ImagePixelType::UInt8 };     //<! Channel storage.
    ImageColorSpace colorSpace{ ImageColorSpace::SRGB };   //<! Transfer function of RGB.
    gp::Vector<UInt8> pixels{};                            //<! `width * height` texels, RGBA.

public:
    /// @brief Returns the byte size of one texel.
    /// @return 4 for `UInt8`, 16 for `Float32`.
    [[nodiscard]] constexpr UInt32 getTexelBytes() const noexcept
    {
        return pixelType == ImagePixelType::UInt8 ? 4u : 16u;
    }

    /// @brief Checks that the pixel buffer matches the dimensions.
    /// @return True when width, height and the buffer size agree.
    [[nodiscard]] constexpr bool isValid() const noexcept
    {
        return width > 0u && height > 0u &&
               pixels.size() == static_cast<USize>(width) * static_cast<USize>(height) * getTexelBytes();
    }
};

/// @brief Decodes a PNG / JPEG / TGA / BMP / Radiance `.hdr` file to RGBA.
/// @details LDR files decode to `UInt8` with the given color space; `.hdr` decodes to linear `Float32`.
/// @param[in] fileBytes Encoded file content.
/// @param[in] colorSpace Color space of an LDR image (glTF: sRGB for base color and emissive, linear otherwise).
/// @param[out] outImage Receives the image.
/// @return False if the file could not be decoded.
[[nodiscard]] GP_COOKER_TEXTURE_API bool decodeImage(
    const gp::ConstVectorView<UInt8> fileBytes, const ImageColorSpace colorSpace, ImageDescription& outImage
) noexcept;

/// @brief Packs glTF occlusion (R of its own map) with roughness (G) and metallic (B) into one ORM image.
/// @details glTF already stores roughness in G and metallic in B, so only R is replaced; alpha is set to 1.
/// @param[in] occlusion Occlusion image (linear `UInt8`).
/// @param[in] roughnessMetallic Metallic-roughness image (linear `UInt8`), same size.
/// @param[out] outImage Receives the packed linear `UInt8` image.
/// @return False if the images are not both valid, linear `UInt8` and the same size.
[[nodiscard]] GP_COOKER_TEXTURE_API bool packOcclusionRoughnessMetallic(
    const ImageDescription& occlusion, const ImageDescription& roughnessMetallic, ImageDescription& outImage
) noexcept;

}   // namespace gp::cooker
