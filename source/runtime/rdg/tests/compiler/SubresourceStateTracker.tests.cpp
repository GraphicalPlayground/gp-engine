// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "compiler/SubresourceStateTracker.hpp"
#include "containers/arrays/Vector.hpp"
#include "memory/allocators/LinearAllocator.hpp"
#include "memory/allocators/PolymorphicAllocator.hpp"
#include <gtest/gtest.h>
#include <utility>

namespace gp::rdg::tests
{

TEST(SubresourceStateTrackerTest, WholeResourceFastPathZeroArenaAllocations)
{
    alignas(64) gp::Byte arenaStorage[4096]{};
    gp::memory::LinearAllocator arena(arenaStorage, sizeof(arenaStorage), "TrackerFastPath");

    SubresourceStateTracker tracker;
    tracker.initialize(
        SubresourceLayout::forTexture(6u, 4u, 1u),
        rhi::sync::ResourceAccess::Discard,
        rhi::sync::PipelineStage::Graphics,
        &arena
    );

    EXPECT_TRUE(tracker.isInitialized());
    EXPECT_TRUE(tracker.isUniform());
    EXPECT_EQ(arena.getUsedBytes(), 0u);

    gp::Vector<SubresourceTransitionDiff> diffs;
    const gp::UInt32 emitted0 = tracker.transition(
        rhi::sync::SubresourceRange{}, rhi::sync::ResourceAccess::RTV, rhi::sync::PipelineStage::Graphics, 0u, diffs
    );
    EXPECT_EQ(emitted0, 1u);
    ASSERT_EQ(diffs.size(), 1u);
    EXPECT_TRUE(diffs[0u].subresource.isWholeResource());
    EXPECT_EQ(diffs[0u].accessBefore, rhi::sync::ResourceAccess::Discard);
    EXPECT_EQ(diffs[0u].accessAfter, rhi::sync::ResourceAccess::RTV);
    EXPECT_TRUE(diffs[0u].isDiscardBefore);
    EXPECT_TRUE(tracker.isUniform());
    EXPECT_EQ(arena.getUsedBytes(), 0u);

    diffs.clear();
    const gp::UInt32 emitted1 = tracker.transition(
        rhi::sync::SubresourceRange{},
        rhi::sync::ResourceAccess::SRVGraphics,
        rhi::sync::PipelineStage::Graphics,
        1u,
        diffs
    );
    EXPECT_EQ(emitted1, 1u);
    ASSERT_EQ(diffs.size(), 1u);
    EXPECT_EQ(diffs[0u].accessBefore, rhi::sync::ResourceAccess::RTV);
    EXPECT_EQ(diffs[0u].accessAfter, rhi::sync::ResourceAccess::SRVGraphics);
    EXPECT_EQ(diffs[0u].producerPass, 0u);
    EXPECT_TRUE(tracker.isUniform());
    EXPECT_EQ(arena.getUsedBytes(), 0u);
}

TEST(SubresourceStateTrackerTest, ReadReadNoOpAndSubsetPreservation)
{
    SubresourceStateTracker tracker;
    tracker.initialize(
        SubresourceLayout::forTexture(1u, 1u, 1u),
        rhi::sync::ResourceAccess::SRVGraphics,
        rhi::sync::PipelineStage::Graphics
    );

    gp::Vector<SubresourceTransitionDiff> diffs;

    // Exact read-read match is a no-op.
    EXPECT_EQ(
        tracker.transition(
            rhi::sync::SubresourceRange{},
            rhi::sync::ResourceAccess::SRVGraphics,
            rhi::sync::PipelineStage::Graphics,
            0u,
            diffs
        ),
        0u
    );
    EXPECT_TRUE(diffs.isEmpty());

    // Narrower read subset (SRVGraphicsPixel inside SRVGraphics) is a no-op and preserves the wider SRVGraphics state.
    EXPECT_EQ(
        tracker.transition(
            rhi::sync::SubresourceRange{},
            rhi::sync::ResourceAccess::SRVGraphicsPixel,
            rhi::sync::PipelineStage::Graphics,
            1u,
            diffs
        ),
        0u
    );
    EXPECT_EQ(tracker.getUniformState().access, rhi::sync::ResourceAccess::SRVGraphics);

    // Subsequent non-pixel graphics read is still covered by SRVGraphics -> zero barriers.
    EXPECT_EQ(
        tracker.transition(
            rhi::sync::SubresourceRange{},
            rhi::sync::ResourceAccess::SRVGraphicsNonPixel,
            rhi::sync::PipelineStage::Graphics,
            2u,
            diffs
        ),
        0u
    );
    EXPECT_TRUE(diffs.isEmpty());

    // Transitioning to a disjoint read layout (CopySrc) emits a barrier.
    EXPECT_EQ(
        tracker.transition(
            rhi::sync::SubresourceRange{},
            rhi::sync::ResourceAccess::CopySrc,
            rhi::sync::PipelineStage::Graphics,
            3u,
            diffs
        ),
        1u
    );
    ASSERT_EQ(diffs.size(), 1u);
    EXPECT_EQ(diffs[0u].accessBefore, rhi::sync::ResourceAccess::SRVGraphics);
    EXPECT_EQ(diffs[0u].accessAfter, rhi::sync::ResourceAccess::CopySrc);
    EXPECT_EQ(diffs[0u].producerPass, 2u);
}

TEST(SubresourceStateTrackerTest, ExactStateNarrowsAWiderReadState)
{
    SubresourceStateTracker tracker;
    tracker.initialize(
        SubresourceLayout::forBuffer(),
        rhi::sync::ResourceAccess::SRVCompute | rhi::sync::ResourceAccess::SRVGraphicsNonPixel,
        rhi::sync::PipelineStage::Graphics
    );
    gp::Vector<SubresourceTransitionDiff> diffs;

    // The graph epilogue: the next import expects exactly SRVGraphicsNonPixel, so the covered subset still transitions.
    EXPECT_EQ(
        tracker.transition(
            rhi::sync::SubresourceRange{},
            rhi::sync::ResourceAccess::SRVGraphicsNonPixel,
            rhi::sync::PipelineStage::Graphics,
            0u,
            diffs,
            RDGEdgeFlags::ExactState
        ),
        1u
    );
    ASSERT_EQ(diffs.size(), 1u);
    EXPECT_EQ(
        diffs[0u].accessBefore, rhi::sync::ResourceAccess::SRVCompute | rhi::sync::ResourceAccess::SRVGraphicsNonPixel
    );
    EXPECT_EQ(diffs[0u].accessAfter, rhi::sync::ResourceAccess::SRVGraphicsNonPixel);
    EXPECT_EQ(tracker.getUniformState().access, rhi::sync::ResourceAccess::SRVGraphicsNonPixel);

    // Already exact: still a no-op.
    diffs.clear();
    EXPECT_EQ(
        tracker.transition(
            rhi::sync::SubresourceRange{},
            rhi::sync::ResourceAccess::SRVGraphicsNonPixel,
            rhi::sync::PipelineStage::Graphics,
            1u,
            diffs,
            RDGEdgeFlags::ExactState
        ),
        0u
    );
    EXPECT_TRUE(diffs.isEmpty());
}

TEST(SubresourceStateTrackerTest, RawWarWawAndUavBarrierDiffs)
{
    SubresourceStateTracker tracker;
    tracker.initialize(
        SubresourceLayout::forBuffer(), rhi::sync::ResourceAccess::Discard, rhi::sync::PipelineStage::Graphics
    );

    gp::Vector<SubresourceTransitionDiff> diffs;

    // Pass 0: Initial write (Discard -> CopyDest).
    ASSERT_EQ(
        tracker.transition(
            rhi::sync::SubresourceRange{},
            rhi::sync::ResourceAccess::CopyDest,
            rhi::sync::PipelineStage::Graphics,
            0u,
            diffs
        ),
        1u
    );
    EXPECT_EQ(diffs[0u].accessBefore, rhi::sync::ResourceAccess::Discard);
    EXPECT_EQ(diffs[0u].accessAfter, rhi::sync::ResourceAccess::CopyDest);

    // Pass 1: RAW (CopyDest -> SRVCompute).
    diffs.clear();
    ASSERT_EQ(
        tracker.transition(
            rhi::sync::SubresourceRange{},
            rhi::sync::ResourceAccess::SRVCompute,
            rhi::sync::PipelineStage::Graphics,
            1u,
            diffs
        ),
        1u
    );
    EXPECT_EQ(diffs[0u].accessBefore, rhi::sync::ResourceAccess::CopyDest);
    EXPECT_EQ(diffs[0u].accessAfter, rhi::sync::ResourceAccess::SRVCompute);
    EXPECT_EQ(diffs[0u].producerPass, 0u);
    EXPECT_FALSE(diffs[0u].isUAVBarrier);

    // Pass 2: WAR (SRVCompute -> UAVCompute).
    diffs.clear();
    ASSERT_EQ(
        tracker.transition(
            rhi::sync::SubresourceRange{},
            rhi::sync::ResourceAccess::UAVCompute,
            rhi::sync::PipelineStage::Graphics,
            2u,
            diffs
        ),
        1u
    );
    EXPECT_EQ(diffs[0u].accessBefore, rhi::sync::ResourceAccess::SRVCompute);
    EXPECT_EQ(diffs[0u].accessAfter, rhi::sync::ResourceAccess::UAVCompute);
    EXPECT_EQ(diffs[0u].producerPass, 1u);

    // Pass 3: WAW UAV -> UAV emits UAV barrier by default.
    diffs.clear();
    ASSERT_EQ(
        tracker.transition(
            rhi::sync::SubresourceRange{},
            rhi::sync::ResourceAccess::UAVCompute,
            rhi::sync::PipelineStage::Graphics,
            3u,
            diffs
        ),
        1u
    );
    EXPECT_EQ(diffs[0u].accessBefore, rhi::sync::ResourceAccess::UAVCompute);
    EXPECT_EQ(diffs[0u].accessAfter, rhi::sync::ResourceAccess::UAVCompute);
    EXPECT_EQ(diffs[0u].producerPass, 2u);
    EXPECT_TRUE(diffs[0u].isUAVBarrier);

    // Pass 4: UAV -> UAV with NoUAVBarrier suppresses barrier cleanly.
    diffs.clear();
    EXPECT_EQ(
        tracker.transition(
            rhi::sync::SubresourceRange{},
            rhi::sync::ResourceAccess::UAVCompute,
            rhi::sync::PipelineStage::Graphics,
            4u,
            diffs,
            RDGEdgeFlags::NoUAVBarrier
        ),
        0u
    );
    EXPECT_TRUE(diffs.isEmpty());

    // Pass 5: WAW with DiscardBefore emits Discard -> CopyDest.
    diffs.clear();
    ASSERT_EQ(
        tracker.transition(
            rhi::sync::SubresourceRange{},
            rhi::sync::ResourceAccess::CopyDest,
            rhi::sync::PipelineStage::Graphics,
            5u,
            diffs,
            RDGEdgeFlags::DiscardBefore
        ),
        1u
    );
    EXPECT_EQ(diffs[0u].accessBefore, rhi::sync::ResourceAccess::Discard);
    EXPECT_EQ(diffs[0u].accessAfter, rhi::sync::ResourceAccess::CopyDest);
    EXPECT_TRUE(diffs[0u].isDiscardBefore);
    EXPECT_EQ(diffs[0u].producerPass, 4u);

    // Pass 6: Same-state non-UAV WAW (CopyDest -> CopyDest) still emits barrier.
    diffs.clear();
    ASSERT_EQ(
        tracker.transition(
            rhi::sync::SubresourceRange{},
            rhi::sync::ResourceAccess::CopyDest,
            rhi::sync::PipelineStage::Graphics,
            6u,
            diffs
        ),
        1u
    );
    EXPECT_EQ(diffs[0u].accessBefore, rhi::sync::ResourceAccess::CopyDest);
    EXPECT_EQ(diffs[0u].accessAfter, rhi::sync::ResourceAccess::CopyDest);
    EXPECT_EQ(diffs[0u].producerPass, 5u);
    EXPECT_FALSE(diffs[0u].isUAVBarrier);
}

TEST(SubresourceStateTrackerTest, WholeResourceSplitIntoPerMipAndMergeBack)
{
    alignas(64) gp::Byte arenaStorage[4096]{};
    gp::memory::LinearAllocator arena(arenaStorage, sizeof(arenaStorage), "MipChainArena");

    SubresourceStateTracker tracker;
    tracker.initialize(
        SubresourceLayout::forTexture(4u, 1u, 1u),
        rhi::sync::ResourceAccess::Discard,
        rhi::sync::PipelineStage::Graphics,
        &arena
    );
    ASSERT_TRUE(tracker.isUniform());
    EXPECT_EQ(arena.getUsedBytes(), 0u);

    gp::PolymorphicVector<SubresourceTransitionDiff> diffs{ gp::memory::PolymorphicAllocator(arena) };

    // Pass 0: Write mip 0 as RTV -> triggers lazy split into 4 per-mip entries inside arena.
    const rhi::sync::SubresourceRange mip0Range(
        0u, rhi::sync::SubresourceRange::kAllSubresources, rhi::sync::SubresourceRange::kAllSubresources
    );
    ASSERT_EQ(
        tracker.transition(mip0Range, rhi::sync::ResourceAccess::RTV, rhi::sync::PipelineStage::Graphics, 0u, diffs), 1u
    );
    EXPECT_FALSE(tracker.isUniform());
    EXPECT_GT(arena.getUsedBytes(), 0u);
    EXPECT_EQ(tracker.getSubresourceState(0u).access, rhi::sync::ResourceAccess::RTV);
    EXPECT_EQ(tracker.getSubresourceState(1u).access, rhi::sync::ResourceAccess::Discard);
    EXPECT_EQ(tracker.getSubresourceState(2u).access, rhi::sync::ResourceAccess::Discard);
    EXPECT_EQ(tracker.getSubresourceState(3u).access, rhi::sync::ResourceAccess::Discard);

    // Passes 1..3: Downsample mip i-1 (SRVCompute) -> mip i (UAVCompute).
    for (gp::UInt16 mip = 1u; mip < 4u; ++mip)
    {
        diffs.clear();
        const rhi::sync::SubresourceRange srcRange(
            static_cast<gp::UInt32>(mip - 1u),
            rhi::sync::SubresourceRange::kAllSubresources,
            rhi::sync::SubresourceRange::kAllSubresources
        );
        const rhi::sync::SubresourceRange dstRange(
            static_cast<gp::UInt32>(mip),
            rhi::sync::SubresourceRange::kAllSubresources,
            rhi::sync::SubresourceRange::kAllSubresources
        );

        ASSERT_EQ(
            tracker.transition(
                srcRange, rhi::sync::ResourceAccess::SRVCompute, rhi::sync::PipelineStage::Graphics, mip, diffs
            ),
            1u
        );
        ASSERT_EQ(
            tracker.transition(
                dstRange, rhi::sync::ResourceAccess::UAVCompute, rhi::sync::PipelineStage::Graphics, mip, diffs
            ),
            1u
        );
        EXPECT_EQ(diffs.size(), 2u);
        EXPECT_EQ(diffs[0u].producerPass, static_cast<gp::UInt32>(mip - 1u));
        EXPECT_EQ(diffs[1u].accessBefore, rhi::sync::ResourceAccess::Discard);
        EXPECT_EQ(diffs[1u].accessAfter, rhi::sync::ResourceAccess::UAVCompute);
    }

    EXPECT_FALSE(tracker.isUniform());

    // Pass 4: Read entire mip chain as SRVCompute -> only mip 3 needs a barrier, then merges back to uniform!
    diffs.clear();
    ASSERT_EQ(
        tracker.transition(
            rhi::sync::SubresourceRange{},
            rhi::sync::ResourceAccess::SRVCompute,
            rhi::sync::PipelineStage::Graphics,
            4u,
            diffs
        ),
        1u
    );
    ASSERT_EQ(diffs.size(), 1u);
    EXPECT_EQ(diffs[0u].subresource.mipIndex, 3u);
    EXPECT_EQ(diffs[0u].subresource.arraySlice, 0u);
    EXPECT_EQ(diffs[0u].subresource.planeSlice, 0u);
    EXPECT_EQ(diffs[0u].accessBefore, rhi::sync::ResourceAccess::UAVCompute);
    EXPECT_EQ(diffs[0u].accessAfter, rhi::sync::ResourceAccess::SRVCompute);
    EXPECT_EQ(diffs[0u].producerPass, 3u);

    // All 4 mips are now SRVCompute on Graphics -> automatically merged back to uniform fast path!
    EXPECT_TRUE(tracker.isUniform());
    EXPECT_EQ(tracker.getUniformState().access, rhi::sync::ResourceAccess::SRVCompute);

    // Pass 5: Whole-resource read is now a zero-barrier fast-path no-op.
    diffs.clear();
    EXPECT_EQ(
        tracker.transition(
            rhi::sync::SubresourceRange{},
            rhi::sync::ResourceAccess::SRVCompute,
            rhi::sync::PipelineStage::Graphics,
            5u,
            diffs
        ),
        0u
    );

    // Pass 6: Whole-resource transition emits a single collapsed whole-resource barrier.
    diffs.clear();
    ASSERT_EQ(
        tracker.transition(
            rhi::sync::SubresourceRange{},
            rhi::sync::ResourceAccess::CopySrc,
            rhi::sync::PipelineStage::Graphics,
            6u,
            diffs
        ),
        1u
    );
    EXPECT_TRUE(diffs[0u].subresource.isWholeResource());
    EXPECT_EQ(diffs[0u].accessBefore, rhi::sync::ResourceAccess::SRVCompute);
    EXPECT_EQ(diffs[0u].accessAfter, rhi::sync::ResourceAccess::CopySrc);
}

TEST(SubresourceStateTrackerTest, DepthStencilPlaneIndependenceAndMergeBack)
{
    SubresourceStateTracker tracker;
    tracker.initialize(
        SubresourceLayout::forTexture(1u, 1u, 2u),
        rhi::sync::ResourceAccess::DSVWrite,
        rhi::sync::PipelineStage::Graphics
    );
    ASSERT_TRUE(tracker.isUniform());

    const rhi::sync::SubresourceRange depthOnly(
        rhi::sync::SubresourceRange::kAllSubresources,
        rhi::sync::SubresourceRange::kAllSubresources,
        rhi::sync::SubresourceRange::kDepthPlaneSlice
    );
    const rhi::sync::SubresourceRange stencilOnly(
        rhi::sync::SubresourceRange::kAllSubresources,
        rhi::sync::SubresourceRange::kAllSubresources,
        rhi::sync::SubresourceRange::kStencilPlaneSlice
    );

    gp::Vector<SubresourceTransitionDiff> diffs;

    // Pass 1: Transition depth plane to DSVRead while keeping stencil plane in DSVWrite (e.g., light-volume culling).
    ASSERT_EQ(
        tracker.transition(
            depthOnly, rhi::sync::ResourceAccess::DSVRead, rhi::sync::PipelineStage::Graphics, 1u, diffs
        ),
        1u
    );
    EXPECT_FALSE(tracker.isUniform());
    ASSERT_EQ(diffs.size(), 1u);
    EXPECT_EQ(diffs[0u].subresource.planeSlice, rhi::sync::SubresourceRange::kDepthPlaneSlice);
    EXPECT_EQ(diffs[0u].accessBefore, rhi::sync::ResourceAccess::DSVWrite);
    EXPECT_EQ(diffs[0u].accessAfter, rhi::sync::ResourceAccess::DSVRead);

    EXPECT_EQ(
        tracker.getSubresourceState(0u, 0u, rhi::sync::SubresourceRange::kDepthPlaneSlice).access,
        rhi::sync::ResourceAccess::DSVRead
    );
    EXPECT_EQ(
        tracker.getSubresourceState(0u, 0u, rhi::sync::SubresourceRange::kStencilPlaneSlice).access,
        rhi::sync::ResourceAccess::DSVWrite
    );

    // Pass 2: Reading depth plane again is a no-op; stencil stays untouched.
    diffs.clear();
    EXPECT_EQ(
        tracker.transition(
            depthOnly, rhi::sync::ResourceAccess::DSVRead, rhi::sync::PipelineStage::Graphics, 2u, diffs
        ),
        0u
    );

    // Pass 3: Transition stencil plane to DSVRead -> both planes now match and merge back to uniform!
    diffs.clear();
    ASSERT_EQ(
        tracker.transition(
            stencilOnly, rhi::sync::ResourceAccess::DSVRead, rhi::sync::PipelineStage::Graphics, 3u, diffs
        ),
        1u
    );
    ASSERT_EQ(diffs.size(), 1u);
    EXPECT_EQ(diffs[0u].subresource.planeSlice, rhi::sync::SubresourceRange::kStencilPlaneSlice);
    EXPECT_EQ(diffs[0u].accessBefore, rhi::sync::ResourceAccess::DSVWrite);
    EXPECT_EQ(diffs[0u].accessAfter, rhi::sync::ResourceAccess::DSVRead);
    EXPECT_TRUE(tracker.isUniform());
    EXPECT_EQ(tracker.getUniformState().access, rhi::sync::ResourceAccess::DSVRead);
}

TEST(SubresourceStateTrackerTest, ArraySliceIndependenceAndCrossPipelineTransitions)
{
    SubresourceStateTracker tracker;
    tracker.initialize(
        SubresourceLayout::forTexture(1u, 4u, 1u),
        rhi::sync::ResourceAccess::DSVWrite,
        rhi::sync::PipelineStage::Graphics
    );

    gp::Vector<SubresourceTransitionDiff> diffs;

    // Transition shadow cascade slice 2 to SRVCompute on AsyncCompute queue while slices 0, 1, 3 stay DSVWrite.
    const rhi::sync::SubresourceRange slice2Range(
        rhi::sync::SubresourceRange::kAllSubresources, 2u, rhi::sync::SubresourceRange::kAllSubresources
    );
    ASSERT_EQ(
        tracker.transition(
            slice2Range, rhi::sync::ResourceAccess::SRVCompute, rhi::sync::PipelineStage::AsyncCompute, 1u, diffs
        ),
        1u
    );
    ASSERT_EQ(diffs.size(), 1u);
    EXPECT_TRUE(diffs[0u].isCrossPipeline());
    EXPECT_EQ(diffs[0u].pipelineBefore, rhi::sync::PipelineStage::Graphics);
    EXPECT_EQ(diffs[0u].pipelineAfter, rhi::sync::PipelineStage::AsyncCompute);
    EXPECT_EQ(diffs[0u].subresource.arraySlice, 2u);
    EXPECT_FALSE(tracker.isUniform());

    // Cross-pipeline read -> read back to Graphics (SRVGraphicsPixel) emits diffs for all 4 slices (3 DSVWrite + 1
    // AsyncCompute SRVCompute) and merges back to uniform!
    diffs.clear();
    ASSERT_EQ(
        tracker.transition(
            rhi::sync::SubresourceRange{},
            rhi::sync::ResourceAccess::SRVGraphicsPixel,
            rhi::sync::PipelineStage::Graphics,
            2u,
            diffs
        ),
        4u
    );
    EXPECT_TRUE(tracker.isUniform());
    EXPECT_EQ(tracker.getUniformState().access, rhi::sync::ResourceAccess::SRVGraphicsPixel);
    EXPECT_EQ(tracker.getUniformState().pipeline, rhi::sync::PipelineStage::Graphics);

    // Slice 2 specifically crossed back from AsyncCompute -> Graphics.
    bool sawSlice2CrossBack = false;
    for (const SubresourceTransitionDiff& diff: diffs)
    {
        if (diff.subresource.arraySlice == 2u)
        {
            EXPECT_TRUE(diff.isCrossPipeline());
            EXPECT_EQ(diff.pipelineBefore, rhi::sync::PipelineStage::AsyncCompute);
            EXPECT_EQ(diff.pipelineAfter, rhi::sync::PipelineStage::Graphics);
            EXPECT_EQ(diff.accessBefore, rhi::sync::ResourceAccess::SRVCompute);
            EXPECT_EQ(diff.accessAfter, rhi::sync::ResourceAccess::SRVGraphicsPixel);
            sawSlice2CrossBack = true;
        }
    }
    EXPECT_TRUE(sawSlice2CrossBack);
}

TEST(SubresourceStateTrackerTest, TransitionInfoConversionFinalStateAndMoveSemantics)
{
    SubresourceStateTracker tracker;
    tracker.initialize(
        SubresourceLayout::forTexture(2u, 1u, 1u), rhi::sync::ResourceAccess::RTV, rhi::sync::PipelineStage::Graphics
    );

    // Split tracker before moving so move transfers allocated subresource storage cleanly.
    gp::Vector<SubresourceTransitionDiff> diffs;
    const rhi::sync::SubresourceRange mip0(0u, 0u, 0u);
    ASSERT_EQ(
        tracker.transition(mip0, rhi::sync::ResourceAccess::CopySrc, rhi::sync::PipelineStage::Graphics, 0u, diffs), 1u
    );
    ASSERT_FALSE(tracker.isUniform());

    SubresourceStateTracker moved(std::move(tracker));
    EXPECT_FALSE(tracker.isInitialized());
    EXPECT_TRUE(moved.isInitialized());
    EXPECT_FALSE(moved.isUniform());
    EXPECT_EQ(moved.getSubresourceState(0u).access, rhi::sync::ResourceAccess::CopySrc);
    EXPECT_EQ(moved.getSubresourceState(1u).access, rhi::sync::ResourceAccess::RTV);

    // Transition to external final state (Present) transitions both mips and merges back to uniform.
    diffs.clear();
    ASSERT_EQ(
        moved.transitionToFinalState(rhi::sync::ResourceAccess::Present, rhi::sync::PipelineStage::Graphics, diffs), 2u
    );
    EXPECT_TRUE(moved.isUniform());

    // Verify TransitionInfo conversion helpers populate exact fields without Unknown access.
    rhi::resource::Texture* const dummyTexture = reinterpret_cast<rhi::resource::Texture*>(0x1000u);
    rhi::resource::Buffer* const dummyBuffer = reinterpret_cast<rhi::resource::Buffer*>(0x2000u);
    rhi::resource::RayTracingAccelerationStructure* const dummyBvh =
        reinterpret_cast<rhi::resource::RayTracingAccelerationStructure*>(0x3000u);

    const rhi::sync::TransitionInfo texInfo = diffs[0u].toTextureTransitionInfo(dummyTexture);
    EXPECT_EQ(texInfo.type, rhi::sync::TransitionResourceType::Texture);
    EXPECT_EQ(texInfo.texture, dummyTexture);
    EXPECT_EQ(texInfo.accessBefore, rhi::sync::ResourceAccess::CopySrc);
    EXPECT_EQ(texInfo.accessAfter, rhi::sync::ResourceAccess::Present);
    EXPECT_EQ(texInfo.mipIndex, 0u);

    const rhi::sync::TransitionInfo bufInfo = diffs[1u].toBufferTransitionInfo(dummyBuffer);
    EXPECT_EQ(bufInfo.type, rhi::sync::TransitionResourceType::Buffer);
    EXPECT_EQ(bufInfo.buffer, dummyBuffer);
    EXPECT_EQ(bufInfo.accessBefore, rhi::sync::ResourceAccess::RTV);
    EXPECT_EQ(bufInfo.accessAfter, rhi::sync::ResourceAccess::Present);

    const rhi::sync::TransitionInfo bvhInfo = diffs[1u].toBVHTransitionInfo(dummyBvh);
    EXPECT_EQ(bvhInfo.type, rhi::sync::TransitionResourceType::BVH);
    EXPECT_EQ(bvhInfo.bvh, dummyBvh);
}

}   // namespace gp::rdg::tests
