// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "debug/RDGDebugDumper.hpp"
#include "builder/RDGBuilder.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "console/ConsoleEnums.hpp"
#include "console/IConsoleManager.hpp"
#include "containers/strings/String.hpp"
#include "core/ResourceDeletionQueue.hpp"
#include "debug/RDGGraphSnapshot.hpp"
#include "device/DynamicRHI.hpp"
#include "device/IDynamicRHIModule.hpp"
#include "device/RHIGlobals.hpp"
#include "device/RHIModuleDiscovery.hpp"
#include "diagnostics/Breadcrumbs.hpp"
#include "memory/allocators/LinearAllocator.hpp"
#include "modules/ModuleManager.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "resources/RDGResourcePool.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "validation/ValidationRHI.hpp"
#include "validation/ValidationTypes.hpp"
#include <gtest/gtest.h>

namespace gp::rdg::tests
{

namespace
{

struct EmptyPassData
{};

/// @brief Structural JSON check: balanced containers outside strings, valid escapes, no trailing commas.
/// @param[in] text JSON text.
/// @return True if the structure is well formed.
[[nodiscard]] bool isStructurallyValidJson(const gp::String& text) noexcept
{
    gp::String stack{};
    bool isInString = false;
    char previous = '\0';
    for (gp::USize index = 0u; index < text.size(); ++index)
    {
        const char ch = text[index];
        if (isInString)
        {
            if (ch == '\\')
            {
                const char next = index + 1u < text.size() ? text[index + 1u] : '\0';
                if (next != '"' && next != '\\' && next != 'n' && next != '/' && next != 't')
                {
                    return false;
                }
                ++index;
            }
            else if (ch == '"')
            {
                isInString = false;
            }
            else if (ch == '\n')
            {
                return false;
            }
            continue;
        }
        if (ch == ' ' || ch == '\n' || ch == '\t' || ch == '\r')
        {
            continue;
        }
        if (ch == '"')
        {
            isInString = true;
        }
        else if (ch == '{' || ch == '[')
        {
            stack.pushBack(ch);
        }
        else if (ch == '}' || ch == ']')
        {
            if (stack.isEmpty() || stack.back() != (ch == '}' ? '{' : '[') || previous == ',')
            {
                return false;
            }
            stack.popBack();
        }
        previous = ch;
    }
    return stack.isEmpty() && !isInString;
}

[[nodiscard]] gp::UInt32 countOccurrences(const gp::String& text, const gp::String& token) noexcept
{
    gp::UInt32 count = 0u;
    for (gp::USize pos = text.find(token); pos != gp::String::npos; pos = text.find(token, pos + token.size()))
    {
        ++count;
    }
    return count;
}

class RDGDebugDumperTest : public ::testing::Test
{
protected:
    gp::modules::ModuleManager m_moduleManager{};
    alignas(64) gp::Byte m_arenaStorage[256 * 1024]{};
    gp::memory::LinearAllocator m_arena{ m_arenaStorage, sizeof(m_arenaStorage), "RDGDebugDumperTest" };
    RDGResourcePool m_pool;
    RDGBuilder m_builder;
    bool m_previousAsyncSupport{ false };

    virtual void SetUp() override
    {
        if (rhi::hasValidDynamicRHI())
        {
            rhi::rhiExit();
        }
        gp::modules::IModule* const module = m_moduleManager.loadModule(rhi::kNullRHIModuleName);
        ASSERT_NE(module, nullptr);
        rhi::DynamicRHI* const nullRHI = static_cast<rhi::IDynamicRHIModule*>(module)->createRHI();
        ASSERT_NE(nullRHI, nullptr);
        rhi::validation::g_rhiValidationBreakOnError = false;
        rhi::validation::clearValidationFailures();
        rhi::rhiInit(new rhi::ValidationRHI(nullRHI));
        rhi::rhiPostInit();
        m_previousAsyncSupport = rhi::getRHIGlobals().supportsAsyncCompute;
        rhi::getRHIGlobals().supportsAsyncCompute = true;

        m_pool.beginFrame(0ULL);
        m_builder.beginGraph(m_arena, 0ULL);
    }

