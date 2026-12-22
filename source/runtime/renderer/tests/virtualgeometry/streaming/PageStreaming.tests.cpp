// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "../../support/RendererTestRHI.hpp"
#include "device/RHIGlobals.hpp"      // IWYU pragma: keep
#include "geometry/ClusterPage.hpp"   // IWYU pragma: keep
#include "memory/Memory.hpp"
#include "resources/GpuUploader.hpp"
#include "virtualgeometry/streaming/GeometryPagePool.hpp"
#include "virtualgeometry/streaming/PageStreamingManager.hpp"
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

/// @brief Builds a deterministic dummy binary page payload (`byteSize <= slotBytes`).
[[nodiscard]] gp::Vector<UInt8> makeDummyPageBytes(const UInt32 pageIndex, const UInt32 byteSize)
{
    gp::Vector<UInt8> bytes;
    bytes.resize(byteSize);
    gp::memory::setMemory(bytes.data(), static_cast<int>(0x10u + (pageIndex & 0x3Fu)), byteSize);
    return bytes;
}

/// @brief Cooked dependency tables of a 4-page mesh: page 0 root, page 1 child of 0, page 2 child of 1, page 3 child
///        of 0.
struct ChainDependencies
{
    rendercore::ClusterPageDependencyRange ranges[4]{
        rendercore::ClusterPageDependencyRange{ 0u, 0u, 0u },
        rendercore::ClusterPageDependencyRange{ 0u, 1u, 0u },
        rendercore::ClusterPageDependencyRange{ 1u, 1u, 0u },
        rendercore::ClusterPageDependencyRange{ 2u, 1u, 0u },
    };
    UInt32 pages[3]{ 0u, 1u, 0u };

    [[nodiscard]] PageDependencyDesc makeDesc() const
    {
        PageDependencyDesc desc{};
        desc.ranges = gp::ConstVectorView<rendercore::ClusterPageDependencyRange>(ranges, 4u);
        desc.pages = gp::ConstVectorView<UInt32>(pages, 3u);
        return desc;
    }
};

/// @brief Runs `update(true)` until `virtualPageId` is resident or `maxFrames` frames have passed.
/// @return True if the page became resident.
[[nodiscard]] bool pumpUntilResident(
    PageStreamingManager& streaming, const GeometryPagePool& pool, const UInt32 virtualPageId, const UInt32 maxFrames
)
{
    for (UInt32 frame = 0u; frame < maxFrames && !pool.isPageResident(virtualPageId); ++frame)
    {
        streaming.update(true);
    }
    return pool.isPageResident(virtualPageId);
}

/// @brief Fetch harness that fails the first `failuresBeforeSuccess` fetches, then delivers bytes synchronously.
struct FlakyFetchHarness
{
    PageStreamingManager* manager{ nullptr };
    UInt32 failuresBeforeSuccess{ 0u };
    UInt32 fetchCount{ 0u };

    static void fetch(const UInt32 vpId, const PageKey key, const UInt32 /*priority*/, void* const userData) noexcept
    {
        FlakyFetchHarness* const self = static_cast<FlakyFetchHarness*>(userData);
        ++self->fetchCount;
        if (self->fetchCount <= self->failuresBeforeSuccess)
        {
            self->manager->onFetchFailed(vpId);
            return;
        }
        self->manager->submitDecodedPage(vpId, makeDummyPageBytes(key.localPageIndex, 1024u));
    }
};

}   // namespace

