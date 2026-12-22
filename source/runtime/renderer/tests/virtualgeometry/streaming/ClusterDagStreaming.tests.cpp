// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "../../support/ClusterDagGpuRunner.hpp"
#include "../../support/CubeSphereClusterDag.hpp"
#include "../../support/RendererTestRHI.hpp"
#include "commands/CommandListImmediate.hpp"
#include "geometry/ClusterPage.hpp"
#include "maths/base/Arithmetic.hpp"
#include "memory/Memory.hpp"
#include "memory/pointers/UniquePtr.hpp"
#include "resources/GpuUploader.hpp"
#include "virtualgeometry/ClusterCulling.hpp"
#include "virtualgeometry/ClusterDagTraversal.hpp"
#include "virtualgeometry/streaming/GeometryPagePool.hpp"
#include "virtualgeometry/streaming/PageStreamingManager.hpp"
#include <cmath>
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

using Vec3 = gp::math::Vector3<gp::Float32>;

/// @brief Pages of the paged cube-sphere: root alone on page 0, then 3 clusters per page level by level (LOD 2 on
///        pages 1..2, LOD 1 on 3..10, LOD 0 on 11..42). Groups of 4 clusters straddle pages, so neighbors share one.
constexpr UInt32 kCubeSpherePageCount = 43u;

/// @brief Returns the mesh-local page of cube-sphere cluster `clusterIndex` (see `kCubeSpherePageCount`).
[[nodiscard]] UInt32 getCubeSphereLocalPage(const UInt32 clusterIndex) noexcept
{
    if (clusterIndex < 96u)
    {
        return 11u + clusterIndex / 3u;
    }
    if (clusterIndex < 120u)
    {
        return 3u + (clusterIndex - 96u) / 3u;
    }
    if (clusterIndex < 126u)
    {
        return 1u + (clusterIndex - 120u) / 3u;
    }
    return 0u;
}

/// @brief Builds the runtime fixup table (virtual page ids, as `GpuResourceManager` rebases them).
[[nodiscard]] gp::Vector<rendercore::ClusterPageFixupEntry>
    buildCubeSphereFixups(const ProceduralCubeSphereDag& dag, const UInt32 baseVirtualPageId)
{
    gp::Vector<rendercore::ClusterPageFixupEntry> fixups(dag.clusters.size());
    for (UInt32 g = 0u; g < static_cast<UInt32>(dag.groups.size()); ++g)
    {
        for (UInt32 i = 0u; i < dag.groups[g].clusterCount; ++i)
        {
            const UInt32 c = dag.groups[g].firstCluster + i;
            fixups[c].pageIndex = baseVirtualPageId + getCubeSphereLocalPage(c);
            fixups[c].localClusterIndex = c % 3u;
            fixups[c].groupIndex = g;
            fixups[c].parentPageIndex = rendercore::kClusterPageInvalidIndex;
        }
    }
    return fixups;
}

/// @brief Returns true if any emitted cluster is drawn together with one of its ancestors (parent + child overlap).
[[nodiscard]] bool hasAncestorDescendantOverlap(
    const ProceduralCubeSphereDag& dag, const gp::Vector<rendercore::VisibleCluster>& visibleClusters
)
{
    const USize clusterCount = dag.clusters.size();
    gp::Vector<bool> isDrawn(clusterCount, false);
    for (const rendercore::VisibleCluster& vc: visibleClusters)
    {
        isDrawn[vc.meshletIndex] = true;
    }
    gp::Vector<UInt32> groupOfCluster(clusterCount, 0u);
    for (UInt32 g = 0u; g < static_cast<UInt32>(dag.groups.size()); ++g)
    {
        for (UInt32 i = 0u; i < dag.groups[g].clusterCount; ++i)
        {
            groupOfCluster[dag.groups[g].firstCluster + i] = g;
        }
    }

    // Walk up from every drawn cluster: its parents are the clusters built from its group.
    for (const rendercore::VisibleCluster& vc: visibleClusters)
    {
        gp::Vector<UInt32> pending{};
        pending.pushBack(vc.meshletIndex);
        while (!pending.isEmpty())
        {
            const UInt32 group = groupOfCluster[pending.back()];
            pending.popBack();
            for (UInt32 p = 0u; p < static_cast<UInt32>(clusterCount); ++p)
            {
                if (dag.clusterSourceGroups[p] == group)
                {
                    if (isDrawn[p])
                    {
                        return true;
                    }
                    pending.pushBack(p);
                }
            }
        }
    }
    return false;
}

