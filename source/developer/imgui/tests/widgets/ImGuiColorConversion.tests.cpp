// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "widgets/ImGuiColorConversion.hpp"
#include "imgui.h"
#include "maths/color/Color.hpp"
#include "maths/color/LinearColor.hpp"
#include <cmath>
#include <gtest/gtest.h>

namespace gp::imgui::tests
{

TEST(ImGuiColorConversionTest, ColorRoundTripsEveryChannelCode)
{
    for (gp::UInt32 code = 0u; code < 256u; ++code)
    {
        const gp::UInt8 value = static_cast<gp::UInt8>(code);
        const gp::math::Color color(
            value, static_cast<gp::UInt8>(255u - code), value, static_cast<gp::UInt8>(code / 2u)
        );

        EXPECT_EQ(toColor(toImVec4(color)), color) << "code " << code;
    }
}

TEST(ImGuiColorConversionTest, ColorMapsToNormalizedRgbaOrder)
{
    const ImVec4 normalized = toImVec4(gp::math::Color(255u, 0u, 51u, 102u));

    EXPECT_FLOAT_EQ(normalized.x, 1.0f);
    EXPECT_FLOAT_EQ(normalized.y, 0.0f);
    EXPECT_FLOAT_EQ(normalized.z, 0.2f);
    EXPECT_FLOAT_EQ(normalized.w, 0.4f);
}

TEST(ImGuiColorConversionTest, ToColorClampsOutOfRangeAndNaN)
{
    const gp::math::Color color = toColor(ImVec4(-0.5f, 2.0f, std::nanf(""), 0.5f));

    EXPECT_EQ(color.r, 0u);
    EXPECT_EQ(color.g, 255u);
    EXPECT_EQ(color.b, 0u);
    EXPECT_EQ(color.a, 128u);   // 127.5 rounds to nearest-up.
}

TEST(ImGuiColorConversionTest, LinearColorRawConversionPreservesHdr)
{
    const gp::math::LinearColor hdr(4.0f, 0.25f, 0.0f, 0.75f);

    EXPECT_EQ(toLinearColor(toImVec4(hdr)), hdr);
}

TEST(ImGuiColorConversionTest, DisplayConversionEncodesSrgbAndSaturates)
{
    // Linear 0.214 is sRGB ~0.5: the display value must be brighter than the raw linear value.
    const ImVec4 midGrey = toDisplayImVec4(gp::math::LinearColor(0.214f, 0.214f, 0.214f, 1.0f));
    EXPECT_NEAR(midGrey.x, 0.5f, 1.0f / 255.0f);
    EXPECT_FLOAT_EQ(midGrey.w, 1.0f);

    const ImVec4 hdr = toDisplayImVec4(gp::math::LinearColor(8.0f, 0.0f, 0.0f, 1.0f));
    EXPECT_FLOAT_EQ(hdr.x, 1.0f);
    EXPECT_FLOAT_EQ(hdr.y, 0.0f);
}

}   // namespace gp::imgui::tests