TEST(PageStreamingTest, FeedbackSlotLayoutIsHeaderThenEntriesThenOneMaskBitPerVirtualPage)
{
    static_assert(rendercore::getPageFeedbackDedupMaskWordCount(0u) == 0u);
    static_assert(rendercore::getPageFeedbackDedupMaskWordCount(1u) == 1u);
    static_assert(rendercore::getPageFeedbackDedupMaskWordCount(32u) == 1u);
    static_assert(rendercore::getPageFeedbackDedupMaskWordCount(33u) == 2u);
    static_assert(rendercore::getPageFeedbackDedupMaskByteOffset(0u) == 16u);
    static_assert(rendercore::getPageFeedbackDedupMaskByteOffset(10u) == 16u + 10u * 8u);
    static_assert(rendercore::getPageFeedbackSlotBytes(10u, 0u) == 16u + 10u * 8u);
    static_assert(rendercore::getPageFeedbackSlotBytes(10u, 3u) == 16u + 10u * 8u + 3u * 4u);

    // The shader hard-codes the same offsets (`PageRequests.hlsli`).
    EXPECT_EQ(offsetof(rendercore::PageFeedbackHeader, requestCount), 0u);
    EXPECT_EQ(offsetof(rendercore::PageFeedbackHeader, capacity), 4u);
    EXPECT_EQ(offsetof(rendercore::PageFeedbackHeader, droppedCount), 8u);
    EXPECT_EQ(offsetof(rendercore::PageFeedbackHeader, dedupMaskWordCount), 12u);
}

