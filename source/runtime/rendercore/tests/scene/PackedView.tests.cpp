// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "scene/PackedView.hpp"
#include "../support/GoldenBytes.hpp"
#include <gtest/gtest.h>

namespace gp::rendercore::tests
{

TEST(LayoutsPackedViewTest, DefaultViewHasNoHzbAndNoTests)
{
    const PackedView view{};

    EXPECT_EQ(view.hzbIndex, kPackedViewNoHzb);
    EXPECT_EQ(view.cullFlags, 0u);
    EXPECT_EQ(view.viewFlags, 0u);
    EXPECT_EQ(view.hzbMaxMip, 0u);
}

TEST(LayoutsPackedViewTest, GoldenBytes)
{
    // Every float holds its running index, so a moved or resized field shifts the whole image.
    PackedView view{};
    Float32 next = 0.0f;
    const auto fill = [&next](Float32* const values, const UInt32 count) -> void
    {
        for (UInt32 i = 0u; i < count; ++i)
        {
            values[i] = next;
            next += 1.0f;
        }
    };
    fill(view.viewProj, 16u);
    fill(view.hzbViewProj, 16u);
    for (Float32(&plane)[4]: view.frustumPlanes)
    {
        fill(plane, 4u);
    }
    fill(view.cameraPosition, 4u);
    fill(view.viewportSize, 4u);
    fill(view.lodParams, 4u);
    constexpr UInt32 kFloatCount = 68u;   // 16 + 16 + 24 + 4 + 4 + 4.
    view.cullFlags = 0x11u;
    view.viewFlags = kPackedViewFlagSwRaster;
    view.hzbIndex = 0u;
    view.hzbMaxMip = 9u;

    GoldenBytes golden{};
    for (UInt32 i = 0u; i < kFloatCount; ++i)
    {
        golden.f32(static_cast<Float32>(i));
    }
    golden.u32(0x11u).u32(1u).u32(0u).u32(9u).expectMatches(view);
}

}   // namespace gp::rendercore::tests
