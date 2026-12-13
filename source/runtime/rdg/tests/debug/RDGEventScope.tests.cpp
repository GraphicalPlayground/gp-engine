// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "debug/RDGEventScope.hpp"
#include "builder/RDGBuilder.hpp"
#include "diagnostics/Assert.hpp"
#include "memory/allocators/LinearAllocator.hpp"
#include "resources/TextureCreateDesc.hpp"   // IWYU pragma: keep
#include <gtest/gtest.h>

namespace gp::rdg::tests
{

namespace
{

/// @brief Redirects `GP_CHECKF` failures into a counter so misuse can be asserted without aborting the test.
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

class RDGEventScopeBuilderTest : public ::testing::Test
{
protected:
    alignas(64) gp::Byte m_arenaStorage[64 * 1024]{};
    gp::memory::LinearAllocator m_arena{ m_arenaStorage, sizeof(m_arenaStorage), "RDGEventScopeBuilderTest" };
    RDGBuilder m_builder;

    virtual void SetUp() override
    {
        m_builder.beginGraph(m_arena, 0ULL);
    }

    virtual void TearDown() override
    {
        m_builder.endGraph();
    }

    /// @brief Adds a pass that writes nothing and is kept alive by `NeverCull`.
    RDGPassHandle addRootPass(const gp::Name name) noexcept
    {
        return m_builder.addPass<EmptyPassData>(
            name,
            RDGPassFlags::Compute | RDGPassFlags::NeverCull,
            [](RDGPassBuilder&, EmptyPassData&) -> void
        {
        },
            [](const RDGPassExecutionContext&, const EmptyPassData&) -> void
        {
        }
        );
    }

