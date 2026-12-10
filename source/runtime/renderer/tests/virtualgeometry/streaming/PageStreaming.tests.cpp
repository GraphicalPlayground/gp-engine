// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "../../support/RendererTestRHI.hpp"
#include "device/RHIGlobals.hpp"   // IWYU pragma: keep
#include "geometry/ClusterDag.hpp"
#include "geometry/ClusterPage.hpp"
#include "memory/Memory.hpp"
#include "memory/pointers/UniquePtr.hpp"
#include "platforms/base/system/ScopedThread.hpp"
#include "resources/GpuUploader.hpp"
#include "threading/atomics/Atomic.hpp"
#include "virtualgeometry/ClusterDagTraversal.hpp"
#include "virtualgeometry/streaming/GeometryPagePool.hpp"
#include "virtualgeometry/streaming/PageStreamingManager.hpp"
#include <chrono>   // IWYU pragma: keep
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

/// @brief Builds a synthetic 3-level Cluster DAG + page fixup table (1 root + 4 LOD-1 + 16 LOD-0 = 21 clusters across
///        11 pages: Page 0 = root, Pages 1..2 = LOD-1, Pages 3..10 = LOD-0 leaves).
struct SyntheticPagedDag
{
    gp::Vector<rendercore::ClusterGroup> groups{};
    gp::Vector<UInt32> clusterSourceGroups{};
    gp::Vector<rendercore::ClusterPageFixupEntry> fixups{};
    UInt32 pageCount{ 11u };
    UInt32 rootClusterIndex{ 20u };
};

[[nodiscard]] SyntheticPagedDag makeSyntheticPagedDag()
{
    SyntheticPagedDag d{};
    // Clusters 0..15: 16 LOD-0 leaf clusters arranged in 4 groups (groups 0..3, 4 clusters each).
    // Clusters 16..19: 4 LOD-1 clusters in 1 group (group 4, each cluster's sourceGroup = g in 0..3).
    // Cluster 20: 1 LOD-2 root cluster in 1 group (group 5, sourceGroup = 4).
    d.groups.resize(6u);
    d.clusterSourceGroups.resize(21u);
    d.fixups.resize(21u);

    const math::Vector3<Float32> center{ 0.0f, 0.0f, 0.0f };

    // Groups 0..3 (LOD 0 leaves, 4 clusters each -> 16 leaves, mapped 2 clusters/page across Pages 3..10).
    for (UInt32 g = 0u; g < 4u; ++g)
    {
        rendercore::ClusterGroup& grp = d.groups[g];
        grp.boundsCenter = center;
        grp.boundsRadius = 1.0f;
        grp.parentBoundsCenter = center;
        grp.parentBoundsRadius = 1.2f;
        grp.clusterError = 0.0f;
        grp.parentError = 0.05f;
        grp.firstCluster = g * 4u;
        grp.clusterCount = 4u;
        grp.lodLevel = 0u;

        const UInt32 parentPage = 1u + (g / 2u);
        for (UInt32 i = 0u; i < 4u; ++i)
        {
            const UInt32 c = g * 4u + i;
            d.clusterSourceGroups[c] = kClusterDagLeafSourceGroup;
            d.fixups[c].pageIndex = 3u + (c / 2u);
            d.fixups[c].localClusterIndex = c % 2u;
            d.fixups[c].groupIndex = g;
            d.fixups[c].parentPageIndex = parentPage;
        }
    }

    // Group 4 (LOD 1, 4 clusters -> Pages 1..2, 2 clusters/page).
    {
        rendercore::ClusterGroup& grp = d.groups[4u];
        grp.boundsCenter = center;
        grp.boundsRadius = 1.2f;
        grp.parentBoundsCenter = center;
        grp.parentBoundsRadius = 1.5f;
        grp.clusterError = 0.05f;
        grp.parentError = 0.25f;
        grp.firstCluster = 16u;
        grp.clusterCount = 4u;
        grp.lodLevel = 1u;

        for (UInt32 i = 0u; i < 4u; ++i)
        {
            const UInt32 c = 16u + i;
            d.clusterSourceGroups[c] = i;   // Produced by leaf group `i`.
            d.fixups[c].pageIndex = 1u + (i / 2u);
            d.fixups[c].localClusterIndex = i % 2u;
            d.fixups[c].groupIndex = 4u;
            d.fixups[c].parentPageIndex = 0u;
        }
    }

    // Group 5 (LOD 2 root, 1 cluster -> Page 0, always resident).
    {
        rendercore::ClusterGroup& grp = d.groups[5u];
        grp.boundsCenter = center;
        grp.boundsRadius = 1.5f;
        grp.parentBoundsCenter = center;
        grp.parentBoundsRadius = 1.5f;
        grp.clusterError = 0.25f;
        grp.parentError = rendercore::kClusterDagInfiniteError;
        grp.firstCluster = 20u;
        grp.clusterCount = 1u;
        grp.lodLevel = 2u;

        d.clusterSourceGroups[20u] = 4u;
        d.fixups[20u].pageIndex = 0u;
        d.fixups[20u].localClusterIndex = 0u;
        d.fixups[20u].groupIndex = 5u;
        d.fixups[20u].parentPageIndex = rendercore::kClusterPageInvalidIndex;
    }

    return d;
}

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