    virtual void TearDown() override
    {
        m_builder.endGraph();
        static_cast<void>(m_pool.endFrame());
        m_pool.shutdown();
        if (rhi::hasValidDynamicRHI())
        {
            rhi::getRHIGlobals().supportsAsyncCompute = m_previousAsyncSupport;
            rhi::command::getImmediateCommandList().immediateFlush();
            rhi::resource::ResourceDeletionQueue::flushPendingDeletes(true);
            rhi::rhiExit();
        }
        rhi::validation::clearValidationFailures();
    }

    [[nodiscard]] RDGBufferHandle createBuffer(const char* const name) noexcept
    {
        return m_builder.createBuffer(
            name,
            rhi::resource::BufferCreateDesc::create(
                name,
                256u,
                16u,
                rhi::resource::BufferUsageFlags::StructuredBuffer | rhi::resource::BufferUsageFlags::UnorderedAccess
            )
        );
    }
};

}   // namespace

TEST_F(RDGDebugDumperTest, DumpsStyledDotValidTimelineAndLifetimesAndTagsPassesWithBreadcrumbs)
{
    const RDGTextureHandle history = m_builder.createTexture(
        "History",
        rhi::resource::TextureCreateDesc::create2D("History", 16, 16, rhi::PixelFormat::R8G8B8A8_UNorm)
            .setFlags(rhi::resource::TextureCreateFlags::RenderTargetable)
    );
    const RDGBufferHandle particles = createBuffer("Particles");
    const RDGBufferHandle unused = createBuffer("Unused");
    RDGPooledTextureHandle extracted{};
    m_builder.queueTextureExtraction(history, &extracted);

    gp::String sceneBreadcrumb{};
    gp::String* const sceneBreadcrumbOut = &sceneBreadcrumb;
    static_cast<void>(m_builder.addPass<EmptyPassData>(
        "Scene",
        RDGPassFlags::Raster,
        [history](RDGPassBuilder& builder, EmptyPassData&) -> void
    {
        EXPECT_TRUE(builder.writeRenderTarget(
            0u, history, rhi::command::RenderTargetLoadAction::Clear, rhi::command::RenderTargetStoreAction::Store
        ));
    },
        [sceneBreadcrumbOut](const RDGPassExecutionContext& ctx, const EmptyPassData&) -> void
    {
#if GP_WITH_RHI_BREADCRUMBS
        const rhi::diagnostics::BreadcrumbNode* const node = ctx.cmdList.getCurrentBreadcrumbCPU();
        if (node != nullptr)
        {
            rhi::diagnostics::BreadcrumbBuffer buffer{};
            *sceneBreadcrumbOut = node->getDebugStr(buffer);
        }
#else
        static_cast<void>(ctx);
        static_cast<void>(sceneBreadcrumbOut);
#endif
    }
    ));
    static_cast<void>(m_builder.addPass<EmptyPassData>(
        "SimulateParticles",
        RDGPassFlags::AsyncCompute | RDGPassFlags::NeverCull,
        [particles](RDGPassBuilder& builder, EmptyPassData&) -> void
    {
        EXPECT_TRUE(builder.writeBuffer(particles, rhi::sync::ResourceAccess::UAVCompute));
    },
        [](const RDGPassExecutionContext&, const EmptyPassData&) -> void
    {
    }
    ));
    static_cast<void>(m_builder.addPass<EmptyPassData>(
        "DeadWork",
        RDGPassFlags::Compute,
        [unused](RDGPassBuilder& builder, EmptyPassData&) -> void
    {
        EXPECT_TRUE(builder.writeBuffer(unused, rhi::sync::ResourceAccess::UAVCompute));
    },
        [](const RDGPassExecutionContext&, const EmptyPassData&) -> void
    {
    }
    ));

    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    ASSERT_EQ(m_builder.compile(m_pool, cmdList).status, RDGCompileStatus::Success);
    ASSERT_TRUE(m_builder.execute(cmdList, nullptr));

    gp::String dot{};
    RDGDebugDumper::writeGraphViz(m_builder, dot);
    const gp::String dotText(dot.data(), dot.size());
    EXPECT_EQ(dotText.rfind("digraph RDG {", 0u), 0u);
    EXPECT_EQ(dotText.back(), '\n');
    EXPECT_EQ(countOccurrences(dotText, "{"), countOccurrences(dotText, "}"));
    EXPECT_NE(dotText.find("label=\"Scene\\n#"), gp::String::npos);
    EXPECT_EQ(countOccurrences(dotText, "class=\"live\""), 1u);
    EXPECT_EQ(countOccurrences(dotText, "class=\"async\""), 1u);
    EXPECT_EQ(countOccurrences(dotText, "class=\"culled\""), 1u);
    EXPECT_NE(dotText.find("label=\"DeadWork\\n(culled)\""), gp::String::npos);
    EXPECT_NE(dotText.find("label=\"History\", peripheries=2"), gp::String::npos) << "Extracted resource style.";
    EXPECT_NE(dotText.find("p0 -> t"), gp::String::npos) << "Write edge pass -> resource.";

    gp::String json{};
    RDGDebugDumper::writeTimelineJson(m_builder, json);
    const gp::String jsonText(json.data(), json.size());
    EXPECT_TRUE(isStructurallyValidJson(jsonText)) << jsonText;
    EXPECT_EQ(countOccurrences(jsonText, "\"ph\":\"X\""), 2u) << "Culled passes are not on the timeline.";
    EXPECT_NE(
        jsonText.find("\"name\":\"SimulateParticles\",\"cat\":\"RDG\",\"ph\":\"X\",\"pid\":0,\"tid\":1"),
        gp::String::npos
    );

    gp::String table{};
    RDGDebugDumper::writeLifetimeTable(m_builder, table);
    const gp::String tableText(table.data(), table.size());
    EXPECT_NE(tableText.find("History"), gp::String::npos);
    EXPECT_NE(tableText.find("extracted"), gp::String::npos);
    EXPECT_EQ(tableText.find("Unused"), gp::String::npos) << "Resources only touched by culled passes have no span.";

#if GP_WITH_RHI_BREADCRUMBS
    EXPECT_EQ(sceneBreadcrumb, "Scene") << "Each pass records inside a breadcrumb named after it.";
#endif
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

TEST_F(RDGDebugDumperTest, SnapshotCopiesLivePassesInOrderThenCulledWithTheirAccesses)
{
    const RDGTextureHandle history = m_builder.createTexture(
        "History",
        rhi::resource::TextureCreateDesc::create2D("History", 16, 16, rhi::PixelFormat::R8G8B8A8_UNorm)
            .setFlags(rhi::resource::TextureCreateFlags::RenderTargetable)
    );
    const RDGBufferHandle particles = createBuffer("Particles");
    const RDGBufferHandle unused = createBuffer("Unused");
    RDGPooledTextureHandle extracted{};
    m_builder.queueTextureExtraction(history, &extracted);

    // Declared culled-first, so the snapshot has to reorder it behind the live passes.
    static_cast<void>(m_builder.addPass<EmptyPassData>(
        "DeadWork",
        RDGPassFlags::Compute,
        [unused](RDGPassBuilder& builder, EmptyPassData&) -> void
    {
        EXPECT_TRUE(builder.writeBuffer(unused, rhi::sync::ResourceAccess::UAVCompute));
    },
        [](const RDGPassExecutionContext&, const EmptyPassData&) -> void
    {
    }
    ));
    static_cast<void>(m_builder.addPass<EmptyPassData>(
        "Scene",
        RDGPassFlags::Raster,
        [history](RDGPassBuilder& builder, EmptyPassData&) -> void
    {
        EXPECT_TRUE(builder.writeRenderTarget(
            0u, history, rhi::command::RenderTargetLoadAction::Clear, rhi::command::RenderTargetStoreAction::Store
        ));
    },
        [](const RDGPassExecutionContext&, const EmptyPassData&) -> void
    {
    }
    ));
    static_cast<void>(m_builder.addPass<EmptyPassData>(
        "SimulateParticles",
        RDGPassFlags::AsyncCompute | RDGPassFlags::NeverCull,
        [particles](RDGPassBuilder& builder, EmptyPassData&) -> void
    {
        EXPECT_TRUE(builder.writeBuffer(particles, rhi::sync::ResourceAccess::UAVCompute));
    },
        [](const RDGPassExecutionContext&, const EmptyPassData&) -> void
    {
    }
    ));

    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    ASSERT_EQ(m_builder.compile(m_pool, cmdList).status, RDGCompileStatus::Success);

    RDGGraphSnapshot snapshot{};
    RDGDebugDumper::captureSnapshot(m_builder, 7u, snapshot);
    ASSERT_TRUE(m_builder.execute(cmdList, nullptr));
    EXPECT_EQ(snapshot.frameIndex, 7u);
    EXPECT_EQ(snapshot.livePassCount, 2u);
    ASSERT_EQ(snapshot.passes.size(), 3u);
    EXPECT_EQ(snapshot.accesses.size(), 3u);
    for (gp::UInt32 index = 0u; index < snapshot.livePassCount; ++index)
    {
        EXPECT_TRUE(snapshot.passes[index].isLive());
        EXPECT_EQ(snapshot.passes[index].compiledOrder, index);
    }

    // Both live passes move a resource into a new state, so the barriers were copied before execution cleared them.
    EXPECT_GT(snapshot.passes[0].barrierCount + snapshot.passes[1].barrierCount, 0u);

    const RDGSnapshotPass& dead = snapshot.passes[2];
    EXPECT_STREQ(dead.name.baseCString(), "DeadWork");
    EXPECT_FALSE(dead.isLive());

    for (const RDGSnapshotPass& pass: snapshot.passes)
    {
        ASSERT_EQ(pass.accessCount, 1u);
        const RDGSnapshotAccess& access = snapshot.accesses[pass.accessOffset];
        EXPECT_TRUE(access.isWrite);
        if (gp::StringView(pass.name.baseCString()) == gp::StringView("Scene"))
        {
            EXPECT_STREQ(access.resourceName.baseCString(), "History");
            EXPECT_EQ(access.resourceKind, RDGResourceKind::Texture);
            EXPECT_EQ(access.lifetime, RDGResourceLifetime::Extracted);
            EXPECT_EQ(access.access, rhi::sync::ResourceAccess::RTV);
            EXPECT_FALSE(pass.isAsyncCompute);
        }
        else if (gp::StringView(pass.name.baseCString()) == gp::StringView("SimulateParticles"))
        {
            EXPECT_STREQ(access.resourceName.baseCString(), "Particles");
            EXPECT_EQ(access.resourceKind, RDGResourceKind::Buffer);
            EXPECT_EQ(access.access, rhi::sync::ResourceAccess::UAVCompute);
            EXPECT_TRUE(pass.isAsyncCompute);
        }
    }

    // A second capture (here after execution) replaces the first instead of appending to it.
    RDGDebugDumper::captureSnapshot(m_builder, 8u, snapshot);
    EXPECT_EQ(snapshot.frameIndex, 8u);
    EXPECT_EQ(snapshot.passes.size(), 3u);
    EXPECT_EQ(snapshot.accesses.size(), 3u);
}

TEST(RDGDebugDumperCommandTest, ConsoleCommandRequestsOneDump)
{
    static_cast<void>(RDGDebugDumper::consumeDumpRequest());
    EXPECT_EQ(
        gp::console::IConsoleManager::get().processUserConsoleInput("r.RDG.Dump", nullptr),
        gp::console::ConsoleResult::Success
    );
    EXPECT_TRUE(RDGDebugDumper::consumeDumpRequest());
    EXPECT_FALSE(RDGDebugDumper::consumeDumpRequest());
}

}   // namespace gp::rdg::tests
