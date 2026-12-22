// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "debug/RDGGraphSnapshot.hpp"
#include "builder/RDGBuilder.hpp"
#include "debug/RDGDebugDumper.hpp"
#include "memory/allocators/LinearAllocator.hpp"
#include "resources/TextureCreateDesc.hpp"
#include <gtest/gtest.h>

namespace gp::rdg::tests
{

namespace
{

struct EmptyPassData
{};

[[nodiscard]] RDGSnapshotPass makeTimedPass(
    const gp::UInt32 scope, const gp::Float32 beginMilliseconds, const gp::Float32 endMilliseconds
) noexcept
{
    RDGSnapshotPass pass{};
    pass.eventScope = scope;
    pass.gpuBeginMilliseconds = beginMilliseconds;
    pass.gpuEndMilliseconds = endMilliseconds;
    pass.gpuMilliseconds = endMilliseconds - beginMilliseconds;
    return pass;
}

[[nodiscard]] RDGSnapshotScope makeScope(const gp::UInt32 parent) noexcept
{
    RDGSnapshotScope scope{};
    scope.scope.parent = parent;
    return scope;
}

/// @brief Returns the snapshot index of the pass called `name`.
[[nodiscard]] gp::UInt32 findPass(const RDGGraphSnapshot& snapshot, const char* const name) noexcept
{
    for (gp::UInt32 index = 0u; index < snapshot.passes.size(); ++index)
    {
        if (gp::StringView(snapshot.passes[index].name.baseCString()) == gp::StringView(name))
        {
            return index;
        }
    }
    ADD_FAILURE() << "No pass named " << name;
    return 0u;
}

class RDGGraphSnapshotBuilderTest : public ::testing::Test
{
protected:
    alignas(64) gp::Byte m_arenaStorage[64 * 1024]{};
    gp::memory::LinearAllocator m_arena{ m_arenaStorage, sizeof(m_arenaStorage), "RDGGraphSnapshotBuilderTest" };
    RDGBuilder m_builder;

    virtual void SetUp() override
    {
        m_builder.beginGraph(m_arena, 0ULL);
    }

    virtual void TearDown() override
    {
        m_builder.endGraph();
    }

    /// @brief Adds a compute pass that optionally reads `read` and writes `write`.
    void addTexturePass(
        const gp::Name name,
        const RDGTextureHandle read,
        const RDGTextureHandle write,
        const RDGPassFlags extraFlags = RDGPassFlags::None
    ) noexcept
    {
        static_cast<void>(m_builder.addPass<EmptyPassData>(
            name,
            RDGPassFlags::Compute | extraFlags,
            [read, write](RDGPassBuilder& builder, EmptyPassData&) -> void
        {
            if (read.isValid())
            {
                EXPECT_TRUE(builder.readTexture(read, rhi::sync::ResourceAccess::SRVCompute));
            }
            if (write.isValid())
            {
                EXPECT_TRUE(builder.writeTexture(write));
            }
        },
            [](const RDGPassExecutionContext&, const EmptyPassData&) -> void
        {
        }
        ));
    }

