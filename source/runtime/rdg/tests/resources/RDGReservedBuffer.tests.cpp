// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "resources/RDGReservedBuffer.hpp"
#include "../support/RDGDeviceTestFixture.hpp"
#include "device/RHIGlobals.hpp"
#include "transfer/RDGCopyPasses.hpp"

namespace gp::rdg::tests
{

namespace
{

using rhi::resource::BufferUsageFlags;
using rhi::sync::ResourceAccess;

constexpr gp::UInt32 kTile = 64u * 1024u;
constexpr gp::UInt32 kWords = 64u;

/// @brief Deferred commit size read by `readDeferredSize`.
struct DeferredSize
{
    gp::UInt64 bytes{ 0u };
    gp::UInt32 callCount{ 0u };
};

/// @brief `RDGReservedCommitSizeFn` that returns `DeferredSize::bytes` and counts its calls.
gp::UInt64 readDeferredSize(void* const userData) noexcept
{
    DeferredSize* const size = static_cast<DeferredSize*>(userData);
    ++size->callCount;
    return size->bytes;
}

template <typename InDeviceTest>
class RDGReservedBufferTestBase : public InDeviceTest
{
protected:
    RDGReservedBuffer m_reserved{};
    rhi::resource::BufferRef m_raw{};
    rhi::resource::BufferRef m_source{};
    rhi::resource::BufferRef m_readback{};

    virtual void TearDown() override
    {
        // The buffers must die before the base tear-down shuts the RHI down.
        m_reserved.release();
        m_raw.reset();
        m_source.reset();
        m_readback.reset();
        InDeviceTest::TearDown();
    }

    /// @brief Creates a `sizeInBytes` reserved buffer with no page committed.
    [[nodiscard]] bool createRawReserved(const gp::UInt32 sizeInBytes) noexcept
    {
        m_raw = rhi::command::getImmediateCommandList().createBuffer(
            rhi::resource::BufferCreateDesc::create(
                "ReservedRaw", sizeInBytes, 4u, BufferUsageFlags::StructuredBuffer | BufferUsageFlags::ReservedResource
            )
                .setInitialState(ResourceAccess::CopySrc)
        );
        return m_raw.isValid();
    }

    /// @brief Creates the `kWords` pattern source (`seed + i`) and a zeroed readback buffer of the same size.
    void createCopyBuffers(const gp::UInt32 seed) noexcept
    {
        gp::UInt32 words[kWords]{};
        for (gp::UInt32 i = 0u; i < kWords; ++i)
        {
            words[i] = seed + i;
        }
        const gp::UInt32 zeros[kWords]{};
        m_source = this->createFilledBuffer("PatternSource", words, sizeof(words));
        m_readback = this->createFilledBuffer("Readback", zeros, sizeof(zeros));
        ASSERT_TRUE(m_source.isValid());
        ASSERT_TRUE(m_readback.isValid());
    }

    /// @brief Adds the round trip `source -> target[offset] -> readback` to the open graph.
    void addRoundTrip(const RDGBufferHandle target, const gp::UInt64 offset) noexcept
    {
        const RDGBufferHandle source =
            this->m_builder.importExternalBuffer("PatternSource", m_source.get(), ResourceAccess::CopySrc);
        const RDGBufferHandle readback = this->m_builder.importExternalBuffer(
            "Readback", m_readback.get(), ResourceAccess::CopySrc, ResourceAccess::CopySrc
        );
        ASSERT_TRUE(
            addCopyBufferPass(this->m_builder, source, 0u, target, offset, sizeof(gp::UInt32) * kWords).isValid()
        );
        ASSERT_TRUE(
            addCopyBufferPass(this->m_builder, target, offset, readback, 0u, sizeof(gp::UInt32) * kWords).isValid()
        );
    }

