// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "transfer/RDGReadbackRing.hpp"
#include "../support/RDGDeviceTestFixture.hpp"
#include "transfer/RDGClearPasses.hpp"

namespace gp::rdg::tests
{

namespace
{

using rhi::resource::BufferUsageFlags;
using rhi::sync::ResourceAccess;

constexpr gp::UInt64 kLatency = RDGReadbackBufferRing::kReadLatencyFrames;

/// @brief Payload of the typed-ring tests: four words, all set to one value by a buffer clear.
struct FourWords
{
    gp::UInt32 words[4];
};

[[nodiscard]] rhi::resource::BufferDesc makeSourceDesc(const gp::UInt32 numBytes) noexcept
{
    return rhi::resource::BufferCreateDesc::create(
        "ReadbackSource", numBytes, 4u, BufferUsageFlags::StructuredBuffer | BufferUsageFlags::UnorderedAccess
    );
}

/// @brief Base fixture of both backends: steps graph frames and feeds each one a fresh source buffer.
template <typename InDeviceTest>
class RDGReadbackRingTestBase : public InDeviceTest
{
protected:
    gp::UInt8 m_bytes[16]{};

    /// @brief Closes the open frame and opens `frameIndex` (no-op when that frame is the open one).
    void stepToFrame(const gp::UInt64 frameIndex) noexcept
    {
        if (this->m_isFrameOpen && this->m_builder.getFrameIndex() == frameIndex)
        {
            return;
        }
        this->endFrame();
        this->beginFrame(frameIndex);
    }

    /// @brief Creates a 16-byte graph buffer and clears every word to `value` (the clear is kept by the ring copy).
    [[nodiscard]] RDGBufferHandle createClearedSource(const gp::UInt32 value) noexcept
    {
        const RDGBufferHandle source = this->m_builder.createBuffer("ReadbackSource", makeSourceDesc(16u));
        static_cast<void>(addClearUavPass(this->m_builder, source, value));
        return source;
    }