    [[nodiscard]] RDGTextureHandle createTexture(const char* const name) noexcept
    {
        return m_builder.createTexture(
            name, rhi::resource::TextureCreateDesc::create2D(name, 8, 8, rhi::PixelFormat::R8G8B8A8_UNorm)
        );
    }
};

}   // namespace

TEST(RDGGraphSnapshotTest, PassTimingsMatchRepeatedNamesByOccurrence)
{
    RDGGraphSnapshot snapshot{};
    for (const char* const name: { "Blur", "Copy", "Blur", "Blur", "Culled" })
    {
        RDGSnapshotPass pass{};
        pass.name = gp::Name(name);
        snapshot.passes.pushBack(pass);
    }
    snapshot.livePassCount = 4u;

    // The timed frame had one blur less and a pass that is gone now.
    const RDGPassTiming timings[] = {
        { .name = "Gone", .milliseconds = 9.0f },
        { .name = "Blur", .milliseconds = 1.0f, .beginMilliseconds = 0.5f, .endMilliseconds = 1.5f },
        { .name = "Blur", .milliseconds = 2.0f },
        { .name = "Copy", .milliseconds = 3.0f },
        { .name = "Culled", .milliseconds = 4.0f },
    };
    applySnapshotPassTimings(snapshot, gp::ConstVectorView<RDGPassTiming>(timings, 5u));

    EXPECT_FLOAT_EQ(snapshot.passes[0].gpuMilliseconds, 1.0f);
    EXPECT_FLOAT_EQ(snapshot.passes[0].gpuBeginMilliseconds, 0.5f);
    EXPECT_FLOAT_EQ(snapshot.passes[0].gpuEndMilliseconds, 1.5f);
    EXPECT_FLOAT_EQ(snapshot.passes[1].gpuMilliseconds, 3.0f);
    EXPECT_FLOAT_EQ(snapshot.passes[2].gpuMilliseconds, 2.0f);
    EXPECT_LT(snapshot.passes[3].gpuMilliseconds, 0.0f);
    EXPECT_LT(snapshot.passes[4].gpuMilliseconds, 0.0f);
}

TEST(RDGGraphSnapshotTest, ScopeTimingSpansItsPassesAndItsChildren)
{
    RDGGraphSnapshot snapshot{};
    snapshot.scopes.pushBack(makeScope(kInvalidEventScope));   // 0: Frame
    snapshot.scopes.pushBack(makeScope(0u));                   // 1: Frame/Culling
    snapshot.scopes.pushBack(makeScope(0u));                   // 2: Frame/Post (no timed pass)
    snapshot.passes.pushBack(makeTimedPass(1u, 1.0f, 2.0f));
    snapshot.passes.pushBack(makeTimedPass(1u, 3.0f, 5.0f));
    snapshot.passes.pushBack(makeTimedPass(0u, 6.0f, 7.5f));
    snapshot.passes.pushBack(makeTimedPass(kInvalidEventScope, 0.0f, 9.0f));
    snapshot.passes.pushBack(makeTimedPass(2u, -1.0f, -1.0f));

    resolveSnapshotScopeTimings(snapshot);

    EXPECT_FLOAT_EQ(snapshot.scopes[1].gpuBeginMilliseconds, 1.0f);
    EXPECT_FLOAT_EQ(snapshot.scopes[1].gpuEndMilliseconds, 5.0f);
    EXPECT_FLOAT_EQ(snapshot.scopes[1].gpuMilliseconds, 4.0f);
    EXPECT_FLOAT_EQ(snapshot.scopes[0].gpuBeginMilliseconds, 1.0f);
    EXPECT_FLOAT_EQ(snapshot.scopes[0].gpuEndMilliseconds, 7.5f);
    EXPECT_FLOAT_EQ(snapshot.scopes[0].gpuMilliseconds, 6.5f);
    EXPECT_LT(snapshot.scopes[2].gpuMilliseconds, 0.0f);
    EXPECT_LT(snapshot.scopes[2].gpuBeginMilliseconds, 0.0f);
}

TEST(RDGGraphSnapshotTest, ScopeTimingIsRecomputedFromScratch)
{
    RDGGraphSnapshot snapshot{};
    snapshot.scopes.pushBack(makeScope(kInvalidEventScope));
    snapshot.passes.pushBack(makeTimedPass(0u, 2.0f, 4.0f));
    resolveSnapshotScopeTimings(snapshot);

    snapshot.passes[0] = makeTimedPass(0u, -1.0f, -1.0f);
    resolveSnapshotScopeTimings(snapshot);

    EXPECT_LT(snapshot.scopes[0].gpuMilliseconds, 0.0f);
}

TEST_F(RDGGraphSnapshotBuilderTest, CaptureCopiesScopesAndPassDeclarationOrder)
{
    const RDGTextureHandle texture = createTexture("Color");
    {
        GP_RDG_EVENT_SCOPE(m_builder, "Frame");
        addTexturePass("Write", {}, texture);
        {
            GP_RDG_EVENT_SCOPE(m_builder, "Post");
            addTexturePass("Read", texture, {}, RDGPassFlags::NeverCull);
        }
    }
    ASSERT_TRUE(m_builder.compile().isSuccess());

    RDGGraphSnapshot snapshot{};
    RDGDebugDumper::captureSnapshot(m_builder, 3u, snapshot);

    ASSERT_EQ(snapshot.scopes.size(), 2u);
    EXPECT_EQ(snapshot.scopes[1].scope.path.view(), gp::StringView("Frame/Post"));
    EXPECT_LT(snapshot.scopes[1].gpuMilliseconds, 0.0f);

    const RDGSnapshotPass& write = snapshot.passes[findPass(snapshot, "Write")];
    const RDGSnapshotPass& read = snapshot.passes[findPass(snapshot, "Read")];
    EXPECT_EQ(write.declarationIndex, 0u);
    EXPECT_EQ(read.declarationIndex, 1u);
    EXPECT_EQ(write.eventScope, 0u);
    EXPECT_EQ(read.eventScope, 1u);
}

TEST_F(RDGGraphSnapshotBuilderTest, TextureVersionCountsWritersInDeclarationOrder)
{
    const RDGTextureHandle color = createTexture("Color");
    const RDGTextureHandle other = createTexture("Other");
    addTexturePass("Clear", {}, color);
    addTexturePass("Unrelated", {}, other, RDGPassFlags::NeverCull);
    addTexturePass("Draw", {}, color);
    addTexturePass("Present", color, {}, RDGPassFlags::NeverCull);
    ASSERT_TRUE(m_builder.compile().isSuccess());

    RDGGraphSnapshot snapshot{};
    RDGDebugDumper::captureSnapshot(m_builder, 0u, snapshot);
    const gp::UInt32 colorIndex = color.getIndex();

    EXPECT_EQ(findSnapshotTextureVersion(snapshot, findPass(snapshot, "Clear"), colorIndex), 1u);
    EXPECT_EQ(findSnapshotTextureVersion(snapshot, findPass(snapshot, "Draw"), colorIndex), 2u);
    EXPECT_EQ(findSnapshotTextureVersion(snapshot, findPass(snapshot, "Present"), colorIndex), 0u);
    EXPECT_EQ(findSnapshotTextureVersion(snapshot, findPass(snapshot, "Unrelated"), colorIndex), 0u);
    EXPECT_EQ(findSnapshotTextureVersion(snapshot, 99u, colorIndex), 0u);
}

}   // namespace gp::rdg::tests
