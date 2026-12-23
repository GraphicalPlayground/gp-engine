// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "GltfMaterialTextures.hpp"
#include "maths/base/Arithmetic.hpp"
#include "maths/color/ColorTransfer.hpp"
#include <cmath>

namespace gp::cooker
{

namespace
{

/// @brief Reads one texel of an 8-bit image in linear light.
/// @param[in] image Valid 8-bit image.
/// @param[in] x Column.
/// @param[in] y Row.
/// @return Linear RGBA.
[[nodiscard]] math::Vector4<Float32>
    readLinearTexel(const ImageDescription& image, const UInt32 x, const UInt32 y) noexcept
{
    const UInt8* const texel = &image.pixels[(static_cast<USize>(y) * image.width + x) * 4u];
    math::Vector4<Float32> value(0.0f, 0.0f, 0.0f, static_cast<Float32>(texel[3]) / 255.0f);
    for (UInt32 channel = 0u; channel < 3u; ++channel)
    {
        const Float32 stored = static_cast<Float32>(texel[channel]) / 255.0f;
        value[static_cast<Int32>(channel)] =
            image.colorSpace == ImageColorSpace::SRGB ? math::ColorTransfer::decodeSRGB(stored) : stored;
    }
    return value;
}

/// @brief Checks that an image can be read by `readLinearTexel`.
/// @param[in] image Image.
/// @return True for a decoded 8-bit image.
[[nodiscard]] bool isReadable(const ImageDescription& image) noexcept
{
    return image.isValid() && image.pixelType == ImagePixelType::UInt8;
}

}   // namespace

bool GltfUvMapping::operator==(const GltfUvMapping& other) const noexcept
{
    return texCoord == other.texCoord && rotation == other.rotation && offset.x == other.offset.x &&
           offset.y == other.offset.y && scale.x == other.scale.x && scale.y == other.scale.y;
}

math::Vector2<Float32> GltfUvMapping::apply(const math::Vector2<Float32>& uv) const noexcept
{
    // V points down, so a counter-clockwise turn has the sine signs swapped from the textbook matrix.
    const Float32 cosine = std::cos(rotation);
    const Float32 sine = std::sin(rotation);
    const Float32 u = uv.x * scale.x;
    const Float32 v = uv.y * scale.y;
    return math::Vector2<Float32>(cosine * u + sine * v + offset.x, cosine * v - sine * u + offset.y);
}

GltfUvMapping getUvMapping(const fastgltf::TextureInfo& info) noexcept
{
    GltfUvMapping mapping{};
    mapping.texCoord = static_cast<UInt32>(info.texCoordIndex);
    if (info.transform)
    {
        const fastgltf::TextureTransform& transform = *info.transform;
        mapping.rotation = static_cast<Float32>(transform.rotation);
        mapping.offset = math::Vector2<Float32>(
            static_cast<Float32>(transform.uvOffset[0]), static_cast<Float32>(transform.uvOffset[1])
        );
        mapping.scale = math::Vector2<Float32>(
            static_cast<Float32>(transform.uvScale[0]), static_cast<Float32>(transform.uvScale[1])
        );
        if (transform.texCoordIndex.has_value())
        {
            mapping.texCoord = static_cast<UInt32>(*transform.texCoordIndex);
        }
    }
    return mapping;
}

GltfUvMapping getMaterialUvMapping(const fastgltf::Material& material) noexcept
{
    if (material.pbrData.baseColorTexture.has_value())
    {
        return getUvMapping(*material.pbrData.baseColorTexture);
    }
    if (material.normalTexture.has_value())
    {
        return getUvMapping(*material.normalTexture);
    }
    if (material.pbrData.metallicRoughnessTexture.has_value())
    {
        return getUvMapping(*material.pbrData.metallicRoughnessTexture);
    }
    if (material.emissiveTexture.has_value())
    {
        return getUvMapping(*material.emissiveTexture);
    }
    return material.occlusionTexture.has_value() ? getUvMapping(*material.occlusionTexture) : GltfUvMapping{};
}

math::Vector4<Float32> computeMeanTexel(const ImageDescription& image) noexcept
{
    if (!isReadable(image))
    {
        return math::Vector4<Float32>(1.0f, 1.0f, 1.0f, 1.0f);
    }
    Float64 sums[4]{};
    for (UInt32 y = 0u; y < image.height; ++y)
    {
        for (UInt32 x = 0u; x < image.width; ++x)
        {
            const math::Vector4<Float32> texel = readLinearTexel(image, x, y);
            for (UInt32 channel = 0u; channel < 4u; ++channel)
            {
                sums[channel] += static_cast<Float64>(texel[static_cast<Int32>(channel)]);
            }
        }
    }
    const Float64 count = static_cast<Float64>(image.width) * static_cast<Float64>(image.height);
    return math::Vector4<Float32>(
        static_cast<Float32>(sums[0] / count),
        static_cast<Float32>(sums[1] / count),
        static_cast<Float32>(sums[2] / count),
        static_cast<Float32>(sums[3] / count)
    );
}

MaterialPlausibility measureMaterialPlausibility(
    const asset::MaterialBlobData& material,
    const ImageDescription& baseColor,
    const ImageDescription& roughnessMetallic
) noexcept
{
    const bool hasBaseColor = isReadable(baseColor);
    const bool hasMetallic = isReadable(roughnessMetallic);
    // A 256 x 256 grid is enough for a share of the surface, and lets the two maps differ in size.
    const UInt32 gridSize = (hasBaseColor || hasMetallic) ? 256u : 1u;
    const bool isEmitter =
        material.emissiveFactor[0] > 0.0f || material.emissiveFactor[1] > 0.0f || material.emissiveFactor[2] > 0.0f;

    UInt32 counted = 0u;
    UInt32 tooDark = 0u;
    UInt32 tooBright = 0u;
    UInt32 partialMetal = 0u;
    for (UInt32 gridY = 0u; gridY < gridSize; ++gridY)
    {
        for (UInt32 gridX = 0u; gridX < gridSize; ++gridX)
        {
            const auto readAt = [gridX, gridY, gridSize](const ImageDescription& image) -> math::Vector4<Float32>
            {
                return readLinearTexel(image, gridX * image.width / gridSize, gridY * image.height / gridSize);
            };
            const math::Vector4<Float32> color =
                hasBaseColor ? readAt(baseColor) : math::Vector4<Float32>(1.0f, 1.0f, 1.0f, 1.0f);
            if (material.alphaMode == asset::MaterialAlphaMode::Mask &&
                color.w * material.baseColorFactor[3] < material.alphaCutoff)
            {
                continue;
            }
            ++counted;
            const Float32 metallic = material.metallicFactor * (hasMetallic ? readAt(roughnessMetallic).z : 1.0f);
            const Float32 red = color.x * material.baseColorFactor[0];
            const Float32 green = color.y * material.baseColorFactor[1];
            const Float32 blue = color.z * material.baseColorFactor[2];
            const Float32 brightest = gp::math::max(red, gp::math::max(green, blue));
            const Float32 darkest = gp::math::min(red, gp::math::min(green, blue));
            // A black base under an emissive color is how lamps and screens are authored.
            tooDark += (brightest < kMinPlausibleAlbedo && metallic < 0.5f && !isEmitter) ? 1u : 0u;
            tooBright += (darkest > kMaxPlausibleAlbedo) ? 1u : 0u;
            partialMetal += (metallic > 0.1f && metallic < 0.9f) ? 1u : 0u;
        }
    }

    MaterialPlausibility result{};
    if (counted > 0u)
    {
        result.tooDarkShare = static_cast<Float32>(tooDark) / static_cast<Float32>(counted);
        result.tooBrightShare = static_cast<Float32>(tooBright) / static_cast<Float32>(counted);
        result.partialMetalShare = static_cast<Float32>(partialMetal) / static_cast<Float32>(counted);
    }
    return result;
}

}   // namespace gp::cooker