    /// @brief Returns a 16-byte view over `m_bytes`.
    [[nodiscard]] gp::VectorView<gp::UInt8> bytesView() noexcept
    {
        return gp::VectorView<gp::UInt8>(m_bytes, sizeof(m_bytes));
    }
};

using RDGReadbackRingNullTest = RDGReadbackRingTestBase<RDGNullDeviceTest>;
using RDGReadbackRingVulkanTest = RDGReadbackRingTestBase<RDGVulkanDeviceTest>;

}   // namespace

static_assert(RDGReadbackBufferRing::kSlotCount == kMaxFramesInFlight + 1u);
static_assert(RDGReadbackBufferRing::kReadLatencyFrames == kMaxFramesInFlight);

TEST_F(RDGReadbackRingNullTest, InitializeAndReleaseDriveTheRingState)
{
    RDGReadbackBufferRing ring{};
    EXPECT_FALSE(ring.isValid());
    EXPECT_EQ(ring.getSlotBytes(), 0u);
    EXPECT_EQ(ring.getPendingCount(), 0u);

    EXPECT_FALSE(ring.initialize("Ring", 0u));
    EXPECT_FALSE(ring.isValid());

    ASSERT_TRUE(ring.initialize("Ring", 16u));
    EXPECT_TRUE(ring.isValid());
    EXPECT_EQ(ring.getSlotBytes(), 16u);
    EXPECT_EQ(ring.getPendingCount(), 0u);

    ASSERT_TRUE(ring.enqueue(m_builder, createClearedSource(1u)).isValid());
    EXPECT_EQ(ring.getPendingCount(), 1u);

    // Re-initializing resizes the slots and forgets what was pending.
    ASSERT_TRUE(ring.initialize("Ring", 32u));
    EXPECT_EQ(ring.getSlotBytes(), 32u);
    EXPECT_EQ(ring.getPendingCount(), 0u);

    ring.release();
    EXPECT_FALSE(ring.isValid());
    EXPECT_EQ(ring.getSlotBytes(), 0u);
    EXPECT_EQ(ring.getPendingCount(), 0u);
}

TEST_F(RDGReadbackRingNullTest, ReleasedRingClaimsNoSlot)
{
    RDGReadbackBufferRing ring{};
    const gp::UInt32 bufferCount = m_builder.getBufferCount();
    const RDGBufferHandle source = createClearedSource(1u);

    EXPECT_FALSE(ring.enqueue(m_builder, source).isValid());
    EXPECT_FALSE(ring.tryRead(100u, bytesView()));
    EXPECT_EQ(ring.getPendingCount(), 0u);
    EXPECT_EQ(m_builder.getBufferCount(), bufferCount + 1u);
}

TEST_F(RDGReadbackRingNullTest, EnqueueCopiesOneSlotFromTheSource)
{
    RDGReadbackBufferRing ring{};
    ASSERT_TRUE(ring.initialize("Ring", 8u));
    const RDGBufferHandle source = createClearedSource(1u);

    const RDGPassHandle pass = ring.enqueue(m_builder, source, 8u);

    const RDGPassNode* const node = m_builder.getPassNode(pass);
    ASSERT_NE(node, nullptr);
    EXPECT_EQ(node->flags, RDGPassFlags::Copy | RDGPassFlags::Readback);
    ASSERT_EQ(node->reads.size(), 1u);
    EXPECT_EQ(node->reads[0].resourceIndex, source.getIndex());
    EXPECT_EQ(node->reads[0].access, ResourceAccess::CopySrc);
    // The staging buffer lives outside the graph: only the `Readback` flag keeps the pass alive.
    EXPECT_EQ(node->writes.size(), 0u);
    EXPECT_EQ(ring.getPendingCount(), 1u);
}

TEST_F(RDGReadbackRingNullTest, EnqueueRejectsASourceShorterThanOneSlot)
{
    RDGReadbackBufferRing ring{};
    ASSERT_TRUE(ring.initialize("Ring", 16u));
    const RDGBufferHandle source = createClearedSource(1u);
    const gp::UInt32 passCount = m_builder.getPassCount();

    EXPECT_FALSE(ring.enqueue(m_builder, source, 4u).isValid());
    EXPECT_FALSE(ring.enqueue(m_builder, source, 1024u).isValid());
    EXPECT_EQ(ring.getPendingCount(), 0u);
    EXPECT_EQ(m_builder.getPassCount(), passCount);
}

TEST_F(RDGReadbackRingNullTest, SlotBecomesReadableAfterTheLatency)
{
    RDGReadbackBufferRing ring{};
    ASSERT_TRUE(ring.initialize("Ring", 16u));
    ASSERT_TRUE(ring.enqueue(m_builder, createClearedSource(1u)).isValid());
    ASSERT_TRUE(executeGraph());

    for (gp::UInt64 frame = 0u; frame < kLatency; ++frame)
    {
        EXPECT_FALSE(ring.tryRead(frame, bytesView())) << "frame " << frame;
    }
    EXPECT_EQ(ring.getPendingCount(), 1u);
    EXPECT_TRUE(ring.tryRead(kLatency, bytesView()));
    EXPECT_EQ(ring.getPendingCount(), 0u);
    EXPECT_FALSE(ring.tryRead(kLatency + 1u, bytesView()));
}

TEST_F(RDGReadbackRingNullTest, TooSmallDestinationLeavesTheSlotPending)
{
    RDGReadbackBufferRing ring{};
    ASSERT_TRUE(ring.initialize("Ring", 16u));
    ASSERT_TRUE(ring.enqueue(m_builder, createClearedSource(1u)).isValid());

    EXPECT_FALSE(ring.tryRead(kLatency, gp::VectorView<gp::UInt8>(m_bytes, 15u)));
    EXPECT_EQ(ring.getPendingCount(), 1u);
}

TEST_F(RDGReadbackRingNullTest, SteadyStateReadsOneSlotPerFrameInEitherOrder)
{
    RDGReadbackBufferRing readFirst{};
    RDGReadbackBufferRing enqueueFirst{};
    ASSERT_TRUE(readFirst.initialize("ReadFirst", 16u));
    ASSERT_TRUE(enqueueFirst.initialize("EnqueueFirst", 16u));

    for (gp::UInt64 frame = 0u; frame < 12u; ++frame)
    {
        stepToFrame(frame);
        const bool isReadable = frame >= kLatency;
        EXPECT_EQ(readFirst.tryRead(frame, bytesView()), isReadable) << "frame " << frame;
        const RDGBufferHandle source = createClearedSource(1u);
        ASSERT_TRUE(readFirst.enqueue(m_builder, source).isValid());
        ASSERT_TRUE(enqueueFirst.enqueue(m_builder, source).isValid());
        EXPECT_EQ(enqueueFirst.tryRead(frame, bytesView()), isReadable) << "frame " << frame;
        ASSERT_TRUE(executeGraph()) << "frame " << frame;
    }
    // Neither order ever overwrites an unread slot.
    EXPECT_EQ(readFirst.getPendingCount(), static_cast<gp::UInt32>(kLatency));
    EXPECT_EQ(enqueueFirst.getPendingCount(), static_cast<gp::UInt32>(kLatency));
}

TEST_F(RDGReadbackRingNullTest, FullRingOverwritesItsOldestUnreadSlot)
{
    RDGReadbackBufferRing ring{};
    ASSERT_TRUE(ring.initialize("Ring", 16u));

    for (gp::UInt64 frame = 0u; frame <= RDGReadbackBufferRing::kSlotCount; ++frame)
    {
        stepToFrame(frame);
        ASSERT_TRUE(ring.enqueue(m_builder, createClearedSource(1u)).isValid());
        ASSERT_TRUE(executeGraph());
    }
    EXPECT_EQ(ring.getPendingCount(), RDGReadbackBufferRing::kSlotCount);

    // Frame 0 was dropped: the oldest slot is frame 1's, readable from frame 1 + latency only.
    EXPECT_FALSE(ring.tryRead(kLatency, bytesView()));
    EXPECT_TRUE(ring.tryRead(1u + kLatency, bytesView()));
    EXPECT_EQ(ring.getPendingCount(), RDGReadbackBufferRing::kSlotCount - 1u);
}

TEST_F(RDGReadbackRingNullTest, TypedRingForwardsToTheByteRing)
{
    RDGReadbackRing<FourWords> ring{};
    EXPECT_FALSE(ring.isValid());
    ASSERT_TRUE(ring.initialize("TypedRing"));
    EXPECT_TRUE(ring.isValid());

    ASSERT_TRUE(ring.enqueue(m_builder, createClearedSource(2u)).isValid());
    ASSERT_TRUE(ring.enqueue(m_builder, createClearedSource(3u)).isValid());
    EXPECT_EQ(ring.getPendingCount(), 2u);
    ASSERT_TRUE(executeGraph());

    FourWords payload{};
    EXPECT_FALSE(ring.tryRead(kLatency - 1u, payload));
    EXPECT_TRUE(ring.tryRead(kLatency, payload));
    EXPECT_EQ(ring.getPendingCount(), 1u);

    ring.release();
    EXPECT_FALSE(ring.isValid());
    EXPECT_EQ(ring.getPendingCount(), 0u);
}

TEST_F(RDGReadbackRingNullTest, RecordsRingCopiesAcrossFramesWithoutValidationErrors)
{
    RDGReadbackRing<FourWords> ring{};
    ASSERT_TRUE(ring.initialize("Ring"));

    for (gp::UInt64 frame = 0u; frame < 6u; ++frame)
    {
        stepToFrame(frame);
        FourWords payload{};
        static_cast<void>(ring.tryRead(frame, payload));
        ASSERT_TRUE(ring.enqueue(m_builder, createClearedSource(static_cast<gp::UInt32>(frame))).isValid());
        ASSERT_TRUE(executeGraph()) << "frame " << frame;
    }
    EXPECT_EQ(getReportedErrorCount(), 0u) << rhi::validation::getLastValidationFailureMessage().data();
}

TEST_F(RDGReadbackRingVulkanTest, SlotOfANeverExecutedGraphIsDropped)
{
    RDGReadbackBufferRing ring{};
    ASSERT_TRUE(ring.initialize("Ring", 16u));
    ASSERT_TRUE(ring.enqueue(m_builder, createClearedSource(1u)).isValid());

    EXPECT_FALSE(ring.tryRead(kLatency, bytesView()));
    EXPECT_EQ(ring.getPendingCount(), 0u);
}

TEST_F(RDGReadbackRingVulkanTest, ReadWaitsForACopyTheGpuHasNotFinished)
{
    RDGStagingReadback readback{};
    ASSERT_TRUE(readback.initialize("Readback"));
    for (gp::UInt32 round = 1u; round <= 3u; ++round)
    {
        stepToFrame(round);
        ASSERT_TRUE(readback.enqueue(m_builder, createClearedSource(round), 0u, 16u).isValid());
        // No `executeGraph()`: it drains the GPU, and nothing has submitted this copy yet.
        rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
        ASSERT_EQ(m_builder.compile(m_pool, cmdList).status, RDGCompileStatus::Success);
        ASSERT_TRUE(m_builder.execute(cmdList));

        ASSERT_TRUE(readback.read(bytesView()));
        EXPECT_EQ(m_bytes[0], static_cast<gp::UInt8>(round));
        EXPECT_EQ(m_bytes[12], static_cast<gp::UInt8>(round));
    }
    EXPECT_EQ(getReportedErrorCount(), 0u) << m_vulkanErrors.m_lastMessage.data();
}

TEST_F(RDGReadbackRingVulkanTest, ReturnsFrameNDataAtFrameNPlusLatency)
{
    RDGReadbackRing<FourWords> ring{};
    ASSERT_TRUE(ring.initialize("Ring"));
    constexpr gp::UInt64 kFrameCount = 10u;

    for (gp::UInt64 frame = 0u; frame < kFrameCount; ++frame)
    {
        stepToFrame(frame);
        FourWords payload{};
        const bool hasRead = ring.tryRead(frame, payload);
        ASSERT_EQ(hasRead, frame >= kLatency) << "frame " << frame;
        if (hasRead)
        {
            const gp::UInt32 expected = 0x1000u + static_cast<gp::UInt32>(frame - kLatency);
            for (const gp::UInt32 word: payload.words)
            {
                ASSERT_EQ(word, expected) << "frame " << frame;
            }
        }

        // Each frame clears a fresh buffer to a frame-specific value and queues it for readback.
        ASSERT_TRUE(ring.enqueue(m_builder, createClearedSource(0x1000u + static_cast<gp::UInt32>(frame))).isValid());
        ASSERT_TRUE(executeGraph()) << "frame " << frame;
    }
    EXPECT_EQ(getReportedErrorCount(), 0u) << m_vulkanErrors.m_lastMessage.data();
}

}   // namespace gp::rdg::tests
