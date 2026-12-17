// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "../../support/ComputeTestBuffers.hpp"
#include "../../support/RendererTestRHI.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "device/RHIGlobals.hpp"
#include "resources/RDGReservedBuffer.hpp"
#include "sync/TransitionDesc.hpp"
#include "virtualgeometry/streaming/GeometryPagePool.hpp"
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

TEST(PagePoolReservedTest, SlotsCommitOnFirstUseAndPageWritesLandOnVulkan)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }
    if (!rdg::isReservedBufferSupported())
    {
        GTEST_SKIP() << "Reserved buffers are not supported on this RHI.";
    }
    const UInt64 tile = rhi::getRHIGlobals().reservedResources.tileSizeInBytes;
    PagePoolDesc desc{};
    desc.pageSlotBytes = 64u * 1024u;
    desc.maxPhysicalPages = 8u;
    desc.maxVirtualPages = 64u;
    desc.maxMeshRegistrations = 4u;
    GeometryPagePool pool(desc);
    ASSERT_TRUE(pool.isValid());
    EXPECT_EQ(pool.getStats().committedVramBytes, 0u);
    EXPECT_EQ(pool.getStats().totalVramBytes, 8u * desc.pageSlotBytes);

    VirtualPageRange range{};
    ASSERT_TRUE(pool.registerMeshPages(3u, range));
    UInt32 slots[3]{};
    PageEvictionRecord evicted{};
    ASSERT_TRUE(pool.allocatePage(range.baseVirtualPageId + 0u, PageKey{ 1u, 0u }, true, 1u, slots[0], &evicted));
    const UInt64 oneSlot = ((desc.pageSlotBytes + tile - 1u) / tile) * tile;
    EXPECT_EQ(pool.getStats().committedVramBytes, oneSlot);
    ASSERT_TRUE(pool.allocatePage(range.baseVirtualPageId + 1u, PageKey{ 1u, 1u }, false, 1u, slots[1], &evicted));
    const UInt64 twoSlots = ((2u * desc.pageSlotBytes + tile - 1u) / tile) * tile;
    EXPECT_EQ(pool.getStats().committedVramBytes, twoSlots);

    gp::Vector<UInt8> payload(4096u);
    for (UInt32 i = 0u; i < payload.size(); ++i)
    {
        payload[i] = static_cast<UInt8>(i * 13u + 5u);
    }
    ASSERT_TRUE(pool.writePageData(slots[1], gp::ConstVectorView<UInt8>(payload.data(), payload.size())));

    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    cmdList.transition(
        rhi::sync::TransitionInfo(
            pool.getPageBuffer(),
            rhi::sync::ResourceAccess::SRVCompute | rhi::sync::ResourceAccess::SRVGraphicsNonPixel,
            rhi::sync::ResourceAccess::CopySrc
        )
    );
    cmdList.blockUntilGPUIdle(true);
    const UInt32 readBytes = (slots[1] + 1u) * desc.pageSlotBytes;
    gp::Vector<UInt8> readback(readBytes);
    ASSERT_TRUE(readComputeTestBuffer(pool.getPageBuffer(), readback.data(), readBytes));
    UInt32 mismatches = 0u;
    for (UInt32 i = 0u; i < payload.size(); ++i)
    {
        mismatches += (readback[slots[1] * desc.pageSlotBytes + i] != payload[i]) ? 1u : 0u;
    }
    EXPECT_EQ(mismatches, 0u);

    // A freed slot is reused before a new one, so the commit does not grow.
    pool.freePage(range.baseVirtualPageId + 1u);
    ASSERT_TRUE(pool.allocatePage(range.baseVirtualPageId + 2u, PageKey{ 1u, 2u }, false, 2u, slots[2], &evicted));
    EXPECT_EQ(slots[2], slots[1]);
    EXPECT_EQ(pool.getStats().committedVramBytes, twoSlots);
}

