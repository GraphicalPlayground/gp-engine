// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "builder/RDGBuilder.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "memory/allocators/LinearAllocator.hpp"
#include <gtest/gtest.h>

namespace gp::rdg::tests
{

namespace
{

struct EmptyPassData
{};

/// @brief Observer state: every pass reported, and an optional pass to add from inside the callback.
struct ObserverLog
{
    gp::Vector<RDGPassHandle> observed{};
    gp::Vector<gp::UInt32> observedScopes{};
    bool addsFollowUpPass{ false };
};

RDGPassHandle addRootPass(RDGBuilder& builder, const gp::Name name) noexcept
{
    return builder.addPass<EmptyPassData>(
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

void recordPass(RDGBuilder& builder, const RDGPassHandle pass, void* const userData) noexcept
{
    ObserverLog& log = *static_cast<ObserverLog*>(userData);
    log.observed.pushBack(pass);
    const RDGPassNode* const node = builder.getPassNode(pass);
    log.observedScopes.pushBack((node != nullptr) ? node->eventScope : kInvalidEventScope);
    if (log.addsFollowUpPass)
    {
        static_cast<void>(addRootPass(builder, "FollowUp"));
    }
}

class RDGPassObserverTest : public ::testing::Test
{
protected:
    alignas(64) gp::Byte m_arenaStorage[64 * 1024]{};
    gp::memory::LinearAllocator m_arena{ m_arenaStorage, sizeof(m_arenaStorage), "RDGPassObserverTest" };
    RDGBuilder m_builder;
    ObserverLog m_log{};

    virtual void SetUp() override
    {
        m_builder.beginGraph(m_arena, 0ULL);
    }

    virtual void TearDown() override
    {
        m_builder.endGraph();
    }
};

}   // namespace

TEST_F(RDGPassObserverTest, ObserverSeesEachPassAfterItsSetup)
{
    m_builder.setPassObserver(&recordPass, &m_log);
    const RDGPassHandle first = addRootPass(m_builder, "First");
    m_builder.pushEventScope("Scoped");
    const RDGPassHandle second = addRootPass(m_builder, "Second");
    m_builder.popEventScope();

    ASSERT_EQ(m_log.observed.size(), 2u);
    EXPECT_EQ(m_log.observed[0], first);
    EXPECT_EQ(m_log.observed[1], second);
    EXPECT_EQ(m_log.observedScopes[0], kInvalidEventScope);
    EXPECT_EQ(m_log.observedScopes[1], 0u);
}

TEST_F(RDGPassObserverTest, PassesAddedByTheObserverAreRecordedButNotObserved)
{
    m_log.addsFollowUpPass = true;
    m_builder.setPassObserver(&recordPass, &m_log);

    const RDGPassHandle watched = addRootPass(m_builder, "Watched");

    ASSERT_EQ(m_log.observed.size(), 1u);
    EXPECT_EQ(m_log.observed[0], watched);
    EXPECT_EQ(m_builder.getPassCount(), 2u);
}

TEST_F(RDGPassObserverTest, NullObserverStopsNotifications)
{
    m_builder.setPassObserver(&recordPass, &m_log);
    static_cast<void>(addRootPass(m_builder, "Seen"));
    m_builder.setPassObserver(nullptr, nullptr);
    static_cast<void>(addRootPass(m_builder, "Unseen"));

    EXPECT_EQ(m_log.observed.size(), 1u);
}

TEST_F(RDGPassObserverTest, EndGraphRemovesTheObserver)
{
    m_builder.setPassObserver(&recordPass, &m_log);
    m_builder.endGraph();
    m_builder.beginGraph(m_arena, 1ULL);

    static_cast<void>(addRootPass(m_builder, "NextFrame"));

    EXPECT_TRUE(m_log.observed.isEmpty());
}

}   // namespace gp::rdg::tests
