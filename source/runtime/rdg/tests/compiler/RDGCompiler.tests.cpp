// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "compiler/RDGCompiler.hpp"
#include "builder/RDGBuilder.hpp"
#include "diagnostics/Assert.hpp"
#include "memory/allocators/LinearAllocator.hpp"
#include "resources/TextureCreateDesc.hpp"
#include <gtest/gtest.h>

namespace gp::rdg::tests
{

namespace
{

using rhi::command::RenderTargetLoadAction;
using rhi::command::RenderTargetStoreAction;
using rhi::sync::ResourceAccess;
using rhi::sync::SubresourceRange;

/// @brief Redirects `GP_CHECKF` failures into a counter so rejected declarations do not abort the test.
struct ScopedAssertCapture final
{
    static inline gp::UInt32 s_hitCount{ 0u };

    gp::diagnostics::AssertHandlerFn m_previous{ nullptr };

    ScopedAssertCapture() noexcept
    {
        s_hitCount = 0u;
        m_previous = gp::diagnostics::setAssertHandler(&ScopedAssertCapture::handleAssert);
    }

    ~ScopedAssertCapture() noexcept
    {
        static_cast<void>(gp::diagnostics::setAssertHandler(m_previous));
    }

    static gp::diagnostics::AssertAction handleAssert(const gp::diagnostics::AssertContext&) noexcept
    {
        ++s_hitCount;
        return gp::diagnostics::AssertAction::Continue;
    }
};

struct EmptyPassData
{};

const auto kNoopExecute = [](const RDGPassExecutionContext&, const EmptyPassData&) -> void
{
};

[[nodiscard]] rhi::resource::TextureDesc makeTextureDesc(const gp::UInt8 numMips = 1u) noexcept
{
    rhi::resource::TextureDesc desc =
        rhi::resource::TextureCreateDesc::create2D("Texture", 64, 64, rhi::PixelFormat::R8G8B8A8_UNorm);
    desc.numMips = numMips;
    return desc;
}

class RDGCompilerTest : public ::testing::Test
{
protected:
    alignas(64) gp::Byte m_arenaStorage[256 * 1024]{};
    gp::memory::LinearAllocator m_arena{ m_arenaStorage, sizeof(m_arenaStorage), "RDGCompilerTest" };
    RDGBuilder m_builder;

    virtual void SetUp() override
    {
        m_builder.beginGraph(m_arena, 1ULL);
    }

    virtual void TearDown() override
    {
        m_builder.endGraph();
    }

    /// @brief Adds a compute pass reading `reads` and writing `writes` (invalid handles are skipped).
    RDGPassHandle addComputePass(
        const gp::Name name,
        const RDGTextureHandle read0,
        const RDGTextureHandle write0,
        const RDGPassFlags extraFlags = RDGPassFlags::None,
        const RDGTextureHandle read1 = {}
    ) noexcept
    {
        return m_builder.addPass<EmptyPassData>(
            name,
            RDGPassFlags::Compute | extraFlags,
            [read0, read1, write0](RDGPassBuilder& builder, EmptyPassData&) -> void
        {
            if (read0.isValid())
            {
                EXPECT_TRUE(builder.readTexture(read0, ResourceAccess::SRVCompute));
            }
            if (read1.isValid())
            {
                EXPECT_TRUE(builder.readTexture(read1, ResourceAccess::SRVCompute));
            }
            if (write0.isValid())
            {
                EXPECT_TRUE(builder.writeTexture(write0));
            }
        },
            kNoopExecute
        );
    }

