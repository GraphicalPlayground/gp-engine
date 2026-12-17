// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "transfer/GpuTlsfCopyLayouts.hpp"
#include "../support/GoldenBytes.hpp"
#include <gtest/gtest.h>

namespace gp::rendercore::tests
{

TEST(LayoutsGpuTlsfCopyTest, CopyOpGoldenBytes)
{
    GpuTlsfCopyOpGpu op{};
    op.srcOffset = 0x00012340u;
    op.dstOffset = 0x00000100u;
    op.size = 0x00010004u;

    GoldenBytes().u32(0x00012340u).u32(0x00000100u).u32(0x00010004u).u32(0u).expectMatches(op);
}

TEST(LayoutsGpuTlsfCopyTest, ConstantsMatchTheShaderMirror)
{
    // `GpuTlsfCopyLayouts.hlsli` hard-codes the same values.
    EXPECT_EQ(kGpuTlsfCopyChunkSize, 65536u);
    EXPECT_EQ(kGpuTlsfCopyGroupSize, 64u);
    EXPECT_EQ(kGpuTlsfCopyStepBytes, 1024u);
    EXPECT_EQ(kGpuTlsfCopyModeParallel, 0u);
    EXPECT_EQ(kGpuTlsfCopyModeSequential, 1u);
}

}   // namespace gp::rendercore::tests