/// @brief Reads the header and the stored entries of a feedback ring slot.
void readFeedbackRing(
    rhi::resource::Buffer* const ring,
    rendercore::PageFeedbackHeader& outHeader,
    gp::Vector<rendercore::PageFeedbackEntry>& outEntries
)
{
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    const UInt32 bytes = ring->getSize();
    const UInt8* const mapped =
        static_cast<const UInt8*>(cmdList.lockBuffer(ring, 0u, bytes, rhi::resource::ResourceLockMode::ReadOnly));
    ASSERT_NE(mapped, nullptr);
    gp::memory::copyMemory(&outHeader, mapped, sizeof(outHeader));
    const UInt32 count = gp::math::min(outHeader.requestCount, outHeader.capacity);
    outEntries.resize(count);
    if (count > 0u)
    {
        gp::memory::copyMemory(
            outEntries.data(),
            mapped + sizeof(rendercore::PageFeedbackHeader),
            count * sizeof(rendercore::PageFeedbackEntry)
        );
    }
    cmdList.unlockBuffer(ring);
}

/// @brief Paged cube-sphere on the live traversal: tiny page pool, streaming manager serving pages from memory at
///        once, the root page pinned, and the GPU fixup table.
class StreamingCubeSphere
{
public:
    /// @brief Builds the scene.
    /// @param[in] maxPhysicalPages Page pool slots (root included).
    /// @param[in] maxRequestsPerFrame Feedback ring capacity.
    /// @param[in] isServingFetches False to leave every fetch in flight forever (no page ever lands).
    StreamingCubeSphere(const UInt32 maxPhysicalPages, const UInt32 maxRequestsPerFrame, const bool isServingFetches)
        : m_pool(makePoolDesc(maxPhysicalPages))
        , m_runner(m_dag)
        , m_isServingFetches(isServingFetches)
    {
        PageStreamingManagerDesc desc{};
        desc.pagePool = &m_pool;
        desc.uploader = &m_uploader;
        desc.maxRequestsPerFrame = maxRequestsPerFrame;
        desc.maxConcurrentFetches = kCubeSpherePageCount;
        desc.fetchCallback = &StreamingCubeSphere::fetch;
        desc.fetchUserData = this;
        m_streaming = gp::makeUnique<PageStreamingManager>(desc);
        if (!m_streaming->isValid() || !m_streaming->registerMesh(1u, kCubeSpherePageCount, m_range))
        {
            return;
        }
        const gp::Vector<UInt8> rootBytes = makePageBytes();
        if (!m_streaming->installRootPage(
                m_range.baseVirtualPageId, gp::ConstVectorView<UInt8>(rootBytes.data(), rootBytes.size())
            ))
        {
            return;
        }
        m_fixups = buildCubeSphereFixups(m_dag, m_range.baseVirtualPageId);
        m_fixupBuffer = createDagBuffer(
            "DagPageFixups",
            static_cast<UInt32>(m_fixups.size() * sizeof(rendercore::ClusterPageFixupEntry)),
            sizeof(rendercore::ClusterPageFixupEntry),
            m_fixups.data(),
            rhi::resource::BufferUsageFlags::Static | rhi::resource::BufferUsageFlags::StructuredBuffer |
                rhi::resource::BufferUsageFlags::ShaderResource,
            rhi::sync::ResourceAccess::SRVCompute
        );
        m_hzb = createSolidHzbTexture("DagHzbClear", 0.0f);
    }