    [[nodiscard]] const RDGPassNode& node(const RDGPassHandle pass) const noexcept
    {
        const RDGPassNode* const result = m_builder.getPassNode(pass);
        EXPECT_NE(result, nullptr);
        return *result;
    }
};

}   // namespace

TEST_F(RDGCompilerTest, LinearChainSchedulesInOrderWithIncreasingWaves)
{
    const RDGTextureHandle t0 = m_builder.createTexture("T0", makeTextureDesc());
    const RDGTextureHandle t1 = m_builder.createTexture("T1", makeTextureDesc());

    const RDGPassHandle a = addComputePass("A", {}, t0);
    const RDGPassHandle b = addComputePass("B", t0, t1);
    const RDGPassHandle c = addComputePass("C", t1, {}, RDGPassFlags::NeverCull);

    const RDGCompileResult result = m_builder.compile();
    ASSERT_EQ(result.status, RDGCompileStatus::Success);
    EXPECT_EQ(result.totalPassCount, 3u);
    EXPECT_EQ(result.livePassCount, 3u);
    EXPECT_EQ(result.culledPassCount, 0u);
    EXPECT_EQ(result.waveCount, 3u);

    EXPECT_EQ(node(a).compiledOrder, 0u);
    EXPECT_EQ(node(b).compiledOrder, 1u);
    EXPECT_EQ(node(c).compiledOrder, 2u);
    EXPECT_EQ(node(a).waveLevel, 0u);
    EXPECT_EQ(node(b).waveLevel, 1u);
    EXPECT_EQ(node(c).waveLevel, 2u);

    const RDGCompiledGraph& graph = m_builder.getCompiledGraph();
    ASSERT_EQ(graph.livePassCount, 3u);
    EXPECT_EQ(graph.edgeCount, 2u);
    EXPECT_EQ(graph.passOrder[0], a.getIndex());
    EXPECT_EQ(graph.passOrder[1], b.getIndex());
    EXPECT_EQ(graph.passOrder[2], c.getIndex());

    const gp::ConstVectorView<gp::UInt32> aDependents = m_builder.getPassDependents(a);
    ASSERT_EQ(aDependents.size(), 1u);
    EXPECT_EQ(aDependents[0], b.getIndex());
    EXPECT_TRUE(m_builder.getPassDependents(c).isEmpty());
    EXPECT_EQ(node(c).prereqCount, 1u);
}

TEST_F(RDGCompilerTest, DiamondDagSharesMiddleWave)
{
    const RDGTextureHandle t0 = m_builder.createTexture("T0", makeTextureDesc());
    const RDGTextureHandle t1 = m_builder.createTexture("T1", makeTextureDesc());
    const RDGTextureHandle t2 = m_builder.createTexture("T2", makeTextureDesc());

    const RDGPassHandle a = addComputePass("A", {}, t0);
    const RDGPassHandle b = addComputePass("B", t0, t1);
    const RDGPassHandle c = addComputePass("C", t0, t2);
    const RDGPassHandle d = addComputePass("D", t1, {}, RDGPassFlags::NeverCull, t2);

    const RDGCompileResult result = m_builder.compile();
    ASSERT_EQ(result.status, RDGCompileStatus::Success);
    EXPECT_EQ(result.livePassCount, 4u);
    EXPECT_EQ(result.waveCount, 3u);

    EXPECT_EQ(node(a).waveLevel, 0u);
    EXPECT_EQ(node(b).waveLevel, 1u);
    EXPECT_EQ(node(c).waveLevel, 1u);
    EXPECT_EQ(node(d).waveLevel, 2u);

    // Declaration order breaks the B/C tie deterministically.
    EXPECT_EQ(node(b).compiledOrder, 1u);
    EXPECT_EQ(node(c).compiledOrder, 2u);
    EXPECT_EQ(node(d).compiledOrder, 3u);
    EXPECT_EQ(node(a).csrEdgeCount, 2u);
    EXPECT_EQ(node(d).prereqCount, 2u);
    EXPECT_EQ(m_builder.getCompiledGraph().edgeCount, 4u);
}

TEST_F(RDGCompilerTest, DeadBranchesAreCulledTransitively)
{
    const RDGTextureHandle t0 = m_builder.createTexture("T0", makeTextureDesc());
    const RDGTextureHandle t1 = m_builder.createTexture("T1", makeTextureDesc());
    const RDGTextureHandle t2 = m_builder.createTexture("T2", makeTextureDesc());
    const RDGTextureHandle t3 = m_builder.createTexture("T3", makeTextureDesc());

    const RDGPassHandle a = addComputePass("A", {}, t0);
    const RDGPassHandle deadReader = addComputePass("DeadReader", t0, t1);
    const RDGPassHandle sink = addComputePass("Sink", t0, {}, RDGPassFlags::NeverCull);
    const RDGPassHandle deadHead = addComputePass("DeadHead", {}, t2);
    const RDGPassHandle deadTail = addComputePass("DeadTail", t2, t3);

    const RDGCompileResult result = m_builder.compile();
    ASSERT_EQ(result.status, RDGCompileStatus::Success);
    EXPECT_EQ(result.livePassCount, 2u);
    EXPECT_EQ(result.culledPassCount, 3u);

    EXPECT_TRUE(node(a).isLive());
    EXPECT_TRUE(node(sink).isLive());
    EXPECT_FALSE(node(deadReader).isLive());
    EXPECT_FALSE(node(deadHead).isLive());
    EXPECT_FALSE(node(deadTail).isLive());
    EXPECT_EQ(node(deadHead).refCount, 0u);
    EXPECT_EQ(node(a).refCount, 1u);   // only the live sink consumes A

    const gp::ConstVectorView<gp::UInt32> aDependents = m_builder.getPassDependents(a);
    ASSERT_EQ(aDependents.size(), 1u);
    EXPECT_EQ(aDependents[0], sink.getIndex());
    EXPECT_TRUE(m_builder.getPassDependents(deadReader).isEmpty());
}

TEST_F(RDGCompilerTest, CullingRootsSurviveWithoutConsumers)
{
    const RDGTextureHandle scratch = m_builder.createTexture("Scratch", makeTextureDesc());
    const RDGTextureHandle history = m_builder.createTexture("History", makeTextureDesc());
    RDGPooledTextureHandle pooledHistory{};
    m_builder.queueTextureExtraction(history, &pooledHistory);

    const RDGPassHandle sideEffect = addComputePass("SideEffect", {}, {}, RDGPassFlags::NeverCull);
    const RDGPassHandle readback = addComputePass("Readback", {}, scratch, RDGPassFlags::Readback);
    const RDGPassHandle extracted = addComputePass("Extracted", {}, history);
    const RDGPassHandle unused = addComputePass("Unused", {}, {});

    const RDGCompileResult result = m_builder.compile();
    ASSERT_EQ(result.status, RDGCompileStatus::Success);
    EXPECT_EQ(result.livePassCount, 3u);
    EXPECT_EQ(result.waveCount, 1u);
    EXPECT_TRUE(node(sideEffect).isLive());
    EXPECT_TRUE(node(readback).isLive());
    EXPECT_TRUE(node(extracted).isLive());
    EXPECT_FALSE(node(unused).isLive());
}

TEST_F(RDGCompilerTest, GraphWithoutRootsIsEmpty)
{
    const RDGTextureHandle t0 = m_builder.createTexture("T0", makeTextureDesc());
    const RDGPassHandle a = addComputePass("A", {}, t0);
    static_cast<void>(addComputePass("B", t0, {}));

    const RDGCompileResult result = m_builder.compile();
    EXPECT_EQ(result.status, RDGCompileStatus::EmptyGraph);
    EXPECT_TRUE(result.isSuccess());
    EXPECT_EQ(result.livePassCount, 0u);
    EXPECT_EQ(result.culledPassCount, 2u);
    EXPECT_FALSE(node(a).isLive());
}

TEST_F(RDGCompilerTest, WriteAfterReadOrdersWithoutKeepingReaderAlive)
{
    const RDGTextureHandle t0 = m_builder.createTexture("T0", makeTextureDesc());

    const RDGPassHandle a = addComputePass("A", {}, t0);
    const RDGPassHandle reader = addComputePass("Reader", t0, {});
    const RDGPassHandle overwrite = addComputePass("Overwrite", {}, t0, RDGPassFlags::NeverCull);

    RDGCompileResult result = m_builder.compile();
    ASSERT_EQ(result.status, RDGCompileStatus::Success);
    EXPECT_FALSE(node(reader).isLive());   // WAR is ordering-only
    EXPECT_TRUE(node(a).isLive());         // WAW keeps the previous contents' producer
    EXPECT_EQ(result.livePassCount, 2u);

    // Recompiling after making the reader a root adds the WAR ordering edge Reader -> Overwrite.
    m_builder.endGraph();
    m_arena.reset();
    m_builder.beginGraph(m_arena, 2ULL);
    const RDGTextureHandle t1 = m_builder.createTexture("T1", makeTextureDesc());
    static_cast<void>(addComputePass("A", {}, t1));
    const RDGPassHandle liveReader = addComputePass("Reader", t1, {}, RDGPassFlags::NeverCull);
    const RDGPassHandle writer = addComputePass("Overwrite", {}, t1, RDGPassFlags::NeverCull);

    result = m_builder.compile();
    ASSERT_EQ(result.status, RDGCompileStatus::Success);
    const gp::ConstVectorView<gp::UInt32> readerDependents = m_builder.getPassDependents(liveReader);
    ASSERT_EQ(readerDependents.size(), 1u);
    EXPECT_EQ(readerDependents[0], writer.getIndex());
    EXPECT_EQ(node(writer).waveLevel, 2u);
}

TEST_F(RDGCompilerTest, DisjointSubresourcesDoNotDepend)
{
    const RDGTextureHandle mips = m_builder.createTexture("Mips", makeTextureDesc(2u));

    const RDGPassHandle writeMip0 = m_builder.addPass<EmptyPassData>(
        "WriteMip0",
        RDGPassFlags::Compute,
        [mips](RDGPassBuilder& builder, EmptyPassData&) -> void
    {
        EXPECT_TRUE(builder.writeTexture(mips, ResourceAccess::UAVCompute, SubresourceRange(0u, 0u, 0u)));
    },
        kNoopExecute
    );
    const RDGPassHandle writeMip1 = m_builder.addPass<EmptyPassData>(
        "WriteMip1",
        RDGPassFlags::Compute,
        [mips](RDGPassBuilder& builder, EmptyPassData&) -> void
    {
        EXPECT_TRUE(builder.writeTexture(mips, ResourceAccess::UAVCompute, SubresourceRange(1u, 0u, 0u)));
    },
        kNoopExecute
    );
    const RDGPassHandle readMip1 = m_builder.addPass<EmptyPassData>(
        "ReadMip1",
        RDGPassFlags::Compute | RDGPassFlags::NeverCull,
        [mips](RDGPassBuilder& builder, EmptyPassData&) -> void
    {
        EXPECT_TRUE(builder.readTexture(mips, ResourceAccess::SRVCompute, SubresourceRange(1u, 0u, 0u)));
    },
        kNoopExecute
    );

    const RDGCompileResult result = m_builder.compile();
    ASSERT_EQ(result.status, RDGCompileStatus::Success);
    EXPECT_FALSE(node(writeMip0).isLive());
    EXPECT_TRUE(node(writeMip1).isLive());
    EXPECT_EQ(node(readMip1).prereqCount, 1u);
    EXPECT_EQ(result.livePassCount, 2u);
}

TEST_F(RDGCompilerTest, ParallelEdgesBetweenSamePassesAreDeduplicated)
{
    const RDGTextureHandle t0 = m_builder.createTexture("T0", makeTextureDesc());
    const RDGTextureHandle t1 = m_builder.createTexture("T1", makeTextureDesc());

    const RDGPassHandle producer = m_builder.addPass<EmptyPassData>(
        "Producer",
        RDGPassFlags::Compute,
        [t0, t1](RDGPassBuilder& builder, EmptyPassData&) -> void
    {
        EXPECT_TRUE(builder.writeTexture(t0));
        EXPECT_TRUE(builder.writeTexture(t1));
    },
        kNoopExecute
    );
    const RDGPassHandle consumer = addComputePass("Consumer", t0, {}, RDGPassFlags::NeverCull, t1);

    const RDGCompileResult result = m_builder.compile();
    ASSERT_EQ(result.status, RDGCompileStatus::Success);
    EXPECT_EQ(node(producer).csrEdgeCount, 1u);
    EXPECT_EQ(node(consumer).prereqCount, 1u);
    EXPECT_EQ(m_builder.getCompiledGraph().edgeCount, 1u);
}

TEST_F(RDGCompilerTest, FanOutBeyondThirtyTwoDependentsIsUncapped)
{
    constexpr gp::UInt32 kConsumerCount = 40u;
    const RDGTextureHandle t0 = m_builder.createTexture("T0", makeTextureDesc());
    const RDGPassHandle producer = addComputePass("Producer", {}, t0);
    for (gp::UInt32 i = 0u; i < kConsumerCount; ++i)
    {
        ASSERT_TRUE(addComputePass("Consumer", t0, {}, RDGPassFlags::NeverCull).isValid());
    }

    const RDGCompileResult result = m_builder.compile();
    ASSERT_EQ(result.status, RDGCompileStatus::Success);
    EXPECT_EQ(result.livePassCount, kConsumerCount + 1u);
    EXPECT_EQ(result.waveCount, 2u);
    EXPECT_EQ(node(producer).refCount, kConsumerCount);

    const gp::ConstVectorView<gp::UInt32> dependents = m_builder.getPassDependents(producer);
    ASSERT_EQ(dependents.size(), kConsumerCount);
    for (gp::UInt32 i = 0u; i < kConsumerCount; ++i)
    {
        EXPECT_EQ(dependents[i], producer.getIndex() + 1u + i);
    }
}

TEST_F(RDGCompilerTest, RejectedDeclarationFailsValidation)
{
    const RDGTextureHandle t0 = m_builder.createTexture("T0", makeTextureDesc());
    {
        ScopedAssertCapture capture;
        static_cast<void>(m_builder.addPass<EmptyPassData>(
            "NotRaster",
            RDGPassFlags::Compute | RDGPassFlags::NeverCull,
            [t0](RDGPassBuilder& builder, EmptyPassData&) -> void
        {
            EXPECT_FALSE(
                builder.writeRenderTarget(0u, t0, RenderTargetLoadAction::Clear, RenderTargetStoreAction::Store)
            );
        },
            kNoopExecute
        ));
        EXPECT_GT(ScopedAssertCapture::s_hitCount, 0u);
    }

    const RDGCompileResult result = m_builder.compile();
    EXPECT_EQ(result.status, RDGCompileStatus::ValidationFailed);
    EXPECT_FALSE(result.isSuccess());
}

TEST_F(RDGCompilerTest, ScheduleGraphRejectsCycles)
{
    RDGPassNode passes[3]{};
    passes[0].refCount = 1u;   // root keeps the cycle from being culled
    const RDGDependencyEdge edges[] = {
        { 0u, 1u, true },
        { 1u, 2u, true },
        { 2u, 0u, true },
    };

    RDGCompiledGraph graph{};
    const RDGCompileStatus status =
        scheduleGraph(passes, 3u, gp::ConstVectorView<RDGDependencyEdge>(edges, 3u), m_arena, graph);
    EXPECT_EQ(status, RDGCompileStatus::CycleDetected);
    EXPECT_EQ(graph.livePassCount, 0u);
    EXPECT_EQ(graph.passOrder, nullptr);
    for (const RDGPassNode& pass: passes)
    {
        EXPECT_FALSE(pass.isLive());
    }

    RDGPassNode selfLoop[1]{};
    selfLoop[0].refCount = 1u;
    const RDGDependencyEdge selfEdge[] = {
        { 0u, 0u, false }
    };
    EXPECT_EQ(
        scheduleGraph(selfLoop, 1u, gp::ConstVectorView<RDGDependencyEdge>(selfEdge, 1u), m_arena, graph),
        RDGCompileStatus::CycleDetected
    );
}

TEST_F(RDGCompilerTest, ScheduleGraphRejectsOutOfRangeEdges)
{
    RDGPassNode passes[2]{};
    const RDGDependencyEdge edges[] = {
        { 0u, 5u, true }
    };
    RDGCompiledGraph graph{};
    EXPECT_EQ(
        scheduleGraph(passes, 2u, gp::ConstVectorView<RDGDependencyEdge>(edges, 1u), m_arena, graph),
        RDGCompileStatus::InvalidHandle
    );
}

}   // namespace gp::rdg::tests