    /// @brief Expects the readback buffer to hold `seed + i`.
    void expectReadback(const gp::UInt32 seed) noexcept
    {
        rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
        const void* const mapped = cmdList.lockBuffer(
            m_readback.get(), 0u, sizeof(gp::UInt32) * kWords, rhi::resource::ResourceLockMode::ReadOnly
        );
        ASSERT_NE(mapped, nullptr);
        gp::UInt32 words[kWords]{};
        gp::memory::copyMemory(words, mapped, sizeof(words));
        cmdList.unlockBuffer(m_readback.get());
        for (gp::UInt32 i = 0u; i < kWords; ++i)
        {
            ASSERT_EQ(words[i], seed + i) << "word " << i;
        }
    }
};

using RDGReservedBufferNullTest = RDGReservedBufferTestBase<RDGNullDeviceTest>;
using RDGReservedBufferVulkanTest = RDGReservedBufferTestBase<RDGVulkanDeviceTest>;

}   // namespace

TEST_F(RDGReservedBufferNullTest, WithoutReservedSupportTheOwnerGrowsByCopy)
{
    ASSERT_FALSE(isReservedBufferSupported());   // The null RHI reports no sparse binding.
    EXPECT_FALSE(m_reserved.isInitialized());
    EXPECT_EQ(m_reserved.getCapacity(), 0u);
    ASSERT_TRUE(m_reserved.initialize("Owned", 4u, BufferUsageFlags::StructuredBuffer, 256u, 4096u));
    EXPECT_TRUE(m_reserved.isInitialized());
    EXPECT_FALSE(m_reserved.isSparse());
    EXPECT_EQ(m_reserved.getCapacity(), 256u);
    EXPECT_EQ(m_reserved.getCommittedSize(), 256u);   // Fallback buffers are fully backed.
    EXPECT_EQ(m_reserved.getMaxSize(), 4096u);

    // First frame: a growth needs no copy (nothing was written yet), and the import is a `Discard`.
    endFrame();   // Close the fixture's frame 0.
    beginFrame(1u);
    const RDGBufferHandle first = m_reserved.registerBuffer(m_builder, 300u, ResourceAccess::SRVCompute);
    ASSERT_TRUE(first.isValid());
    EXPECT_EQ(m_builder.getPassCount(), 0u);
    EXPECT_EQ(m_reserved.getCapacity(), 512u);   // Doubled.
    ASSERT_NE(m_builder.getBufferNode(first), nullptr);
    EXPECT_EQ(m_builder.getBufferNode(first)->initialAccess, ResourceAccess::Discard);
    createCopyBuffers(0u);
    ASSERT_TRUE(addCopyBufferPass(
                    m_builder,
                    m_builder.importExternalBuffer("PatternSource", m_source.get(), ResourceAccess::CopySrc),
                    0u,
                    first,
                    0u,
                    sizeof(gp::UInt32) * kWords
    )
                    .isValid());
    EXPECT_TRUE(executeGraph());
    endFrame();

    // Fits: the same buffer comes back in its rest state.
    beginFrame(2u);
    const RDGBufferHandle fits = m_reserved.registerBuffer(m_builder, 512u, ResourceAccess::SRVCompute);
    ASSERT_NE(m_builder.getBufferNode(fits), nullptr);
    EXPECT_EQ(m_builder.getBufferNode(fits)->initialAccess, ResourceAccess::SRVCompute);
    EXPECT_EQ(m_builder.getPassCount(), 0u);
    endFrame();

    // Grows past the doubling: the old contents are copied into the new buffer, capped at the maximum.
    beginFrame(3u);
    rhi::resource::Buffer* const before = m_reserved.getBuffer();
    ASSERT_TRUE(m_reserved.registerBuffer(m_builder, 2000u, ResourceAccess::SRVCompute).isValid());
    EXPECT_EQ(m_reserved.getCapacity(), 2000u);
    EXPECT_NE(m_reserved.getBuffer(), before);
    EXPECT_EQ(m_builder.getPassCount(), 1u);
    EXPECT_TRUE(executeGraph());
    endFrame();
    beginFrame(4u);
    ASSERT_TRUE(m_reserved.registerBuffer(m_builder, 1u << 20u, ResourceAccess::SRVCompute).isValid());
    EXPECT_EQ(m_reserved.getCapacity(), 4096u);
    endFrame();
    EXPECT_EQ(getReportedErrorCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data() << " | " << m_vulkanErrors.m_lastMessage.data();

    m_reserved.release();
    EXPECT_FALSE(m_reserved.isInitialized());
    beginFrame(5u);
    EXPECT_FALSE(m_reserved.registerBuffer(m_builder, 16u, ResourceAccess::SRVCompute).isValid());
    endFrame();
}

TEST_F(RDGReservedBufferNullTest, QueuedCommitsAreRecordedOnImportedReservedBuffersOnly)
{
    ASSERT_TRUE(createRawReserved(4u * kTile));
    endFrame();   // Close the fixture's frame 0.
    beginFrame(1u);
    const RDGBufferHandle imported =
        m_builder.importExternalBuffer("Reserved", m_raw.get(), ResourceAccess::Discard, ResourceAccess::CopySrc);
    m_builder.queueCommitReservedBuffer(imported, 2u * kTile);
    const RDGBufferNode* const node = m_builder.getBufferNode(imported);
    ASSERT_NE(node, nullptr);
    EXPECT_TRUE(node->hasReservedCommit);
    EXPECT_EQ(node->reservedCommitSize, 2u * kTile);
    EXPECT_EQ(node->reservedCommitFn, nullptr);

    DeferredSize deferred{ kTile, 0u };
    m_builder.queueCommitReservedBuffer(imported, &readDeferredSize, &deferred);   // The latest request wins.
    EXPECT_EQ(node->reservedCommitFn, &readDeferredSize);
    EXPECT_EQ(node->reservedCommitUserData, &deferred);
    EXPECT_EQ(deferred.callCount, 0u);   // Read at execute, not at queue time.

    {
        ScopedCheckCapture capture;
        const RDGBufferHandle transient = m_builder.createBuffer(
            "Transient",
            rhi::resource::BufferCreateDesc::create("Transient", 64u, 4u, BufferUsageFlags::StructuredBuffer)
        );
        m_builder.queueCommitReservedBuffer(transient, kTile);
        m_builder.queueCommitReservedBuffer(RDGBufferHandle::invalid(), kTile);
        m_builder.queueCommitReservedBuffer(imported, nullptr, nullptr);
        EXPECT_EQ(ScopedCheckCapture::s_hitCount, 3u);   // Transient, stale handle, null callback.
        EXPECT_FALSE(m_builder.getBufferNode(transient)->hasReservedCommit);
        EXPECT_EQ(node->reservedCommitFn, &readDeferredSize);
    }
    endFrame();
}

TEST_F(RDGReservedBufferVulkanTest, CommitsApplyEvenWhenNoPassUsesTheBuffer)
{
    if (!gp::rhi::getRHIGlobals().reservedResources.supported)
    {
        GTEST_SKIP() << "No sparse binding on this device.";
    }
    ASSERT_TRUE(createRawReserved(4u * kTile));
    createCopyBuffers(100u);

    // Frame 1 commits two pages but declares no pass on the buffer; an unrelated copy keeps the graph non-empty.
    endFrame();   // Close the fixture's frame 0.
    beginFrame(1u);
    const RDGBufferHandle commitOnly =
        m_builder.importExternalBuffer("Reserved", m_raw.get(), ResourceAccess::CopySrc, ResourceAccess::CopySrc);
    const RDGBufferHandle unrelatedSource =
        m_builder.importExternalBuffer("PatternSource", m_source.get(), ResourceAccess::CopySrc);
    const RDGBufferHandle unrelatedDest =
        m_builder.importExternalBuffer("Readback", m_readback.get(), ResourceAccess::CopySrc, ResourceAccess::CopySrc);
    ASSERT_TRUE(addCopyBufferPass(m_builder, unrelatedSource, unrelatedDest).isValid());
    DeferredSize deferred{ 2u * kTile, 0u };
    m_builder.queueCommitReservedBuffer(commitOnly, &readDeferredSize, &deferred);
    ASSERT_TRUE(executeGraph());
    endFrame();
    EXPECT_EQ(deferred.callCount, 1u);

    // Frame 2 writes and reads the second page with no new commit: the pages from frame 1 are still bound.
    beginFrame(2u);
    addRoundTrip(
        m_builder.importExternalBuffer("Reserved", m_raw.get(), ResourceAccess::CopySrc, ResourceAccess::CopySrc),
        kTile + 256u
    );
    ASSERT_TRUE(executeGraph());
    endFrame();
    expectReadback(100u);
    EXPECT_EQ(getReportedErrorCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data() << " | " << m_vulkanErrors.m_lastMessage.data();
}

TEST_F(RDGReservedBufferVulkanTest, SparseOwnerCommitsTilesAndKeepsDataAcrossGrowth)
{
    if (!isReservedBufferSupported())
    {
        GTEST_SKIP() << "No sparse binding on this device.";
    }
    ASSERT_TRUE(m_reserved.initialize("Owned", 4u, BufferUsageFlags::StructuredBuffer, 256u, 8u * kTile));
    ASSERT_TRUE(m_reserved.isSparse());
    EXPECT_EQ(m_reserved.getCapacity(), 8u * kTile);   // The whole range is reserved up front.
    EXPECT_EQ(m_reserved.getCommittedSize(), 0u);
    createCopyBuffers(7u);

    endFrame();   // Close the fixture's frame 0.
    beginFrame(1u);
    const RDGBufferHandle first = m_reserved.registerBuffer(m_builder, 100u, ResourceAccess::CopySrc);
    ASSERT_NE(m_builder.getBufferNode(first), nullptr);
    EXPECT_TRUE(m_builder.getBufferNode(first)->hasReservedCommit);
    EXPECT_EQ(m_reserved.getCommittedSize(), kTile);
    addRoundTrip(first, 0u);
    ASSERT_TRUE(executeGraph());
    endFrame();
    expectReadback(7u);

    // Growing to three pages keeps page 0: the data written in frame 1 reads back unchanged.
    m_source.reset();
    m_readback.reset();
    createCopyBuffers(0u);
    beginFrame(2u);
    const RDGBufferHandle grown = m_reserved.registerBuffer(m_builder, 3u * kTile - 8u, ResourceAccess::CopySrc);
    EXPECT_EQ(m_reserved.getCommittedSize(), 3u * kTile);
    const RDGBufferHandle readback =
        m_builder.importExternalBuffer("Readback", m_readback.get(), ResourceAccess::CopySrc, ResourceAccess::CopySrc);
    ASSERT_TRUE(addCopyBufferPass(m_builder, grown, 0u, readback, 0u, sizeof(gp::UInt32) * kWords).isValid());
    ASSERT_TRUE(executeGraph());
    endFrame();
    expectReadback(7u);

    // Shrinks only once use halves; a small dip keeps the pages.
    beginFrame(3u);
    const RDGBufferHandle dip = m_reserved.registerBuffer(m_builder, 2u * kTile, ResourceAccess::CopySrc);
    EXPECT_FALSE(m_builder.getBufferNode(dip)->hasReservedCommit);
    EXPECT_EQ(m_reserved.getCommittedSize(), 3u * kTile);
    endFrame();

    // Halved: pages 1-2 are released and page 0 stays usable.
    beginFrame(4u);
    const RDGBufferHandle shrunk = m_reserved.registerBuffer(m_builder, kTile, ResourceAccess::CopySrc);
    EXPECT_EQ(m_reserved.getCommittedSize(), kTile);
    addRoundTrip(shrunk, 0u);
    ASSERT_TRUE(executeGraph());
    endFrame();
    expectReadback(0u);

    // An idle frame keeps the last tile: dropping it would drain the queue again on the next use.
    beginFrame(5u);
    const RDGBufferHandle idle = m_reserved.registerBuffer(m_builder, 0u, ResourceAccess::CopySrc);
    EXPECT_FALSE(m_builder.getBufferNode(idle)->hasReservedCommit);
    EXPECT_EQ(m_reserved.getCommittedSize(), kTile);
    endFrame();
    EXPECT_EQ(getReportedErrorCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data() << " | " << m_vulkanErrors.m_lastMessage.data();
}

TEST_F(RDGReservedBufferVulkanTest, FallbackGrowthCopiesTheOldContents)
{
    ScopedConsoleVariable fallback("r.RDG.ReservedBuffers", "0");
    ASSERT_TRUE(fallback.isValid());
    ASSERT_TRUE(
        m_reserved.initialize("Owned", 4u, BufferUsageFlags::StructuredBuffer, sizeof(gp::UInt32) * kWords, 4u * kTile)
    );
    ASSERT_FALSE(m_reserved.isSparse());
    createCopyBuffers(40u);

    endFrame();   // Close the fixture's frame 0.
    beginFrame(1u);
    addRoundTrip(m_reserved.registerBuffer(m_builder, sizeof(gp::UInt32) * kWords, ResourceAccess::CopySrc), 0u);
    ASSERT_TRUE(executeGraph());
    endFrame();
    expectReadback(40u);

    m_source.reset();
    m_readback.reset();
    createCopyBuffers(0u);
    beginFrame(2u);
    const RDGBufferHandle grown = m_reserved.registerBuffer(m_builder, kTile, ResourceAccess::CopySrc);
    EXPECT_EQ(m_reserved.getCapacity(), kTile);
    const RDGBufferHandle readback =
        m_builder.importExternalBuffer("Readback", m_readback.get(), ResourceAccess::CopySrc, ResourceAccess::CopySrc);
    ASSERT_TRUE(addCopyBufferPass(m_builder, grown, 0u, readback, 0u, sizeof(gp::UInt32) * kWords).isValid());
    ASSERT_TRUE(executeGraph());
    endFrame();
    expectReadback(40u);
    EXPECT_EQ(getReportedErrorCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data() << " | " << m_vulkanErrors.m_lastMessage.data();
}

}   // namespace gp::rdg::tests