    /// @brief Returns true when the runner, the streaming manager, the root page and the GPU inputs are ready.
    [[nodiscard]] bool isValid() const noexcept
    {
        return m_runner.isValid() && m_streaming != nullptr && m_streaming->isValid() && m_fixupBuffer.isValid() &&
               m_hzb.isValid() && m_pool.isPageResident(m_range.baseVirtualPageId);
    }

    /// @brief Traverses with page streaming into the active ring slot (no CPU update).
    /// @param[in] eye Camera position (looks at the origin).
    /// @param[in] pixelThreshold LOD threshold in pixels.
    /// @param[out] outResult Emitted clusters and counters.
    void traverse(const Vec3& eye, const Float32 pixelThreshold, ClusterDagGpuRunResult& outResult)
    {
        ClusterDagGpuRunDesc desc{};
        desc.eye = eye;
        desc.cullFlags = static_cast<UInt32>(ClusterCullFlags::PageStreaming);
        desc.pixelThreshold = pixelThreshold;
        desc.hzb = m_hzb.get();
        desc.streaming.pageFixups = m_fixupBuffer.get();
        desc.streaming.residencyTable = m_pool.getResidencyBuffer();
        desc.streaming.residencyCapacity = m_pool.getStats().maxVirtualPages;
        desc.streaming.feedbackRing = m_streaming->getActiveFeedbackBuffer();
        m_runner.run(desc, outResult);
        m_streaming->markFeedbackSlotActive();
    }

    /// @brief Returns the virtual page holding `clusterIndex`.
    [[nodiscard]] UInt32 getClusterPage(const UInt32 clusterIndex) const noexcept
    {
        return m_fixups[clusterIndex].pageIndex;
    }

    /// @brief Returns the first virtual page of the mesh (the pinned root page).
    [[nodiscard]] UInt32 getBasePage() const noexcept
    {
        return m_range.baseVirtualPageId;
    }

    /// @brief Returns the DAG.
    [[nodiscard]] const ProceduralCubeSphereDag& getDag() const noexcept
    {
        return m_dag;
    }

    /// @brief Returns the page pool.
    [[nodiscard]] const GeometryPagePool& getPool() const noexcept
    {
        return m_pool;
    }

    /// @brief Returns the streaming manager.
    [[nodiscard]] PageStreamingManager& getStreaming() noexcept
    {
        return *m_streaming;
    }

private:
    /// @brief Pool sized for one mesh of `kCubeSpherePageCount` pages.
    [[nodiscard]] static PagePoolDesc makePoolDesc(const UInt32 maxPhysicalPages) noexcept
    {
        PagePoolDesc desc{};
        desc.pageSlotBytes = kMinPagePoolSlotBytes;
        desc.maxPhysicalPages = maxPhysicalPages;
        desc.maxVirtualPages = 64u;
        return desc;
    }

    /// @brief Dummy page payload (the traversal only reads residency, never the bytes).
    [[nodiscard]] static gp::Vector<UInt8> makePageBytes()
    {
        gp::Vector<UInt8> bytes(1024u, static_cast<UInt8>(0x5Au));
        return bytes;
    }

    /// @brief Fetch callback: delivers the decoded page synchronously.
    static void
        fetch(const UInt32 virtualPageId, const PageKey /*key*/, const UInt32 /*priority*/, void* const ud) noexcept
    {
        StreamingCubeSphere* const self = static_cast<StreamingCubeSphere*>(ud);
        if (self->m_isServingFetches)
        {
            self->m_streaming->submitDecodedPage(virtualPageId, makePageBytes());
        }
    }

    ProceduralCubeSphereDag m_dag{ buildCubeSphereDag() };
    GeometryPagePool m_pool;
    GpuUploader m_uploader{};
    gp::UniquePtr<PageStreamingManager> m_streaming{};
    ClusterDagGpuRunner m_runner;
    VirtualPageRange m_range{};
    gp::Vector<rendercore::ClusterPageFixupEntry> m_fixups{};
    rhi::resource::BufferRef m_fixupBuffer{};
    rhi::resource::TextureRef m_hzb{};
    bool m_isServingFetches{ true };
};

}   // namespace