TEST(PagePoolTest, AllocatesWritesAndFreesFixedSlotsWithConsistentResidencyTable)
{
    ValidationRHIScope rhiScope{};
    ASSERT_TRUE(rhiScope.initialize(rhi::kNullRHIModuleName));

    PagePoolDesc desc{};
    desc.pageSlotBytes = 64u * 1024u;
    desc.maxPhysicalPages = 8u;
    desc.maxVirtualPages = 64u;
    desc.maxMeshRegistrations = 16u;

    GeometryPagePool pool(desc);
    ASSERT_TRUE(pool.isValid());
    ASSERT_NE(pool.getPageBuffer(), nullptr);
    ASSERT_NE(pool.getResidencyBuffer(), nullptr);
    EXPECT_EQ(pool.getStats().committedVramBytes, pool.getStats().totalVramBytes);   // Ordinary buffer: fully backed.
    EXPECT_FALSE(pool.isResidencyDirty());

    VirtualPageRange meshRange{};
    ASSERT_TRUE(pool.registerMeshPages(4u, meshRange));
    EXPECT_TRUE(meshRange.isValid());
    EXPECT_EQ(meshRange.pageCount, 4u);
    EXPECT_TRUE(pool.isResidencyDirty());
    EXPECT_TRUE(pool.syncResidencyTableToGpu());
    EXPECT_FALSE(pool.isResidencyDirty());

    // Allocate pinned root page (local 0) and streaming page (local 1).
    UInt32 rootSlot = rendercore::kInvalidPhysicalPageSlot;
    UInt32 streamSlot = rendercore::kInvalidPhysicalPageSlot;
    PageEvictionRecord evicted{};
    ASSERT_TRUE(pool.allocatePage(meshRange.baseVirtualPageId + 0u, PageKey{ 1u, 0u }, true, 1u, rootSlot, &evicted));
    EXPECT_EQ(evicted.virtualPageId, rendercore::kInvalidVirtualPageId);
    ASSERT_TRUE(
        pool.allocatePage(meshRange.baseVirtualPageId + 1u, PageKey{ 1u, 1u }, false, 1u, streamSlot, &evicted)
    );
    EXPECT_EQ(evicted.virtualPageId, rendercore::kInvalidVirtualPageId);
    EXPECT_NE(rootSlot, streamSlot);

    // Write valid <= 64 KiB payload into streaming slot; reject oversized payload.
    gp::Vector<UInt8> pagePayload(4096u, 0xABu);
    EXPECT_TRUE(pool.writePageData(streamSlot, gp::ConstVectorView<UInt8>(pagePayload.data(), pagePayload.size())));
    gp::Vector<UInt8> oversized(desc.pageSlotBytes + 16u, 0xCDu);
    EXPECT_FALSE(pool.writePageData(streamSlot, gp::ConstVectorView<UInt8>(oversized.data(), oversized.size())));

    EXPECT_TRUE(pool.syncResidencyTableToGpu());
    EXPECT_FALSE(pool.isResidencyDirty());

    // Verify residency table entries match physical slots and byte offsets.
    const rendercore::PageResidencyEntry rootEntry = pool.getResidencyEntry(meshRange.baseVirtualPageId + 0u);
    EXPECT_EQ(rootEntry.physicalSlot, rootSlot);
    EXPECT_EQ(rootEntry.byteOffset, rootSlot * desc.pageSlotBytes);
    EXPECT_NE(rootEntry.flags & rendercore::PageResidencyFlags::Resident, rendercore::PageResidencyFlags::None);
    EXPECT_NE(rootEntry.flags & rendercore::PageResidencyFlags::Pinned, rendercore::PageResidencyFlags::None);

    const rendercore::PageResidencyEntry streamEntry = pool.getResidencyEntry(meshRange.baseVirtualPageId + 1u);
    EXPECT_EQ(streamEntry.physicalSlot, streamSlot);
    EXPECT_EQ(streamEntry.byteOffset, streamSlot * desc.pageSlotBytes);
    EXPECT_EQ(streamEntry.byteSize, 4096u);
    EXPECT_NE(streamEntry.flags & rendercore::PageResidencyFlags::Resident, rendercore::PageResidencyFlags::None);
    EXPECT_EQ(streamEntry.flags & rendercore::PageResidencyFlags::Pinned, rendercore::PageResidencyFlags::None);

    // Unallocated virtual pages remain non-resident.
    EXPECT_FALSE(pool.isPageResident(meshRange.baseVirtualPageId + 2u));
    EXPECT_EQ(
        pool.getResidencyEntry(meshRange.baseVirtualPageId + 2u).physicalSlot, rendercore::kInvalidPhysicalPageSlot
    );

    // Free streaming page -> slot recycled and residency entry cleared.
    pool.freePage(meshRange.baseVirtualPageId + 1u);
    EXPECT_FALSE(pool.isPageResident(meshRange.baseVirtualPageId + 1u));
    EXPECT_EQ(
        pool.getResidencyEntry(meshRange.baseVirtualPageId + 1u).physicalSlot, rendercore::kInvalidPhysicalPageSlot
    );

    const PagePoolStats stats = pool.getStats();
    EXPECT_EQ(stats.usedPhysicalPages, 1u);
    EXPECT_EQ(stats.pinnedPhysicalPages, 1u);
    EXPECT_EQ(stats.freePhysicalPages, 7u);
    EXPECT_EQ(stats.evictionCount, 0u);
    EXPECT_EQ(stats.totalVramBytes, 8ull * 64ull * 1024ull);
    EXPECT_EQ(stats.usedVramBytes, 1ull * 64ull * 1024ull);

    EXPECT_TRUE(pool.syncResidencyTableToGpu());
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

TEST(PagePoolTest, LruEvictsLeastRecentlyUsedStreamingPagesAndNeverEvictsPinnedRoots)
{
    ValidationRHIScope rhiScope{};
    ASSERT_TRUE(rhiScope.initialize(rhi::kNullRHIModuleName));

    // Tiny 4-slot pool: 1 pinned root + 3 streaming slots to exercise LRU eviction under VRAM pressure.
    PagePoolDesc desc{};
    desc.pageSlotBytes = 128u * 1024u;
    desc.maxPhysicalPages = 4u;
    desc.maxVirtualPages = 32u;

    GeometryPagePool pool(desc);
    ASSERT_TRUE(pool.isValid());

    VirtualPageRange range{};
    ASSERT_TRUE(pool.registerMeshPages(8u, range));
    const UInt32 base = range.baseVirtualPageId;

    UInt32 slot0 = 0u;
    UInt32 slot1 = 0u;
    UInt32 slot2 = 0u;
    UInt32 slot3 = 0u;
    ASSERT_TRUE(pool.allocatePage(base + 0u, PageKey{ 10u, 0u }, true, 1u, slot0));    // Pinned root.
    ASSERT_TRUE(pool.allocatePage(base + 1u, PageKey{ 10u, 1u }, false, 1u, slot1));   // Streaming.
    ASSERT_TRUE(pool.allocatePage(base + 2u, PageKey{ 10u, 2u }, false, 2u, slot2));   // Streaming.
    ASSERT_TRUE(pool.allocatePage(base + 3u, PageKey{ 10u, 3u }, false, 3u, slot3));   // Streaming.

    // LRU order (MRU -> LRU): [3, 2, 1]. Touch page 1 -> new order: [1, 3, 2], so page 2 is LRU tail!
    pool.touchPage(base + 1u, 4u);

    UInt32 slot4 = rendercore::kInvalidPhysicalPageSlot;
    PageEvictionRecord evicted{};
    ASSERT_TRUE(pool.allocatePage(base + 4u, PageKey{ 10u, 4u }, false, 5u, slot4, &evicted));
    EXPECT_EQ(evicted.virtualPageId, base + 2u);
    EXPECT_EQ(evicted.physicalSlot, slot2);
    // clang-format off
    EXPECT_EQ(evicted.key, (PageKey{ 10u, 2u }));
    // clang-format on
    EXPECT_EQ(slot4, slot2);
    EXPECT_FALSE(pool.isPageResident(base + 2u));
    EXPECT_TRUE(pool.isPageResident(base + 4u));
    EXPECT_TRUE(pool.isPageResident(base + 0u));

    // LRU order is now [4, 1, 3] -> next allocation must evict page 3.
    UInt32 slot5 = rendercore::kInvalidPhysicalPageSlot;
    ASSERT_TRUE(pool.allocatePage(base + 5u, PageKey{ 10u, 5u }, false, 6u, slot5, &evicted));
    EXPECT_EQ(evicted.virtualPageId, base + 3u);
    EXPECT_EQ(slot5, slot3);
    EXPECT_FALSE(pool.isPageResident(base + 3u));
    EXPECT_TRUE(pool.isPageResident(base + 5u));
    EXPECT_TRUE(pool.isPageResident(base + 0u));

    // Pin all remaining streaming slots (1, 4, 5) so every slot in the pool is pinned -> next allocation must fail
    // cleanly without evicting any pinned root page.
    UInt32 dummySlot = 0u;
    ASSERT_TRUE(pool.allocatePage(base + 1u, PageKey{ 10u, 1u }, true, 7u, dummySlot));
    ASSERT_TRUE(pool.allocatePage(base + 4u, PageKey{ 10u, 4u }, true, 7u, dummySlot));
    ASSERT_TRUE(pool.allocatePage(base + 5u, PageKey{ 10u, 5u }, true, 7u, dummySlot));
    EXPECT_EQ(pool.getStats().pinnedPhysicalPages, 4u);

    UInt32 failSlot = 0u;
    PageEvictionRecord noEvict{};
    EXPECT_FALSE(pool.allocatePage(base + 6u, PageKey{ 10u, 6u }, false, 8u, failSlot, &noEvict));
    EXPECT_EQ(failSlot, rendercore::kInvalidPhysicalPageSlot);
    EXPECT_EQ(noEvict.virtualPageId, rendercore::kInvalidVirtualPageId);
    EXPECT_TRUE(pool.isPageResident(base + 0u));
    EXPECT_EQ(pool.getStats().evictionCount, 2u);

    EXPECT_TRUE(pool.syncResidencyTableToGpu());
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

TEST(PagePoolTest, FullPoolNeverEvictsAPageUsedThisFrame)
{
    ValidationRHIScope rhiScope{};
    ASSERT_TRUE(rhiScope.initialize(rhi::kNullRHIModuleName));

    PagePoolDesc desc{};
    desc.pageSlotBytes = kMinPagePoolSlotBytes;
    desc.maxPhysicalPages = 2u;
    desc.maxVirtualPages = 8u;
    GeometryPagePool pool(desc);
    ASSERT_TRUE(pool.isValid());

    VirtualPageRange range{};
    ASSERT_TRUE(pool.registerMeshPages(4u, range));
    const UInt32 base = range.baseVirtualPageId;

    UInt32 slot = 0u;
    ASSERT_TRUE(pool.allocatePage(base + 0u, PageKey{ 3u, 0u }, false, 1u, slot));
    ASSERT_TRUE(pool.allocatePage(base + 1u, PageKey{ 3u, 1u }, false, 1u, slot));

    // Both pages were touched at frame 2 (the cut uses them): a new page must wait instead of evicting one.
    pool.touchPage(base + 0u, 2u);
    pool.touchPage(base + 1u, 2u);
    PageEvictionRecord evicted{};
    EXPECT_FALSE(pool.allocatePage(base + 2u, PageKey{ 3u, 2u }, false, 2u, slot, &evicted));
    EXPECT_EQ(slot, rendercore::kInvalidPhysicalPageSlot);
    EXPECT_EQ(evicted.virtualPageId, rendercore::kInvalidVirtualPageId);
    EXPECT_TRUE(pool.isPageResident(base + 0u));
    EXPECT_TRUE(pool.isPageResident(base + 1u));
    EXPECT_EQ(pool.getStats().evictionCount, 0u);

    // Next frame only page 1 is still on the cut: page 0 is now the LRU tail and may go.
    pool.touchPage(base + 1u, 3u);
    ASSERT_TRUE(pool.allocatePage(base + 2u, PageKey{ 3u, 2u }, false, 3u, slot, &evicted));
    EXPECT_EQ(evicted.virtualPageId, base + 0u);
    EXPECT_TRUE(pool.isPageResident(base + 1u));
    EXPECT_TRUE(pool.isPageResident(base + 2u));

    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

TEST(PagePoolTest, UnregisterMeshReclaimsAllSlotsAndClearsResidencyEntries)
{
    ValidationRHIScope rhiScope{};
    ASSERT_TRUE(rhiScope.initialize(rhi::kNullRHIModuleName));

    PagePoolDesc desc{};
    desc.pageSlotBytes = 64u * 1024u;
    desc.maxPhysicalPages = 6u;
    desc.maxVirtualPages = 32u;

    GeometryPagePool pool(desc);
    ASSERT_TRUE(pool.isValid());

    VirtualPageRange meshA{};
    VirtualPageRange meshB{};
    ASSERT_TRUE(pool.registerMeshPages(3u, meshA));
    ASSERT_TRUE(pool.registerMeshPages(2u, meshB));

    UInt32 s = 0u;
    ASSERT_TRUE(pool.allocatePage(meshA.baseVirtualPageId + 0u, PageKey{ 1u, 0u }, true, 1u, s));
    ASSERT_TRUE(pool.allocatePage(meshA.baseVirtualPageId + 1u, PageKey{ 1u, 1u }, false, 1u, s));
    ASSERT_TRUE(pool.allocatePage(meshB.baseVirtualPageId + 0u, PageKey{ 2u, 0u }, true, 1u, s));
    EXPECT_EQ(pool.getStats().usedPhysicalPages, 3u);
    EXPECT_EQ(pool.getStats().pinnedPhysicalPages, 2u);

    const UInt32 meshABase = meshA.baseVirtualPageId;
    pool.unregisterMeshPages(meshA);
    EXPECT_FALSE(meshA.isValid());
    EXPECT_FALSE(pool.isPageResident(meshABase + 0u));
    EXPECT_FALSE(pool.isPageResident(meshABase + 1u));
    EXPECT_TRUE(pool.isPageResident(meshB.baseVirtualPageId + 0u));

    const PagePoolStats stats = pool.getStats();
    EXPECT_EQ(stats.usedPhysicalPages, 1u);
    EXPECT_EQ(stats.pinnedPhysicalPages, 1u);
    EXPECT_EQ(stats.registeredVirtualPages, 2u);

    EXPECT_TRUE(pool.syncResidencyTableToGpu());
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

TEST(PagePoolTest, RealVulkanBufferAndBdaResidencySync)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }

    PagePoolDesc desc{};
    desc.pageSlotBytes = 64u * 1024u;
    desc.maxPhysicalPages = 8u;
    desc.maxVirtualPages = 64u;

    GeometryPagePool pool(desc);
    ASSERT_TRUE(pool.isValid());
    if (rhi::getRHIGlobals().supportsBufferDeviceAddress)
    {
        EXPECT_NE(pool.getPageBufferDeviceAddress(), 0u);
        EXPECT_NE(pool.getResidencyBufferDeviceAddress(), 0u);
        EXPECT_NE(pool.getPageBufferDeviceAddress(), pool.getResidencyBufferDeviceAddress());
    }

    VirtualPageRange range{};
    ASSERT_TRUE(pool.registerMeshPages(2u, range));
    UInt32 rootSlot = rendercore::kInvalidPhysicalPageSlot;
    ASSERT_TRUE(pool.allocatePage(range.baseVirtualPageId + 0u, PageKey{ 7u, 0u }, true, 1u, rootSlot));

    gp::Vector<UInt8> payload(1024u, 0x5Au);
    EXPECT_TRUE(pool.writePageData(rootSlot, gp::ConstVectorView<UInt8>(payload.data(), payload.size())));
    EXPECT_TRUE(pool.syncResidencyTableToGpu());

    rhi::command::getImmediateCommandList().blockUntilGPUIdle(true);
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

}   // namespace gp::renderer::tests
