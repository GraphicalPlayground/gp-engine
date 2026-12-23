// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "GltfMaterialTextures.hpp"
#include <gtest/gtest.h>

namespace gp::cooker::tests
{

namespace
{

/// @brief Image whose top quarter has one color and the rest another.
/// @param[in] colorSpace Color space of the image.
/// @param[in] top RGBA of the top quarter.
/// @param[in] rest RGBA of the other rows.
/// @return A 4x4 image.
ImageDescription makeImage(const ImageColorSpace colorSpace, const UInt8 (&top)[4], const UInt8 (&rest)[4])
{
    ImageDescription image{};
    image.width = 4u;
    image.height = 4u;
    image.colorSpace = colorSpace;
    for (UInt32 texel = 0u; texel < 16u; ++texel)
    {
        image.pixels.append(texel < 4u ? top : rest, 4u);
    }
    return image;
}

}   // namespace

TEST(GltfMaterialTexturesTest, MeanIsTakenInLinearLight)
{
    const ImageDescription color = makeImage(ImageColorSpace::SRGB, { 255, 188, 0, 255 }, { 255, 0, 0, 0 });
    const math::Vector4<Float32> mean = computeMeanTexel(color);
    EXPECT_NEAR(mean.x, 1.0f, 1e-5f);
    EXPECT_NEAR(mean.y, 0.5029f * 0.25f, 1e-3f);   // sRGB 188 is half of the light, not 74% of it.
    EXPECT_NEAR(mean.w, 0.25f, 1e-5f);             // Alpha is never encoded.
}

TEST(GltfMaterialTexturesTest, PlausibilityMeasuresSharesOfTheVisibleSurface)
{
    asset::MaterialBlobData material{};
    const ImageDescription none{};
    const ImageDescription coal = makeImage(ImageColorSpace::SRGB, { 5, 5, 5, 255 }, { 128, 128, 128, 255 });
    const ImageDescription nonMetal = makeImage(ImageColorSpace::Linear, { 0, 255, 0, 255 }, { 0, 255, 0, 255 });
    MaterialPlausibility shares = measureMaterialPlausibility(material, coal, nonMetal);
    EXPECT_FLOAT_EQ(shares.tooDarkShare, 0.25f);
    EXPECT_FLOAT_EQ(shares.tooBrightShare, 0.0f);
    EXPECT_FLOAT_EQ(shares.partialMetalShare, 0.0f);

    // The factors count too, and a glowing material may have a black base.
    material.baseColorFactor[0] = material.baseColorFactor[1] = material.baseColorFactor[2] = 0.01f;
    EXPECT_FLOAT_EQ(measureMaterialPlausibility(material, coal, nonMetal).tooDarkShare, 1.0f);
    material.emissiveFactor[1] = 1.0f;
    EXPECT_FLOAT_EQ(measureMaterialPlausibility(material, coal, nonMetal).tooDarkShare, 0.0f);

    // Without textures the factors stand alone; half metal is neither metal nor non-metal.
    material = asset::MaterialBlobData{};
    material.metallicFactor = 0.5f;
    shares = measureMaterialPlausibility(material, none, none);
    EXPECT_FLOAT_EQ(shares.tooBrightShare, 1.0f);
    EXPECT_FLOAT_EQ(shares.partialMetalShare, 1.0f);

    // Texels the mask cuts away are not part of the surface.
    material.metallicFactor = 0.0f;
    material.alphaMode = asset::MaterialAlphaMode::Mask;
    const ImageDescription leaf = makeImage(ImageColorSpace::SRGB, { 5, 5, 5, 0 }, { 128, 128, 128, 255 });
    EXPECT_FLOAT_EQ(measureMaterialPlausibility(material, leaf, none).tooDarkShare, 0.0f);
}

}   // namespace gp::cooker::tests
