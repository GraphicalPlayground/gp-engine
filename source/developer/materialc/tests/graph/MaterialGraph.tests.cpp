// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "graph/MaterialGraph.hpp"
#include <gtest/gtest.h>

namespace gp::materialc::tests
{

TEST(MaterialGraphTest, SwizzleMaskAcceptsXyzwAndRgbaAndRejectsMalformedMasks)
{
    MaterialGraph graph{};
    const MaterialNodeId color = graph.addInput(MaterialNodeKind::VertexColor);

    const MaterialNodeId zyx = graph.addSwizzle(color, "zyx");
    ASSERT_NE(zyx, kInvalidMaterialNode);
    const MaterialNode& node = graph.getNodes()[zyx];
    EXPECT_EQ(node.componentCount, 3u);
    EXPECT_EQ(node.swizzle[0], 2u);
    EXPECT_EQ(node.swizzle[1], 1u);
    EXPECT_EQ(node.swizzle[2], 0u);

    const MaterialNodeId alpha = graph.addSwizzle(color, "a");
    ASSERT_NE(alpha, kInvalidMaterialNode);
    EXPECT_EQ(graph.getNodes()[alpha].swizzle[0], 3u);

    EXPECT_EQ(graph.addSwizzle(color, ""), kInvalidMaterialNode);
    EXPECT_EQ(graph.addSwizzle(color, "xq"), kInvalidMaterialNode);
    EXPECT_EQ(graph.addSwizzle(color, "xyzwx"), kInvalidMaterialNode);
}

TEST(MaterialGraphTest, CustomInterpolatorsDriveVertexOutputsUpToTheLimit)
{
    MaterialGraph graph{};
    const MaterialNodeId position = graph.addInput(MaterialNodeKind::WorldPosition);

    for (UInt32 i = 0u; i < rendercore::kMaxMaterialCustomInterpolators; ++i)
    {
        const MaterialNodeId interpolator = graph.addCustomInterpolator(position);
        ASSERT_NE(interpolator, kInvalidMaterialNode);
        EXPECT_EQ(graph.getNodes()[interpolator].interpolatorIndex, i);
        const MaterialOutput output =
            static_cast<MaterialOutput>(static_cast<UInt32>(MaterialOutput::CustomInterpolator0) + i);
        EXPECT_EQ(graph.getOutput(output), position);
    }
    EXPECT_EQ(graph.addCustomInterpolator(position), kInvalidMaterialNode);
}

TEST(MaterialGraphTest, SetOutputIgnoresCustomInterpolatorSlots)
{
    MaterialGraph graph{};
    const MaterialNodeId one = graph.addConstant(1.0f);

    graph.setOutput(MaterialOutput::Roughness, one);
    graph.setOutput(MaterialOutput::CustomInterpolator0, one);

    EXPECT_EQ(graph.getOutput(MaterialOutput::Roughness), one);
    EXPECT_EQ(graph.getOutput(MaterialOutput::CustomInterpolator0), kInvalidMaterialNode);
}

TEST(MaterialGraphTest, OutputStageAndWidthClassification)
{
    EXPECT_FALSE(isVertexMaterialOutput(MaterialOutput::BaseColor));
    EXPECT_FALSE(isVertexMaterialOutput(MaterialOutput::AmbientOcclusion));
    EXPECT_TRUE(isVertexMaterialOutput(MaterialOutput::WorldPositionOffset));
    EXPECT_TRUE(isVertexMaterialOutput(MaterialOutput::CustomInterpolator3));

    EXPECT_EQ(getMaterialOutputWidth(MaterialOutput::BaseColor), 3u);
    EXPECT_EQ(getMaterialOutputWidth(MaterialOutput::Roughness), 1u);
    EXPECT_EQ(getMaterialOutputWidth(MaterialOutput::Normal), 3u);
    EXPECT_EQ(getMaterialOutputWidth(MaterialOutput::CustomInterpolator1), 4u);
}

}   // namespace gp::materialc::tests
