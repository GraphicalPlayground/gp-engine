// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "EcsTypes.hpp"
#include "storage/Chunk.hpp"
#include <gtest/gtest.h>

namespace gp::ecs::tests
{

// Ordinary ordering.
static_assert(isVersionNewer(5u, 4u));
static_assert(!isVersionNewer(4u, 4u));
static_assert(!isVersionNewer(3u, 4u));

// A reference of 0 ("never seen") accepts every written version; a version of 0 ("never written") is never newer.
static_assert(isVersionNewer(1u, 0u));
static_assert(!isVersionNewer(0u, 7u));

// Across the UInt32 wrap: 2 was written after 0xFFFFFFF0, so it is newer, and not the other way around.
static_assert(isVersionNewer(2u, 0xFFFFFFF0u));
static_assert(!isVersionNewer(0xFFFFFFF0u, 2u));

TEST(ChangeVersionWrapTest, ColumnStampMovesForwardAcrossTheWrap)
{
    Chunk chunk{};
    chunk.markColumnWritten(0u, 0xFFFFFFFEu);
    chunk.markColumnWritten(0u, 3u);   // Written after the counter wrapped.
    EXPECT_EQ(chunk.columnVersions[0], 3u);

    chunk.markColumnWritten(0u, 0xFFFFFFFFu);   // Stale stamp from before the wrap: ignored.
    EXPECT_EQ(chunk.columnVersions[0], 3u);
}

}   // namespace gp::ecs::tests
