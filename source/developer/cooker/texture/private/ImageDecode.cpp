// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "ImageDescription.hpp"
#include "memory/Memory.hpp"
#include <climits>

GP_THIRD_PARTY_INCLUDES_START
// The cooker's own stb_image copy: STB_IMAGE_STATIC keeps its symbols out of the module's exports.
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_NO_STDIO
#define STBI_NO_GIF
#define STBI_NO_PIC
#define STBI_NO_PNM
#define STBI_NO_PSD
#include <stb_image.h>
GP_THIRD_PARTY_INCLUDES_END

namespace gp::cooker
{

bool decodeImage(
    const gp::ConstVectorView<UInt8> fileBytes, const ImageColorSpace colorSpace, ImageDescription& outImage
) noexcept
{
    outImage = ImageDescription{};
    if (fileBytes.isEmpty() || fileBytes.size() > static_cast<USize>(INT_MAX))
    {
        return false;
    }

    const stbi_uc* const data = fileBytes.data();
    const int length = static_cast<int>(fileBytes.size());
    int width = 0;
    int height = 0;
    int channels = 0;
    const bool isHdr = stbi_is_hdr_from_memory(data, length) != 0;
    void* const pixels = isHdr ? static_cast<void*>(stbi_loadf_from_memory(data, length, &width, &height, &channels, 4))
                               : static_cast<void*>(stbi_load_from_memory(data, length, &width, &height, &channels, 4));
    if (pixels == nullptr || width <= 0 || height <= 0)
    {
        stbi_image_free(pixels);
        return false;
    }

    outImage.width = static_cast<UInt32>(width);
    outImage.height = static_cast<UInt32>(height);
    outImage.pixelType = isHdr ? ImagePixelType::Float32 : ImagePixelType::UInt8;
    outImage.colorSpace = isHdr ? ImageColorSpace::Linear : colorSpace;
    const USize byteCount = static_cast<USize>(width) * static_cast<USize>(height) * outImage.getTexelBytes();
    outImage.pixels.resize(byteCount);
    gp::memory::copyMemory(outImage.pixels.data(), pixels, byteCount);
    stbi_image_free(pixels);
    return true;
}

bool packOcclusionRoughnessMetallic(
    const ImageDescription& occlusion, const ImageDescription& roughnessMetallic, ImageDescription& outImage
) noexcept
{
    const auto isLinear8 = [](const ImageDescription& image) -> bool
    {
        return image.isValid() && image.pixelType == ImagePixelType::UInt8 &&
               image.colorSpace == ImageColorSpace::Linear;
    };
    if (!isLinear8(occlusion) || !isLinear8(roughnessMetallic) || occlusion.width != roughnessMetallic.width ||
        occlusion.height != roughnessMetallic.height)
    {
        return false;
    }

    outImage = roughnessMetallic;
    for (USize i = 0u; i < outImage.pixels.size(); i += 4u)
    {
        outImage.pixels[i] = occlusion.pixels[i];
        outImage.pixels[i + 3u] = 255u;
    }
    return true;
}

}   // namespace gp::cooker