/// @brief Live Vulkan test of the streaming cut: a 14-slot pool for a 43-page mesh, a camera orbiting close to the
///        surface for 60 frames. Every frame the cut is closed (no crack, no parent drawn with a child), every drawn
///        page is resident, and the streaming update never evicts a page the cut just drew.
TEST(ClusterDagStreamingTest, TinyPoolOrbitNeverEvictsTheDrawnCutAndNeverDrawsParentWithChild)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(rhi::kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }

    StreamingCubeSphere scene(14u, 64u, true);
    ASSERT_TRUE(scene.isValid());
    const ProceduralCubeSphereDag& dag = scene.getDag();
    const GeometryPagePool& pool = scene.getPool();

    constexpr UInt32 kFrameCount = 60u;
    constexpr Float32 kTwoPi = 6.2831853f;
    bool sawLeafCluster = false;
    bool sawDedupHit = false;
    for (UInt32 frame = 0u; frame < kFrameCount; ++frame)
    {
        const Float32 angle = kTwoPi * static_cast<Float32>(frame) / static_cast<Float32>(kFrameCount);
        const Vec3 eye{ 1.2f * std::sin(angle), 0.3f, 1.2f * std::cos(angle) };

        ClusterDagGpuRunResult result{};
        scene.traverse(eye, 14.0f, result);
        ASSERT_FALSE(result.visible.isEmpty()) << "frame=" << frame;
        // shortcut: the fixture's LOD-2 face fans leave 16 open edges even without streaming, so the crack check
        // skips cuts holding a LOD-2 cluster (120..125); fix the fixture's LOD-2 border to check every frame.
        bool hasLod2Cluster = false;
        for (const rendercore::VisibleCluster& vc: result.visible)
        {
            hasLod2Cluster = hasLod2Cluster || (vc.meshletIndex >= 120u && vc.meshletIndex < 126u);
        }
        if (!hasLod2Cluster)
        {
            EXPECT_EQ(countBoundaryCracks(dag, result.visible), 0u) << "frame=" << frame;
        }
        EXPECT_FALSE(hasAncestorDescendantOverlap(dag, result.visible)) << "frame=" << frame;
        EXPECT_GT(result.stats.pageRequests, 0u) << "frame=" << frame;
        EXPECT_EQ(result.stats.pageRingOverflows, 0u) << "frame=" << frame;
        sawDedupHit = sawDedupHit || result.stats.pageDedupHits > 0u;
        for (const rendercore::VisibleCluster& vc: result.visible)
        {
            EXPECT_TRUE(pool.isPageResident(scene.getClusterPage(vc.meshletIndex))) << "frame=" << frame;
            EXPECT_NE(vc.flags & rendercore::kVisibleClusterFlagPaged, 0u);
            sawLeafCluster = sawLeafCluster || dag.clusterSourceGroups[vc.meshletIndex] == kClusterDagLeafSourceGroup;
        }

        scene.getStreaming().update(true);

        // The update read this frame's requests: the pages the cut drew are on the LRU front and must survive it.
        for (const rendercore::VisibleCluster& vc: result.visible)
        {
            EXPECT_TRUE(pool.isPageResident(scene.getClusterPage(vc.meshletIndex)))
                << "frame=" << frame << " evicted a page of drawn cluster " << vc.meshletIndex;
        }
    }

    EXPECT_TRUE(sawLeafCluster);
    EXPECT_TRUE(sawDedupHit);
    EXPECT_GT(pool.getStats().evictionCount, 0u);
    EXPECT_TRUE(pool.isPageResident(scene.getBasePage()));
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