TEST(PageStreamingTest, DeferredFeedbackRingAvoidsStallAndDeduplicatesRequests)
{
    ValidationRHIScope rhiScope{};
    ASSERT_TRUE(rhiScope.initialize(rhi::kNullRHIModuleName));

    PagePoolDesc poolDesc{};
    poolDesc.pageSlotBytes = 64u * 1024u;
    poolDesc.maxPhysicalPages = 8u;
    poolDesc.maxVirtualPages = 32u;
    GeometryPagePool pagePool(poolDesc);
    ASSERT_TRUE(pagePool.isValid());

    GpuUploader uploader{};

    UInt32 fetchCalls = 0u;
    const auto countFetch =
        [](const UInt32 /*vpId*/, const PageKey /*key*/, const UInt32 /*prio*/, void* const ud) noexcept
    {
        ++(*static_cast<UInt32*>(ud));
    };

    PageStreamingManagerDesc desc{};
    desc.pagePool = &pagePool;
    desc.uploader = &uploader;
    desc.maxRequestsPerFrame = 16u;
    desc.maxConcurrentFetches = 2u;
    desc.fetchCallback = countFetch;
    desc.fetchUserData = &fetchCalls;

    PageStreamingManager streaming(desc);
    ASSERT_TRUE(streaming.isValid());

    VirtualPageRange range{};
    ASSERT_TRUE(streaming.registerMesh(42u, 6u, range));
    const UInt32 base = range.baseVirtualPageId;

    // Submit 5 entries with duplicates on frame 0 (deferred mode: readback happens after `kMaxFramesInFlight` frames).
    const rendercore::PageFeedbackEntry dupEntries[5]{
        rendercore::PageFeedbackEntry{ base + 1u, 100u },
        rendercore::PageFeedbackEntry{ base + 1u, 100u },
        rendercore::PageFeedbackEntry{ base + 2u, 200u },
        rendercore::PageFeedbackEntry{ base + 3u,  50u },
        rendercore::PageFeedbackEntry{ base + 2u, 200u },
    };
    ASSERT_TRUE(streaming.submitFeedbackEntries(gp::ConstVectorView<rendercore::PageFeedbackEntry>(dupEntries, 5u)));

    // Frames 0 .. kMaxFramesInFlight - 1 must NOT stall/readback slot 0 yet.
    for (UInt32 f = 0u; f < rdg::kMaxFramesInFlight; ++f)
    {
        streaming.update(false);
        EXPECT_EQ(fetchCalls, 0u);
    }

    // Frame `kMaxFramesInFlight` reads back slot 0 asynchronously, deduplicating to 3 unique pages and capping at
    // `maxConcurrentFetches = 2`.
    streaming.update(false);
    EXPECT_EQ(fetchCalls, 2u);
    EXPECT_EQ(streaming.getStats().pendingFetchCount, 2u);

    // The latency holds once the ring has wrapped: a slot is never read while its frame may still be on the GPU.
    const UInt64 requestsBefore = streaming.getStats().totalFeedbackRequests;
    ASSERT_TRUE(streaming.submitFeedbackEntries(gp::ConstVectorView<rendercore::PageFeedbackEntry>(dupEntries, 1u)));
    for (UInt32 f = 0u; f < rdg::kMaxFramesInFlight; ++f)
    {
        streaming.update(false);
        EXPECT_EQ(streaming.getStats().totalFeedbackRequests, requestsBefore) << "frame " << f;
    }
    streaming.update(false);
    EXPECT_EQ(streaming.getStats().totalFeedbackRequests, requestsBefore + 1u);

    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

TEST(PageStreamingTest, FetchFailureRetriesAndThePageStreams)
{
    ValidationRHIScope rhiScope{};
    ASSERT_TRUE(rhiScope.initialize(rhi::kNullRHIModuleName));

    PagePoolDesc poolDesc{};
    poolDesc.pageSlotBytes = kMinPagePoolSlotBytes;
    poolDesc.maxPhysicalPages = 4u;
    poolDesc.maxVirtualPages = 16u;
    GeometryPagePool pagePool(poolDesc);
    ASSERT_TRUE(pagePool.isValid());
    GpuUploader uploader{};

    FlakyFetchHarness harness{};
    harness.failuresBeforeSuccess = 1u;
    PageStreamingManagerDesc desc{};
    desc.pagePool = &pagePool;
    desc.uploader = &uploader;
    desc.maxRequestsPerFrame = 8u;
    desc.fetchCallback = &FlakyFetchHarness::fetch;
    desc.fetchUserData = &harness;
    PageStreamingManager streaming(desc);
    ASSERT_TRUE(streaming.isValid());
    harness.manager = &streaming;

    VirtualPageRange range{};
    ASSERT_TRUE(streaming.registerMesh(1u, 2u, range));
    const UInt32 target = range.baseVirtualPageId + 1u;

    // The GPU keeps asking for the page every frame; the retry must wait for its backoff, then succeed.
    const rendercore::PageFeedbackEntry request{ target, 10u };
    bool isResident = false;
    for (UInt32 frame = 0u; frame < 32u && !isResident; ++frame)
    {
        ASSERT_TRUE(streaming.submitFeedbackEntries(gp::ConstVectorView<rendercore::PageFeedbackEntry>(&request, 1u)));
        streaming.update(true);
        isResident = pagePool.isPageResident(target);
    }

    EXPECT_TRUE(isResident);
    EXPECT_EQ(harness.fetchCount, 2u);
    const PageStreamingStats stats = streaming.getStats();
    EXPECT_EQ(stats.totalFetchFailures, 1u);
    EXPECT_EQ(stats.pendingFetchCount, 0u);
    EXPECT_EQ(stats.abandonedPageCount, 0u);

    streaming.unregisterMesh(range);
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

TEST(PageStreamingTest, FetchGivesUpAfterMaxAttempts)
{
    ValidationRHIScope rhiScope{};
    ASSERT_TRUE(rhiScope.initialize(rhi::kNullRHIModuleName));

    PagePoolDesc poolDesc{};
    poolDesc.pageSlotBytes = kMinPagePoolSlotBytes;
    poolDesc.maxPhysicalPages = 4u;
    poolDesc.maxVirtualPages = 16u;
    GeometryPagePool pagePool(poolDesc);
    ASSERT_TRUE(pagePool.isValid());
    GpuUploader uploader{};

    FlakyFetchHarness harness{};
    harness.failuresBeforeSuccess = 0xFFFFFFFFu;
    PageStreamingManagerDesc desc{};
    desc.pagePool = &pagePool;
    desc.uploader = &uploader;
    desc.maxRequestsPerFrame = 8u;
    desc.fetchCallback = &FlakyFetchHarness::fetch;
    desc.fetchUserData = &harness;
    PageStreamingManager streaming(desc);
    ASSERT_TRUE(streaming.isValid());
    harness.manager = &streaming;

    VirtualPageRange range{};
    ASSERT_TRUE(streaming.registerMesh(1u, 2u, range));
    const rendercore::PageFeedbackEntry request{ range.baseVirtualPageId + 1u, 10u };

    // 2 + 4 + 8 + 16 frames of backoff fit well inside 128 frames.
    for (UInt32 frame = 0u; frame < 128u; ++frame)
    {
        ASSERT_TRUE(streaming.submitFeedbackEntries(gp::ConstVectorView<rendercore::PageFeedbackEntry>(&request, 1u)));
        streaming.update(true);
    }

    EXPECT_EQ(harness.fetchCount, kPageFetchMaxAttempts);
    const PageStreamingStats stats = streaming.getStats();
    EXPECT_EQ(stats.totalFetchFailures, static_cast<UInt64>(kPageFetchMaxAttempts));
    EXPECT_EQ(stats.abandonedPageCount, 1u);
    EXPECT_EQ(stats.pendingFetchCount, 0u);
    EXPECT_FALSE(pagePool.isPageResident(request.virtualPageId));

    streaming.unregisterMesh(range);
}

TEST(PageStreamingTest, InstallOrderIsParentBeforeChild)
{
    ValidationRHIScope rhiScope{};
    ASSERT_TRUE(rhiScope.initialize(rhi::kNullRHIModuleName));

    PagePoolDesc poolDesc{};
    poolDesc.pageSlotBytes = kMinPagePoolSlotBytes;
    poolDesc.maxPhysicalPages = 8u;
    poolDesc.maxVirtualPages = 16u;
    GeometryPagePool pagePool(poolDesc);
    ASSERT_TRUE(pagePool.isValid());
    GpuUploader uploader{};

    PageStreamingManagerDesc desc{};
    desc.pagePool = &pagePool;
    desc.uploader = &uploader;
    PageStreamingManager streaming(desc);
    ASSERT_TRUE(streaming.isValid());

    const ChainDependencies chain{};
    VirtualPageRange range{};
    ASSERT_TRUE(streaming.registerMesh(1u, 4u, range, chain.makeDesc()));
    const UInt32 base = range.baseVirtualPageId;
    const gp::Vector<UInt8> rootBytes = makeDummyPageBytes(0u, 1024u);
    ASSERT_TRUE(streaming.installRootPage(base, gp::ConstVectorView<UInt8>(rootBytes.data(), rootBytes.size())));

    // The grandchild arrives first: it must wait, untouched, while its parent is missing.
    streaming.submitDecodedPage(base + 2u, makeDummyPageBytes(2u, 1024u));
    for (UInt32 frame = 0u; frame < rdg::kMaxFramesInFlight + 2u; ++frame)
    {
        streaming.update(true);
    }
    EXPECT_FALSE(pagePool.isPageResident(base + 2u));
    EXPECT_EQ(pagePool.getResidencyEntry(base + 2u).flags, rendercore::PageResidencyFlags::None);
    EXPECT_EQ(streaming.getStats().waitingInstallCount, 1u);

    streaming.submitDecodedPage(base + 1u, makeDummyPageBytes(1u, 1024u));
    for (UInt32 frame = 0u; frame < 4u * rdg::kMaxFramesInFlight + 4u; ++frame)
    {
        streaming.update(true);
        if (pagePool.isPageResident(base + 2u))
        {
            EXPECT_TRUE(pagePool.isPageResident(base + 1u)) << "child resident before its parent";
        }
    }
    EXPECT_TRUE(pagePool.isPageResident(base + 1u));
    EXPECT_TRUE(pagePool.isPageResident(base + 2u));
    EXPECT_EQ(streaming.getStats().waitingInstallCount, 0u);
    EXPECT_EQ(pagePool.getResidentDependentCount(base + 1u), 1u);

    streaming.unregisterMesh(range);
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

TEST(PageStreamingTest, EvictionNeverRemovesPageWithResidentDependents)
{
    ValidationRHIScope rhiScope{};
    ASSERT_TRUE(rhiScope.initialize(rhi::kNullRHIModuleName));

    // Root + 2 streaming slots.
    PagePoolDesc poolDesc{};
    poolDesc.pageSlotBytes = kMinPagePoolSlotBytes;
    poolDesc.maxPhysicalPages = 3u;
    poolDesc.maxVirtualPages = 16u;
    GeometryPagePool pagePool(poolDesc);
    ASSERT_TRUE(pagePool.isValid());
    GpuUploader uploader{};

    PageStreamingManagerDesc desc{};
    desc.pagePool = &pagePool;
    desc.uploader = &uploader;
    PageStreamingManager streaming(desc);
    ASSERT_TRUE(streaming.isValid());

    const ChainDependencies chain{};
    VirtualPageRange range{};
    ASSERT_TRUE(streaming.registerMesh(1u, 4u, range, chain.makeDesc()));
    const UInt32 base = range.baseVirtualPageId;
    const gp::Vector<UInt8> rootBytes = makeDummyPageBytes(0u, 1024u);
    ASSERT_TRUE(streaming.installRootPage(base, gp::ConstVectorView<UInt8>(rootBytes.data(), rootBytes.size())));

    constexpr UInt32 kMaxFrames = 4u * rdg::kMaxFramesInFlight + 4u;
    streaming.submitDecodedPage(base + 1u, makeDummyPageBytes(1u, 1024u));
    ASSERT_TRUE(pumpUntilResident(streaming, pagePool, base + 1u, kMaxFrames));
    streaming.submitDecodedPage(base + 2u, makeDummyPageBytes(2u, 1024u));
    ASSERT_TRUE(pumpUntilResident(streaming, pagePool, base + 2u, kMaxFrames));

    // Pool is full and page 1 is the least recently used page, but page 2 depends on it.
    EXPECT_EQ(pagePool.getResidentDependentCount(base + 1u), 1u);
    streaming.submitDecodedPage(base + 3u, makeDummyPageBytes(3u, 1024u));
    ASSERT_TRUE(pumpUntilResident(streaming, pagePool, base + 3u, kMaxFrames));

    EXPECT_TRUE(pagePool.isPageResident(base + 1u));
    EXPECT_FALSE(pagePool.isPageResident(base + 2u));
    EXPECT_EQ(pagePool.getStats().evictionCount, 1u);
    // The evicted child released its pin on the parent.
    EXPECT_EQ(pagePool.getResidentDependentCount(base + 1u), 0u);

    streaming.unregisterMesh(range);
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

TEST(PageStreamingTest, LiveVulkanTransferQueueUploadAndResidencyPatch)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }

    PagePoolDesc poolDesc{};
    poolDesc.pageSlotBytes = 64u * 1024u;
    poolDesc.maxPhysicalPages = 4u;
    poolDesc.maxVirtualPages = 16u;
    GeometryPagePool pagePool(poolDesc);
    ASSERT_TRUE(pagePool.isValid());

    GpuUploaderDesc uploaderDesc{};
    uploaderDesc.stagingCapacityPerFrameBytes = 256u * 1024u;
    uploaderDesc.budgetBytesOverride = 128u * 1024u;
    GpuUploader uploader(uploaderDesc);

    PageStreamingManagerDesc desc{};
    desc.pagePool = &pagePool;
    desc.uploader = &uploader;
    desc.maxRequestsPerFrame = 16u;
    desc.maxConcurrentFetches = 4u;

    PageStreamingManager streaming(desc);
    ASSERT_TRUE(streaming.isValid());

    VirtualPageRange range{};
    ASSERT_TRUE(streaming.registerMesh(99u, 3u, range));
    const UInt32 base = range.baseVirtualPageId;

    const gp::Vector<UInt8> rootBytes = makeDummyPageBytes(0u, 4096u);
    ASSERT_TRUE(streaming.installRootPage(base + 0u, gp::ConstVectorView<UInt8>(rootBytes.data(), rootBytes.size())));
    EXPECT_TRUE(pagePool.isPageResident(base + 0u));
    EXPECT_FALSE(pagePool.isPageResident(base + 1u));

    // Submit decoded child page 1 -> frame 0 marks it `PendingUpload`, retires after `kMaxFramesInFlight` frames.
    streaming.submitDecodedPage(base + 1u, makeDummyPageBytes(1u, 8192u));
    streaming.update(true);
    EXPECT_FALSE(pagePool.isPageResident(base + 1u));
    EXPECT_NE(
        pagePool.getResidencyEntry(base + 1u).flags & rendercore::PageResidencyFlags::PendingUpload,
        rendercore::PageResidencyFlags::None
    );

    for (UInt32 f = 0u; f < rdg::kMaxFramesInFlight; ++f)
    {
        streaming.update(true);
    }
    EXPECT_TRUE(pagePool.isPageResident(base + 1u));
    EXPECT_EQ(pagePool.getResidencyEntry(base + 1u).byteSize, 8192u);
    EXPECT_EQ(streaming.getStats().totalPagesStreamed, 1u);

    rhi::command::getImmediateCommandList().blockUntilGPUIdle(true);
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

TEST(PageStreamingTest, BatchFetchCallbackDeliversFrameRequestsTogether)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(rhi::kNullRHIModuleName))
    {
        GTEST_SKIP() << "Null RHI unavailable on this host.";
    }

    PagePoolDesc poolDesc{};
    poolDesc.pageSlotBytes = 4096u;
    poolDesc.maxPhysicalPages = 8u;
    poolDesc.maxVirtualPages = 16u;
    GeometryPagePool pagePool(poolDesc);
    ASSERT_TRUE(pagePool.isValid());

    GpuUploaderDesc uploaderDesc{};
    uploaderDesc.stagingCapacityPerFrameBytes = 64u * 1024u;
    uploaderDesc.budgetBytesOverride = 32u * 1024u;
    GpuUploader uploader(uploaderDesc);

    struct BatchRecorder
    {
        UInt32 batchCalls{ 0u };
        gp::Vector<PageFetchRequest> lastBatch{};
    };

    BatchRecorder recorder{};

    PageStreamingManagerDesc desc{};
    desc.pagePool = &pagePool;
    desc.uploader = &uploader;
    desc.maxRequestsPerFrame = 16u;
    desc.maxConcurrentFetches = 8u;
    desc.fetchBatchCallback = [](const gp::ConstVectorView<PageFetchRequest> requests,
                                 void* const userData) noexcept -> void
    {
        BatchRecorder* const self = static_cast<BatchRecorder*>(userData);
        ++self->batchCalls;
        self->lastBatch.assign(requests.data(), requests.size());
    };
    desc.fetchUserData = &recorder;

    PageStreamingManager streaming(desc);
    ASSERT_TRUE(streaming.isValid());

    VirtualPageRange range{};
    ASSERT_TRUE(streaming.registerMesh(42u, 4u, range));
    const UInt32 base = range.baseVirtualPageId;
    const gp::Vector<UInt8> rootBytes = makeDummyPageBytes(0u, 1024u);
    ASSERT_TRUE(streaming.installRootPage(base + 0u, gp::ConstVectorView<UInt8>(rootBytes.data(), rootBytes.size())));

    const rendercore::PageFeedbackEntry requests[3]{
        rendercore::PageFeedbackEntry{ base + 1u, 100u },
        rendercore::PageFeedbackEntry{ base + 2u, 300u },
        rendercore::PageFeedbackEntry{ base + 3u, 200u },
    };
    ASSERT_TRUE(streaming.submitFeedbackEntries(gp::ConstVectorView<rendercore::PageFeedbackEntry>(requests, 3u)));
    streaming.update(true);

    EXPECT_EQ(recorder.batchCalls, 1u);
    ASSERT_EQ(recorder.lastBatch.size(), 3u);
    // Ordered by descending priority: page 2 (300), page 3 (200), page 1 (100).
    EXPECT_EQ(recorder.lastBatch[0u].virtualPageId, base + 2u);
    EXPECT_EQ(recorder.lastBatch[1u].virtualPageId, base + 3u);
    EXPECT_EQ(recorder.lastBatch[2u].virtualPageId, base + 1u);
}

}   // namespace gp::renderer::tests
