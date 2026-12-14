// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "geometry/ClusterPageFeedback.hpp"
#include <gtest/gtest.h>

namespace gp::rendercore::tests
{

static_assert(getPageFeedbackDedupMaskWordCount(32u) == 1u, "Slot math must stay constexpr.");

TEST(ClusterPageFeedbackTest, DedupMaskWordCountRoundsUpToWholeWords)
{
    EXPECT_EQ(getPageFeedbackDedupMaskWordCount(0u), 0u);
    EXPECT_EQ(getPageFeedbackDedupMaskWordCount(1u), 1u);
    EXPECT_EQ(getPageFeedbackDedupMaskWordCount(32u), 1u);
    EXPECT_EQ(getPageFeedbackDedupMaskWordCount(33u), 2u);
    EXPECT_EQ(getPageFeedbackDedupMaskWordCount(4096u), 128u);
}

TEST(ClusterPageFeedbackTest, DedupMaskStartsRightAfterEntries)
{
    EXPECT_EQ(getPageFeedbackDedupMaskByteOffset(0u), 16u);
    EXPECT_EQ(getPageFeedbackDedupMaskByteOffset(1u), 24u);
    EXPECT_EQ(getPageFeedbackDedupMaskByteOffset(1024u), 16u + 1024u * 8u);
}

TEST(ClusterPageFeedbackTest, SlotBytesCoverHeaderEntriesAndMask)
{
    EXPECT_EQ(getPageFeedbackSlotBytes(0u, 0u), 16u);
    EXPECT_EQ(getPageFeedbackSlotBytes(4u, 0u), 16u + 4u * 8u);
    EXPECT_EQ(getPageFeedbackSlotBytes(4u, 3u), 16u + 4u * 8u + 3u * 4u);

    // The mask must end exactly where the slot ends, so a slot stride never clips the last word.
    const UInt32 maskWords = getPageFeedbackDedupMaskWordCount(100u);
    EXPECT_EQ(getPageFeedbackSlotBytes(64u, maskWords), getPageFeedbackDedupMaskByteOffset(64u) + maskWords * 4u);
}

}   // namespace gp::rendercore::tests