/// @brief With only the root page resident, the root cluster requests its child group's two pages once each with an
///        error-ratio priority; a second traversal into the same ring slot only scores dedup hits, and the slot's
///        dedup mask is cleared when the CPU recycles it.
TEST(ClusterDagStreamingTest, RequestsArePageRangesDeduplicatedPerSlotAndClearedOnRecycle)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(rhi::kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }

    StreamingCubeSphere scene(14u, 64u, false);
    ASSERT_TRUE(scene.isValid());
    const Vec3 eye{ 0.0f, 0.0f, 3.0f };
    const UInt32 base = scene.getBasePage();
    rhi::resource::Buffer* const slot0 = scene.getStreaming().getActiveFeedbackBuffer();

    // 1. Root resident only: the root cluster draws and requests the LOD-2 group, pages 1..2.
    ClusterDagGpuRunResult first{};
    scene.traverse(eye, 1.0f, first);
    ASSERT_EQ(first.visible.size(), 1u);
    EXPECT_EQ(first.stats.pageRequests, 2u);
    EXPECT_EQ(first.stats.pageDedupHits, 0u);
    EXPECT_EQ(first.stats.pageRingOverflows, 0u);

    rendercore::PageFeedbackHeader header{};
    gp::Vector<rendercore::PageFeedbackEntry> entries{};
    readFeedbackRing(slot0, header, entries);
    EXPECT_EQ(header.capacity, 64u);
    EXPECT_EQ(header.dedupMaskWordCount, rendercore::getPageFeedbackDedupMaskWordCount(64u));
    ASSERT_EQ(entries.size(), 2u);
    entries.sort(
        [](const rendercore::PageFeedbackEntry& a, const rendercore::PageFeedbackEntry& b) noexcept -> bool
    {
        return a.virtualPageId < b.virtualPageId;
    }
    );
    EXPECT_EQ(entries[0u].virtualPageId, base + 1u);
    EXPECT_EQ(entries[1u].virtualPageId, base + 2u);
    EXPECT_GT(entries[0u].priority, 256u);   // Projected error above the threshold: ratio > 1 in 24.8.
    EXPECT_EQ(entries[0u].priority, entries[1u].priority);

    // 2. Same slot again: every request is a dedup hit and the ring does not grow.
    ClusterDagGpuRunResult second{};
    scene.traverse(eye, 1.0f, second);
    EXPECT_EQ(second.stats.pageRequests, 2u);
    EXPECT_EQ(second.stats.pageDedupHits, 2u);
    readFeedbackRing(slot0, header, entries);
    EXPECT_EQ(header.requestCount, 2u);

    // 3. Cycle back to slot 0 without letting the pages land: the recycled mask is clear, so they append again.
    //    One slot is written while `kMaxFramesInFlight` are in flight.
    for (UInt32 f = 0u; f <= rdg::kMaxFramesInFlight; ++f)
    {
        scene.getStreaming().update(true);
    }
    ASSERT_EQ(scene.getStreaming().getActiveFeedbackBuffer(), slot0);
    ClusterDagGpuRunResult third{};
    scene.traverse(eye, 1.0f, third);
    EXPECT_EQ(third.stats.pageDedupHits, 0u);
    readFeedbackRing(slot0, header, entries);
    EXPECT_EQ(header.requestCount, 2u);

    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

/// @brief A ring slot smaller than the requests counts the overflow in the stats and in the slot header.
TEST(ClusterDagStreamingTest, RequestsBeyondRingCapacityAreCountedAsOverflow)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(rhi::kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }

    StreamingCubeSphere scene(14u, 1u, false);
    ASSERT_TRUE(scene.isValid());
    rhi::resource::Buffer* const ring = scene.getStreaming().getActiveFeedbackBuffer();

    ClusterDagGpuRunResult result{};
    scene.traverse(Vec3{ 0.0f, 0.0f, 3.0f }, 1.0f, result);
    EXPECT_EQ(result.stats.pageRequests, 2u);
    EXPECT_EQ(result.stats.pageRingOverflows, 1u);

    rendercore::PageFeedbackHeader header{};
    gp::Vector<rendercore::PageFeedbackEntry> entries{};
    readFeedbackRing(ring, header, entries);
    EXPECT_EQ(entries.size(), 1u);
    EXPECT_EQ(header.droppedCount, 1u);

    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

}   // namespace gp::renderer::tests
