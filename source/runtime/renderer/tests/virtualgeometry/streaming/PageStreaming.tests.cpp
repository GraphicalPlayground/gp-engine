// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "../../support/RendererTestRHI.hpp"
#include "device/RHIGlobals.hpp"   // IWYU pragma: keep
#include "geometry/ClusterDag.hpp"
#include "geometry/ClusterPage.hpp"
#include "resources/GpuUploader.hpp"
#include "virtualgeometry/ClusterDagTraversal.hpp"
#include "virtualgeometry/streaming/GeometryPagePool.hpp"
#include "virtualgeometry/streaming/PageStreamingManager.hpp"
#include <atomic>
#include <chrono>   // IWYU pragma: keep
#include <cstring>
#include <gtest/gtest.h>
#include <thread>
#include <vector>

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
    std::memset(bytes.data(), static_cast<int>(0x10u + (pageIndex & 0x3Fu)), byteSize);
    return bytes;
}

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
        std::atomic<UInt32> fetchCount{ 0u };
        std::vector<std::thread> workers{};
    };

    AsyncFetchHarness harness{};

    const auto fetchFn = [](const UInt32 vpId, const PageKey key, const UInt32 /*priority*/, void* const ud) noexcept
    {
        auto* const h = static_cast<AsyncFetchHarness*>(ud);
        h->fetchCount.fetch_add(1u, std::memory_order_relaxed);
        // Spawn a quick async worker simulating ranged AssetIOThread read + JobSystem zstd decode.
        h->workers.emplace_back([h, vpId, key]()
        {
            gp::Vector<UInt8> decoded = makeDummyPageBytes(key.localPageIndex, 16u * 1024u);
            h->manager->submitDecodedPage(vpId, std::move(decoded));
        });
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
        for (std::thread& t: harness.workers)
        {
            if (t.joinable())
            {
                t.join();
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