TEST(PageStreamingTest, HighPolyMultiPageTinyBudgetStreamsWithParentFallbackAndZeroHitches)
{
    ValidationRHIScope rhiScope{};
    ASSERT_TRUE(rhiScope.initialize(rhi::kNullRHIModuleName));

    // Tiny 5-slot page pool (1 pinned root + 4 streaming slots) for an 11-page mesh!
    PagePoolDesc poolDesc{};
    poolDesc.pageSlotBytes = 64u * 1024u;
    poolDesc.maxPhysicalPages = 5u;
    poolDesc.maxVirtualPages = 64u;
    GeometryPagePool pagePool(poolDesc);
    ASSERT_TRUE(pagePool.isValid());

    // Budgeted uploader: 128 KiB/frame (2 pages max/frame) -> prevents frame hitches.
    GpuUploaderDesc uploaderDesc{};
    uploaderDesc.stagingCapacityPerFrameBytes = 256u * 1024u;
    uploaderDesc.budgetBytesOverride = 128u * 1024u;
    GpuUploader uploader(uploaderDesc);

    struct AsyncFetchHarness
    {
        PageStreamingManager* manager{ nullptr };
        gp::thread::Atomic<UInt32> fetchCount{ 0u };
        gp::Vector<gp::UniquePtr<gp::platform::ScopedThread>> workers{};
    };

    AsyncFetchHarness harness{};

    const auto fetchFn = [](const UInt32 vpId, const PageKey key, const UInt32 /*priority*/, void* const ud) noexcept
    {
        auto* const h = static_cast<AsyncFetchHarness*>(ud);
        h->fetchCount.fetchAdd(1u, gp::MemoryOrder::Relaxed);
        // Spawn a quick async worker simulating ranged AssetIOThread read + JobSystem zstd decode.
        h->workers.pushBack(
            gp::makeUnique<gp::platform::ScopedThread>([h, vpId, key]()
        {
            gp::Vector<UInt8> decoded = makeDummyPageBytes(key.localPageIndex, 16u * 1024u);
            h->manager->submitDecodedPage(vpId, std::move(decoded));
        })
        );
    };

    PageStreamingManagerDesc streamDesc{};
    streamDesc.pagePool = &pagePool;
    streamDesc.uploader = &uploader;
    streamDesc.maxRequestsPerFrame = 64u;
    streamDesc.maxConcurrentFetches = 4u;
    streamDesc.fetchCallback = fetchFn;
    streamDesc.fetchUserData = &harness;

    PageStreamingManager streaming(streamDesc);
    ASSERT_TRUE(streaming.isValid());
    harness.manager = &streaming;

    const SyntheticPagedDag dag = makeSyntheticPagedDag();
    VirtualPageRange range{};
    ASSERT_TRUE(streaming.registerMesh(1u, dag.pageCount, range));
    const UInt32 baseVp = range.baseVirtualPageId;

    // Install and pin Root Page 0 so frame 0 renders immediately via parent fallback.
    const gp::Vector<UInt8> rootBytes = makeDummyPageBytes(0u, 8u * 1024u);
    ASSERT_TRUE(streaming.installRootPage(baseVp + 0u, gp::ConstVectorView<UInt8>(rootBytes.data(), rootBytes.size())));
    ASSERT_TRUE(pagePool.isPageResident(baseVp + 0u));

    // Close camera: desired cut is all 16 LOD-0 leaf clusters (Pages 3..10).
    const math::Vector3<Float32> closeCam{ 0.0f, 0.0f, 3.0f };
    constexpr Float32 kProjScale = 600.0f;
    constexpr Float32 kPixelThreshold = 1.0f;

    // Frame 0: only Root Page 0 is resident -> graceful fallback MUST emit root cluster 20 and request child pages!
    gp::Vector<UInt32> residentClusters{};
    gp::Vector<PageFeedbackEntry> missingPages{};
    streaming.evaluateResidentLodCut(
        gp::ConstVectorView<rendercore::ClusterGroup>(dag.groups.data(), dag.groups.size()),
        gp::ConstVectorView<UInt32>(dag.clusterSourceGroups.data(), dag.clusterSourceGroups.size()),
        gp::ConstVectorView<rendercore::ClusterPageFixupEntry>(dag.fixups.data(), dag.fixups.size()),
        baseVp,
        closeCam,
        kProjScale,
        kPixelThreshold,
        residentClusters,
        missingPages
    );
    ASSERT_EQ(residentClusters.size(), 1u);
    EXPECT_EQ(residentClusters[0u], dag.rootClusterIndex);
    EXPECT_GT(missingPages.size(), 0u);

    // Run 18 frames: feedback -> async worker decode -> budgeted GpuUploader -> residency patch -> finer LOD cut!
    bool sawLeafClustersResident = false;
    for (UInt32 frame = 0u; frame < 18u; ++frame)
    {
        ASSERT_TRUE(streaming.submitFeedbackEntries(
            gp::ConstVectorView<PageFeedbackEntry>(missingPages.data(), missingPages.size())
        ));
        streaming.update(true);

        // Join any spawned worker threads so decoded pages arrive deterministically on subsequent frames.
        for (gp::UniquePtr<gp::platform::ScopedThread>& t: harness.workers)
        {
            if (t->isJoinable())
            {
                t->join();
            }
        }
        harness.workers.clear();

        streaming.evaluateResidentLodCut(
            gp::ConstVectorView<rendercore::ClusterGroup>(dag.groups.data(), dag.groups.size()),
            gp::ConstVectorView<UInt32>(dag.clusterSourceGroups.data(), dag.clusterSourceGroups.size()),
            gp::ConstVectorView<rendercore::ClusterPageFixupEntry>(dag.fixups.data(), dag.fixups.size()),
            baseVp,
            closeCam,
            kProjScale,
            kPixelThreshold,
            residentClusters,
            missingPages
        );

        // Every single frame must produce a valid non-empty resident cut with 100% resident pages and pinned root!
        EXPECT_FALSE(residentClusters.isEmpty());
        EXPECT_TRUE(pagePool.isPageResident(baseVp + 0u));
        for (USize i = 0u; i < residentClusters.size(); ++i)
        {
            const UInt32 c = residentClusters[i];
            EXPECT_TRUE(pagePool.isPageResident(baseVp + dag.fixups[c].pageIndex));
            if (c < 16u)
            {
                sawLeafClustersResident = true;
            }
        }
    }

    EXPECT_TRUE(sawLeafClustersResident);
    const PageStreamingStats sStats = streaming.getStats();
    EXPECT_GT(sStats.totalPagesStreamed, 4u);
    EXPECT_GT(sStats.totalFallbackSubstitutions, 0u);
    // Tiny 5-slot pool streaming 8+ leaf pages must have exercised LRU eviction without ever evicting Root Page 0!
    EXPECT_GT(pagePool.getStats().evictionCount, 0u);
    EXPECT_TRUE(pagePool.isPageResident(baseVp + 0u));
    EXPECT_EQ(pagePool.getStats().pinnedPhysicalPages, 1u);

    streaming.unregisterMesh(range);
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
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
    const PageFeedbackEntry dupEntries[5]{
        PageFeedbackEntry{ base + 1u, 100u },
        PageFeedbackEntry{ base + 1u, 100u },
        PageFeedbackEntry{ base + 2u, 200u },
        PageFeedbackEntry{ base + 3u,  50u },
        PageFeedbackEntry{ base + 2u, 200u },
    };
    ASSERT_TRUE(streaming.submitFeedbackEntries(gp::ConstVectorView<PageFeedbackEntry>(dupEntries, 5u)));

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
    const PageFeedbackEntry request{ target, 10u };
    bool isResident = false;
    for (UInt32 frame = 0u; frame < 32u && !isResident; ++frame)
    {
        ASSERT_TRUE(streaming.submitFeedbackEntries(gp::ConstVectorView<PageFeedbackEntry>(&request, 1u)));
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
    const PageFeedbackEntry request{ range.baseVirtualPageId + 1u, 10u };

    // 2 + 4 + 8 + 16 frames of backoff fit well inside 128 frames.
    for (UInt32 frame = 0u; frame < 128u; ++frame)
    {
        ASSERT_TRUE(streaming.submitFeedbackEntries(gp::ConstVectorView<PageFeedbackEntry>(&request, 1u)));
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
    EXPECT_EQ(pagePool.getResidencyEntry(base + 2u).flags, PageResidencyFlags::None);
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
        pagePool.getResidencyEntry(base + 1u).flags & PageResidencyFlags::PendingUpload, PageResidencyFlags::None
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

}   // namespace gp::renderer::tests