    [[nodiscard]] gp::UInt32 scopeOf(const RDGPassHandle pass) const noexcept
    {
        const RDGPassNode* const node = m_builder.getPassNode(pass);
        EXPECT_NE(node, nullptr);
        return (node != nullptr) ? node->eventScope : kInvalidEventScope;
    }
};

}   // namespace

TEST(RDGEventScopeStackTest, EmptyStackHasNoCurrentScope)
{
    const RDGEventScopeStack stack{};

    EXPECT_EQ(stack.getCurrent(), kInvalidEventScope);
    EXPECT_EQ(stack.getOpenCount(), 0u);
    EXPECT_TRUE(stack.getScopes().isEmpty());
    EXPECT_EQ(stack.find(0u), nullptr);
    EXPECT_EQ(stack.find(kInvalidEventScope), nullptr);
}

TEST(RDGEventScopeStackTest, PushNestsScopesAndBuildsTheirPath)
{
    RDGEventScopeStack stack{};

    const gp::UInt32 culling = stack.push("Culling");
    const gp::UInt32 dag = stack.push("ClusterDag");
    const gp::UInt32 pass1 = stack.push("Pass1");

    EXPECT_EQ(culling, 0u);
    EXPECT_EQ(dag, 1u);
    EXPECT_EQ(pass1, 2u);
    EXPECT_EQ(stack.getCurrent(), pass1);
    EXPECT_EQ(stack.getOpenCount(), 3u);

    const RDGEventScope* const inner = stack.find(pass1);
    ASSERT_NE(inner, nullptr);
    EXPECT_STREQ(inner->name.baseCString(), "Pass1");
    EXPECT_EQ(inner->path.view(), gp::StringView("Culling/ClusterDag/Pass1"));
    EXPECT_EQ(inner->parent, dag);
    EXPECT_EQ(inner->depth, 2u);

    const RDGEventScope* const root = stack.find(culling);
    ASSERT_NE(root, nullptr);
    EXPECT_EQ(root->path.view(), gp::StringView("Culling"));
    EXPECT_EQ(root->parent, kInvalidEventScope);
    EXPECT_EQ(root->depth, 0u);
}

TEST(RDGEventScopeStackTest, PopReturnsToTheParentAndKeepsTheClosedScope)
{
    RDGEventScopeStack stack{};
    const gp::UInt32 outer = stack.push("Lighting");
    static_cast<void>(stack.push("Shadows"));

    stack.pop();
    EXPECT_EQ(stack.getCurrent(), outer);
    EXPECT_EQ(stack.getOpenCount(), 1u);

    // A sibling gets a new index: passes recorded under the closed scope keep pointing at it.
    const gp::UInt32 sibling = stack.push("Sky");
    EXPECT_EQ(sibling, 2u);
    ASSERT_EQ(stack.getScopes().size(), 3u);
    EXPECT_EQ(stack.getScopes()[1].path.view(), gp::StringView("Lighting/Shadows"));
    EXPECT_EQ(stack.getScopes()[2].path.view(), gp::StringView("Lighting/Sky"));

    stack.pop();
    stack.pop();
    EXPECT_EQ(stack.getCurrent(), kInvalidEventScope);
    EXPECT_EQ(stack.getOpenCount(), 0u);
}

TEST(RDGEventScopeStackTest, ResetForgetsEveryScope)
{
    RDGEventScopeStack stack{};
    static_cast<void>(stack.push("A"));
    static_cast<void>(stack.push("B"));

    stack.reset();

    EXPECT_EQ(stack.getCurrent(), kInvalidEventScope);
    EXPECT_EQ(stack.getOpenCount(), 0u);
    EXPECT_TRUE(stack.getScopes().isEmpty());
    EXPECT_EQ(stack.push("C"), 0u);
}

TEST(RDGEventScopeStackTest, MisuseAssertsAndLeavesTheStackUsable)
{
    const ScopedAssertCapture capture{};
    RDGEventScopeStack stack{};

    stack.pop();
    EXPECT_EQ(ScopedAssertCapture::s_hitCount, 1u);
    EXPECT_EQ(stack.getCurrent(), kInvalidEventScope);

    static_cast<void>(stack.push(gp::Name()));
    EXPECT_EQ(ScopedAssertCapture::s_hitCount, 2u);
}

TEST_F(RDGEventScopeBuilderTest, PassesRecordTheInnermostOpenScope)
{
    const RDGPassHandle outside = addRootPass("Outside");
    m_builder.pushEventScope("Frame");
    const RDGPassHandle inFrame = addRootPass("InFrame");
    m_builder.pushEventScope("Post");
    const RDGPassHandle inPost = addRootPass("InPost");
    m_builder.popEventScope();
    const RDGPassHandle backInFrame = addRootPass("BackInFrame");
    m_builder.popEventScope();

    EXPECT_EQ(scopeOf(outside), kInvalidEventScope);
    EXPECT_EQ(scopeOf(inFrame), 0u);
    EXPECT_EQ(scopeOf(inPost), 1u);
    EXPECT_EQ(scopeOf(backInFrame), 0u);
    EXPECT_EQ(m_builder.getEventScopes().getOpenCount(), 0u);
    EXPECT_EQ(m_builder.getEventScopes().getScopes().size(), 2u);
}

TEST_F(RDGEventScopeBuilderTest, GuardMacroClosesTheScopeAtTheEndOfTheBlock)
{
    RDGPassHandle inner{};
    {
        GP_RDG_EVENT_SCOPE(m_builder, "Geometry");
        {
            GP_RDG_EVENT_SCOPE(m_builder, "BasePass");
            EXPECT_EQ(m_builder.getEventScopes().getOpenCount(), 2u);
            inner = addRootPass("Opaque");
        }
        EXPECT_EQ(m_builder.getEventScopes().getOpenCount(), 1u);
    }
    EXPECT_EQ(m_builder.getEventScopes().getOpenCount(), 0u);

    const RDGEventScope* const scope = m_builder.getEventScopes().find(scopeOf(inner));
    ASSERT_NE(scope, nullptr);
    EXPECT_EQ(scope->path.view(), gp::StringView("Geometry/BasePass"));
}

TEST_F(RDGEventScopeBuilderTest, GuardOpensAndClosesOneScope)
{
    {
        const RDGEventScopeGuard guard(m_builder, "Explicit");
        EXPECT_EQ(m_builder.getEventScopes().getCurrent(), 0u);
    }
    EXPECT_EQ(m_builder.getEventScopes().getCurrent(), kInvalidEventScope);
}

TEST_F(RDGEventScopeBuilderTest, CompileBindsTheScopesToTheCompiledGraph)
{
    {
        GP_RDG_EVENT_SCOPE(m_builder, "Culling");
        static_cast<void>(addRootPass("Cull"));
    }

    ASSERT_TRUE(m_builder.compile().isSuccess());

    const RDGCompiledGraph& graph = m_builder.getCompiledGraph();
    ASSERT_EQ(graph.eventScopeCount, 1u);
    ASSERT_NE(graph.eventScopes, nullptr);
    EXPECT_EQ(graph.eventScopes[0].path.view(), gp::StringView("Culling"));
}

TEST_F(RDGEventScopeBuilderTest, CompileWithAnOpenScopeAsserts)
{
    const ScopedAssertCapture capture{};
    m_builder.pushEventScope("NeverClosed");
    static_cast<void>(addRootPass("Work"));

    static_cast<void>(m_builder.compile());

    EXPECT_EQ(ScopedAssertCapture::s_hitCount, 1u);
    m_builder.popEventScope();
}

TEST_F(RDGEventScopeBuilderTest, PushingFromAPassSetupAsserts)
{
    const ScopedAssertCapture capture{};
    static_cast<void>(m_builder.addPass<EmptyPassData>(
        "Setup",
        RDGPassFlags::Compute | RDGPassFlags::NeverCull,
        [this](RDGPassBuilder&, EmptyPassData&) -> void
    {
        m_builder.pushEventScope("Inside");
        m_builder.popEventScope();
    },
        [](const RDGPassExecutionContext&, const EmptyPassData&) -> void
    {
    }
    ));

    EXPECT_EQ(ScopedAssertCapture::s_hitCount, 1u);
}

TEST_F(RDGEventScopeBuilderTest, ScopesOutliveEndGraphUntilTheNextGraph)
{
    m_builder.pushEventScope("Kept");
    m_builder.popEventScope();

    m_builder.endGraph();
    EXPECT_EQ(m_builder.getEventScopes().getScopes().size(), 1u);

    m_builder.beginGraph(m_arena, 1ULL);
    EXPECT_TRUE(m_builder.getEventScopes().getScopes().isEmpty());
}

}   // namespace gp::rdg::tests
