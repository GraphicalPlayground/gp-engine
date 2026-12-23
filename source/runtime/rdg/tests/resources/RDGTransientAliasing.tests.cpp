// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "../support/RDGDeviceTestFixture.hpp"
#include "builder/RDGBuilder.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "console/IConsoleManager.hpp"
#include "console/IConsoleVariable.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "core/ResourceDeletionQueue.hpp"
#include "device/DynamicRHI.hpp"
#include "device/IDynamicRHIModule.hpp"
#include "device/RHIGlobals.hpp"
#include "logging/ILogSink.hpp"
#include "logging/Logger.hpp"
#include "maths/color/Color.hpp"
#include "maths/vector/Vector4.hpp"
#include "memory/allocators/LinearAllocator.hpp"
#include "modules/ModuleManager.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "resources/RDGResourcePool.hpp"
#include "resources/RDGResourceResolver.hpp"
#include "resources/RDGTransientAllocator.hpp"
#include "resources/Texture.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "validation/ValidationRHI.hpp"
#include "validation/ValidationTypes.hpp"
#include <gtest/gtest.h>

namespace gp::rdg::tests
{

namespace
{

using rhi::sync::ResourceAccess;

constexpr gp::Int32 kExtent = 16;
constexpr gp::UInt32 kChainLength = 10u;

/// @brief Pass data for passes that only declare accesses.
struct EmptyPassData
{};

void setConsoleVariable(const gp::StringView name, const gp::StringView value) noexcept
{
    gp::console::IConsoleVariable* const variable = gp::console::IConsoleManager::get().findConsoleVariable(name);
    if (variable != nullptr)
    {
        static_cast<void>(variable->setFromString(value));
    }
    static_cast<void>(gp::console::IConsoleManager::get().syncRenderThreadValues());
}

[[nodiscard]] constexpr bool areBytesOverlapping(
    const RDGTransientPlacement& lhs,
    const gp::UInt64 lhsSize,
    const RDGTransientPlacement& rhs,
    const gp::UInt64 rhsSize
) noexcept
{
    return lhs.heapIndex == rhs.heapIndex && lhs.offset < rhs.offset + rhsSize && rhs.offset < lhs.offset + lhsSize;
}

/// @brief Live `VulkanDynamicRHI` under the Vulkan validation layer and `ValidationRHI`; hosts without Vulkan skip.
class RDGTransientAliasingVulkanTest : public ::testing::Test
{
protected:
    /// @brief Counts error-level records of the Vulkan backend, where validation-layer errors are routed.
    class VulkanErrorCountingSink final : public gp::log::ILogSink
    {
    public:
        VulkanErrorCountingSink() noexcept
            : ILogSink(gp::log::LogLevel::Error)
        {}

        virtual void write(const gp::log::LogRecordView& record) noexcept override
        {
            if (record.categoryName == "LogVulkanRHI")
            {
                ++m_errorCount;
                m_lastMessage = gp::String(record.message);
            }
        }

        virtual void flush() noexcept override
        {}

        gp::UInt32 m_errorCount{ 0u };
        gp::String m_lastMessage{};
    };

    gp::modules::ModuleManager m_moduleManager{};
    alignas(64) gp::Byte m_arenaStorage[256 * 1024]{};
    gp::memory::LinearAllocator m_arena{ m_arenaStorage, sizeof(m_arenaStorage), "RDGTransientAliasingTest" };
    RDGResourcePool m_pool;
    RDGBuilder m_builder;
    VulkanErrorCountingSink m_vulkanErrors;
    gp::UInt64 m_frameIndex{ 0u };
    bool m_isRHIActive{ false };
    bool m_isSinkAttached{ false };

    virtual void SetUp() override
    {
        if (rhi::hasValidDynamicRHI())
        {
            rhi::rhiExit();
        }
        gp::modules::IModule* const module = m_moduleManager.loadModule("rhi/vulkan");
        if (module == nullptr || module->getInterfaceTag() != rhi::IDynamicRHIModule::kInterfaceTag)
        {
            GTEST_SKIP() << "rhi/vulkan module unavailable on this host.";
        }
        rhi::IDynamicRHIModule* const vulkanModule = static_cast<rhi::IDynamicRHIModule*>(module);
        if (!vulkanModule->isSupported())
        {
            GTEST_SKIP() << "No usable Vulkan device on this host.";
        }

        setConsoleVariable("r.Vulkan.EnableValidation", "2");
        m_isSinkAttached = gp::log::Logger::instance().addSink(&m_vulkanErrors) == gp::log::LogResult::Success;

        rhi::DynamicRHI* const vulkanRHI = vulkanModule->createRHI();
        if (vulkanRHI == nullptr)
        {
            GTEST_SKIP() << "Vulkan RHI creation failed on this host.";
        }
        rhi::validation::g_rhiValidationBreakOnError = false;
        rhi::validation::g_rhiValidationDeduplicateErrors = false;
        rhi::validation::clearValidationFailures();
        rhi::rhiInit(new rhi::ValidationRHI(vulkanRHI));
        m_isRHIActive = true;
        rhi::rhiPostInit();
        if (!rhi::getRHIGlobals().supportsTransientResourceAliasing)
        {
            GTEST_SKIP() << "RHI cannot place aliased resources.";
        }

        m_pool.beginFrame(m_frameIndex);
        m_builder.beginGraph(m_arena, m_frameIndex);
    }

    virtual void TearDown() override
    {
        m_builder.endGraph();
        static_cast<void>(m_pool.endFrame());
        m_pool.shutdown();
        if (m_isRHIActive)
        {
            rhi::command::getImmediateCommandList().blockUntilGPUIdle(true);
            rhi::resource::ResourceDeletionQueue::flushPendingDeletes(true);
            rhi::rhiExit();
            m_isRHIActive = false;
        }
        if (m_isSinkAttached)
        {
            static_cast<void>(gp::log::Logger::instance().removeSink(&m_vulkanErrors));
        }
        setConsoleVariable("r.RDG.TransientAliasing", "1");
        setConsoleVariable("r.RDG.AsyncCompute", "1");
        rhi::validation::clearValidationFailures();
    }

    /// @brief Ends the current graph and frame, then starts the next ones over a reset arena.
    void advanceFrame() noexcept
    {
        m_builder.endGraph();
        static_cast<void>(m_pool.endFrame());
        m_arena.reset();
        ++m_frameIndex;
        m_pool.beginFrame(m_frameIndex);
        m_builder.beginGraph(m_arena, m_frameIndex);
    }

    [[nodiscard]] static rhi::resource::TextureDesc makeTextureDesc() noexcept
    {
        return rhi::resource::TextureCreateDesc::create2D("Texture", kExtent, kExtent, rhi::PixelFormat::R8G8B8A8_UNorm)
            .setFlags(rhi::resource::TextureCreateFlags::ShaderResource | rhi::resource::TextureCreateFlags::UAV);
    }

    [[nodiscard]] rhi::resource::TextureRef createReadbackTarget() noexcept
    {
        rhi::resource::TextureCreateDesc desc =
            rhi::resource::TextureCreateDesc::create2D("Readback", kExtent, kExtent, rhi::PixelFormat::R8G8B8A8_UNorm)
                .setFlags(rhi::resource::TextureCreateFlags::ShaderResource);
        desc.initialState = ResourceAccess::CopySrc;
        return rhi::command::getImmediateCommandList().createTexture(desc);
    }

    /// @brief Adds a never-culled compute pass clearing `written` to `color` while reading `read` (if valid).
    void addComputePass(
        const char* const name,
        const RDGPassFlags extraFlags,
        const RDGTextureHandle written,
        const RDGTextureHandle read,
        const gp::math::Vector4<gp::Float32> color
    )
    {
        const RDGUAVHandle uav = m_builder.createUAV(
            written,
            rhi::view::ViewDesc::createTextureUAV()
                .setDimension(rhi::resource::TextureDimension::Texture2D)
                .asViewDesc()
        );
        static_cast<void>(m_builder.addPass<EmptyPassData>(
            name,
            RDGPassFlags::Compute | RDGPassFlags::NeverCull | extraFlags,
            [written, read](RDGPassBuilder& builder, EmptyPassData&) -> void
        {
            EXPECT_TRUE(builder.writeTexture(written, ResourceAccess::UAVCompute));
            if (read.isValid())
            {
                EXPECT_TRUE(builder.readTexture(read, ResourceAccess::SRVCompute));
            }
        },
            [uav, color](const RDGPassExecutionContext& ctx, const EmptyPassData&) -> void
        {
            ctx.cmdList.clearUAVFloat(ctx.resources.getUAV(uav), color);
        }
        ));
    }

    /// @brief Adds a pass copying `source` into the imported `readback` texture.
    void addReadbackPass(const RDGTextureHandle source, rhi::resource::Texture* const readback)
    {
        const RDGTextureHandle target =
            m_builder.importExternalTexture("Readback", readback, ResourceAccess::CopySrc, ResourceAccess::CopySrc);
        static_cast<void>(m_builder.addPass<EmptyPassData>(
            "Readback",
            RDGPassFlags::Copy | RDGPassFlags::Readback,
            [source, target](RDGPassBuilder& builder, EmptyPassData&) -> void
        {
            EXPECT_TRUE(builder.readTexture(source, ResourceAccess::CopySrc));
            EXPECT_TRUE(builder.writeTexture(target, ResourceAccess::CopyDest));
        },
            [source, target](const RDGPassExecutionContext& ctx, const EmptyPassData&) -> void
        {
            ctx.cmdList.copyTexture(
                ctx.resources.getTexture(source), ctx.resources.getTexture(target), rhi::command::CopyTextureInfo{}
            );
        }
        ));
    }

    /// @brief Builds the synthetic chain: pass `i` writes texture `i` and reads texture `i - 1`; the last is read back.
    void buildChain(RDGTextureHandle (&chain)[kChainLength], rhi::resource::Texture* const readback)
    {
        for (gp::UInt32 i = 0u; i < kChainLength; ++i)
        {
            chain[i] = m_builder.createTexture("Chain", makeTextureDesc());
            // Alternate colors so a texel surviving from an earlier occupant of the same bytes would be caught.
            const gp::Float32 isEven = (i % 2u == 0u) ? 1.0f : 0.0f;
            addComputePass(
                "ChainStep",
                RDGPassFlags::None,
                chain[i],
                (i == 0u) ? RDGTextureHandle{} : chain[i - 1u],
                gp::math::Vector4<gp::Float32>(isEven, 1.0f - isEven, 0.0f, 1.0f)
            );
        }
        addReadbackPass(chain[kChainLength - 1u], readback);
    }

    void executeAndExpectClean()
    {
        rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
        ASSERT_TRUE(m_builder.execute(cmdList));
        cmdList.blockUntilGPUIdle();
        EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
            << rhi::validation::getLastValidationFailureMessage().data();
        EXPECT_EQ(m_vulkanErrors.m_errorCount, 0u) << m_vulkanErrors.m_lastMessage.data();
    }

    void expectUniformColor(rhi::resource::Texture* const texture, const gp::math::Color& expected) noexcept
    {
        gp::Vector<gp::math::Color> pixels{};
        rhi::command::getImmediateCommandList().readSurfaceData(
            texture, rhi::resource::IntRect({ 0, 0 }, { kExtent, kExtent }), pixels
        );
        ASSERT_EQ(pixels.size(), static_cast<gp::USize>(kExtent * kExtent));
        for (const gp::math::Color& pixel: pixels)
        {
            ASSERT_EQ(pixel, expected);
        }
    }
};

}   // namespace

static_assert(isTransientEvictFrameAgeSafe(kMaxFramesInFlight), "The frames in flight themselves must be safe.");
static_assert(!isTransientEvictFrameAgeSafe(kMaxFramesInFlight - 1u), "Fewer frames than in flight must be unsafe.");

TEST(RDGTransientAllocatorEvictionTest, EvictFrameAgeMustCoverTheFramesInFlight)
{
    EXPECT_FALSE(isTransientEvictFrameAgeSafe(0u));
    EXPECT_FALSE(isTransientEvictFrameAgeSafe(kMaxFramesInFlight - 1u));
    EXPECT_TRUE(isTransientEvictFrameAgeSafe(kMaxFramesInFlight));
    EXPECT_TRUE(isTransientEvictFrameAgeSafe(kDefaultPoolEvictFrameAge));
}

TEST(RDGTransientAllocatorEvictionTest, UnsafeEvictFrameAgeTripsTheCheck)
{
    const ScopedCheckCapture capture;
    RDGTransientAllocator allocator(kDefaultPoolEvictFrameAge);
    EXPECT_EQ(ScopedCheckCapture::s_hitCount, 0u);

    allocator.setEvictFrameAge(kMaxFramesInFlight);
    EXPECT_EQ(ScopedCheckCapture::s_hitCount, 0u);

    allocator.setEvictFrameAge(1u);
    const RDGTransientAllocator unsafe(0u);
#if GP_DO_CHECK
    EXPECT_EQ(ScopedCheckCapture::s_hitCount, 2u);
#endif
}

TEST(RDGTransientAliasingPackerTest, DisjointLifetimesShareBytesAndOverlappingOnesNever)
{
    alignas(64) gp::Byte storage[8 * 1024]{};
    gp::memory::LinearAllocator arena(storage, sizeof(storage), "RDGTransientPacker");

    // Ten-step chain: each resource lives from its producer to the discard two passes later.
    RDGTransientInterval intervals[kChainLength]{};
    for (gp::UInt32 i = 0u; i < kChainLength; ++i)
    {
        intervals[i] = RDGTransientInterval{ .firstOrder = i, .lastOrder = i + 2u, .size = 1000u, .alignment = 256u };
    }
    RDGTransientPlacement placements[kChainLength]{};
    ASSERT_TRUE(packTransientIntervals(
        gp::ConstVectorView<RDGTransientInterval>(intervals, kChainLength), 1u << 20u, arena, placements
    ));

    gp::UInt64 span = 0u;
    for (gp::UInt32 i = 0u; i < kChainLength; ++i)
    {
        ASSERT_EQ(placements[i].heapIndex, 0u);
        EXPECT_EQ(placements[i].offset % intervals[i].alignment, 0u);
        span = (placements[i].offset + intervals[i].size > span) ? placements[i].offset + intervals[i].size : span;
        for (gp::UInt32 j = i + 1u; j < kChainLength; ++j)
        {
            const bool areLive =
                intervals[i].firstOrder <= intervals[j].lastOrder && intervals[j].firstOrder <= intervals[i].lastOrder;
            if (areLive)
            {
                EXPECT_FALSE(areBytesOverlapping(placements[i], 1000u, placements[j], 1000u)) << i << " vs " << j;
            }
        }
    }
    // Three resources are alive at once, so three aligned slots cover all ten.
    EXPECT_EQ(span, 2u * 1024u + 1000u);
}

TEST(RDGTransientAliasingPackerTest, PlacesLargestFirstAndTiesInDeclarationOrder)
{
    alignas(64) gp::Byte storage[8 * 1024]{};
    gp::memory::LinearAllocator arena(storage, sizeof(storage), "RDGTransientPacker");

    // All alive together: offsets follow the visit order. 48 entries exceed the small-sort leaves.
    constexpr gp::UInt32 kCount = 48u;
    RDGTransientInterval intervals[kCount]{};
    for (gp::UInt32 i = 0u; i < kCount; ++i)
    {
        const gp::UInt64 size = 100u * (1u + i % 3u);
        intervals[i] = RDGTransientInterval{ .firstOrder = 0u, .lastOrder = 1u, .size = size, .alignment = 1u };
    }
    RDGTransientPlacement placements[kCount]{};
    ASSERT_TRUE(packTransientIntervals(
        gp::ConstVectorView<RDGTransientInterval>(intervals, kCount), 1u << 20u, arena, placements
    ));

    gp::UInt64 expectedOffset = 0u;
    for (gp::UInt32 sizeClass = 3u; sizeClass > 0u; --sizeClass)
    {
        for (gp::UInt32 i = sizeClass - 1u; i < kCount; i += 3u)
        {
            EXPECT_EQ(placements[i].offset, expectedOffset) << i;
            expectedOffset += intervals[i].size;
        }
    }
}

TEST(RDGTransientAliasingPackerTest, SpillsToTheNextHeapAndRejectsOversizedResources)
{
    alignas(64) gp::Byte storage[4 * 1024]{};
    gp::memory::LinearAllocator arena(storage, sizeof(storage), "RDGTransientPacker");

    const RDGTransientInterval intervals[3]{
        { .firstOrder = 0u, .lastOrder = 4u,  .size = 600u, .alignment = 1u },
        { .firstOrder = 1u, .lastOrder = 3u,  .size = 600u, .alignment = 1u },
        { .firstOrder = 0u, .lastOrder = 0u, .size = 2000u, .alignment = 1u },
    };
    RDGTransientPlacement placements[3]{};
    ASSERT_TRUE(
        packTransientIntervals(gp::ConstVectorView<RDGTransientInterval>(intervals, 3u), 1000u, arena, placements)
    );
    EXPECT_EQ(placements[0].heapIndex, 0u);
    EXPECT_EQ(placements[1].heapIndex, 1u) << "Both are alive at pass 1 and do not fit one heap together.";
    EXPECT_EQ(placements[2].heapIndex, kInvalidTransientHeap) << "Larger than a heap: left to committed memory.";
}

TEST_F(RDGTransientAliasingVulkanTest, TenPassChainSavesVramWithoutHazardsAcrossFrames)
{
    rhi::resource::TextureRef readback = createReadbackTarget();
    ASSERT_TRUE(readback.isValid());
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();

    gp::UInt32 placedAfterFirstFrame = 0u;
    for (gp::UInt32 frame = 0u; frame < 2u; ++frame)
    {
        if (frame != 0u)
        {
            advanceFrame();
        }
        RDGTextureHandle chain[kChainLength]{};
        buildChain(chain, readback.get());

        const RDGCompileResult result = m_builder.compile(m_pool, cmdList);
        ASSERT_EQ(result.status, RDGCompileStatus::Success);
        ASSERT_GT(result.transientRequestedBytes, 0u);
        EXPECT_LE(result.transientAliasedBytes * 10u, result.transientRequestedBytes * 7u)
            << "aliased " << result.transientAliasedBytes << " of " << result.transientRequestedBytes << " bytes";

        RDGTransientAllocator& allocator = m_pool.getTransientAllocator();
        for (gp::UInt32 i = 0u; i < kChainLength; ++i)
        {
            const RDGTextureNode* const lhs = m_builder.getTextureNode(chain[i]);
            ASSERT_NE(lhs->transientEntry, RDGTransientAllocator::kInvalidEntry) << "texture " << i;
            // Textures i and i + 1/i + 2 are alive together (producer, consumer, discard prologue).
            for (gp::UInt32 j = i + 1u; j < kChainLength && j <= i + 2u; ++j)
            {
                const RDGTextureNode* const rhs = m_builder.getTextureNode(chain[j]);
                EXPECT_FALSE(areBytesOverlapping(
                    allocator.getPlacement(lhs->transientEntry),
                    allocator.getSize(lhs->transientEntry),
                    allocator.getPlacement(rhs->transientEntry),
                    allocator.getSize(rhs->transientEntry)
                )) << i
                   << " vs " << j;
            }
        }

        executeAndExpectClean();
        // Texture 9 is odd: green.
        expectUniformColor(readback.get(), gp::math::Color(0u, 255u, 0u, 255u));

        if (frame == 0u)
        {
            placedAfterFirstFrame = allocator.getPlacedTextureCount();
        }
        else
        {
            EXPECT_EQ(allocator.getPlacedTextureCount(), placedAfterFirstFrame)
                << "A stable graph reuses placed textures.";
        }
    }
}

TEST_F(RDGTransientAliasingVulkanTest, DisabledCVarFallsBackToCommittedTextures)
{
    setConsoleVariable("r.RDG.TransientAliasing", "0");
    rhi::resource::TextureRef readback = createReadbackTarget();
    ASSERT_TRUE(readback.isValid());
    RDGTextureHandle chain[kChainLength]{};
    buildChain(chain, readback.get());

    const RDGCompileResult result = m_builder.compile(m_pool, rhi::command::getImmediateCommandList());
    ASSERT_EQ(result.status, RDGCompileStatus::Success);
    EXPECT_EQ(result.transientRequestedBytes, 0u);
    EXPECT_EQ(result.transientAliasedBytes, 0u);
    for (const RDGTextureHandle texture: chain)
    {
        EXPECT_EQ(m_builder.getTextureNode(texture)->transientEntry, RDGTransientAllocator::kInvalidEntry);
    }
    executeAndExpectClean();
    expectUniformColor(readback.get(), gp::math::Color(0u, 255u, 0u, 255u));
}

TEST_F(RDGTransientAliasingVulkanTest, AsyncComputeTexturesAliasAcrossTheForkJoinWindow)
{
    setConsoleVariable("r.RDG.AsyncCompute", "1");
    if (!rhi::getRHIGlobals().supportsAsyncCompute)
    {
        GTEST_SKIP() << "No async compute queue on this host.";
    }
    rhi::resource::TextureRef readback = createReadbackTarget();
    ASSERT_TRUE(readback.isValid());

    // `early` is last read on the compute queue and `async` is first written there. Both are placed: `async` is
    // acquired on graphics at the fork (`Early`), and `early`, whose async reader may still run beside `Late`, keeps
    // its bytes until the epilogue joins the queues.
    const RDGTextureHandle early = m_builder.createTexture("Early", makeTextureDesc());
    const RDGTextureHandle async = m_builder.createTexture("Async", makeTextureDesc());
    const RDGTextureHandle late = m_builder.createTexture("Late", makeTextureDesc());
    const RDGTextureHandle result = m_builder.createTexture("Result", makeTextureDesc());
    addComputePass(
        "Early", RDGPassFlags::None, early, RDGTextureHandle{}, gp::math::Vector4<gp::Float32>(1.0f, 0.0f, 0.0f, 1.0f)
    );
    addComputePass(
        "Async", RDGPassFlags::AsyncCompute, async, early, gp::math::Vector4<gp::Float32>(0.0f, 0.0f, 1.0f, 1.0f)
    );
    addComputePass(
        "Late", RDGPassFlags::None, late, RDGTextureHandle{}, gp::math::Vector4<gp::Float32>(1.0f, 0.0f, 0.0f, 1.0f)
    );
    addComputePass(
        "Resolve", RDGPassFlags::None, result, async, gp::math::Vector4<gp::Float32>(0.0f, 0.0f, 1.0f, 1.0f)
    );
    addReadbackPass(result, readback.get());

    const RDGCompileResult compiled = m_builder.compile(m_pool, rhi::command::getImmediateCommandList());
    ASSERT_EQ(compiled.status, RDGCompileStatus::Success);
    ASSERT_EQ(compiled.asyncComputePassCount, 1u);
    const RDGTextureNode* const nodes[] = { m_builder.getTextureNode(early),
                                            m_builder.getTextureNode(async),
                                            m_builder.getTextureNode(late),
                                            m_builder.getTextureNode(result) };
    for (const RDGTextureNode* const node: nodes)
    {
        ASSERT_NE(node->transientEntry, RDGTransientAllocator::kInvalidEntry) << node->name.baseCString();
    }
    // `Late` runs while the async pass may still read `early` or write `async`: it must not share their bytes.
    RDGTransientAllocator& allocator = m_pool.getTransientAllocator();
    for (const gp::UInt32 asyncIndex: { 0u, 1u })
    {
        EXPECT_FALSE(areBytesOverlapping(
            allocator.getPlacement(nodes[asyncIndex]->transientEntry),
            allocator.getSize(nodes[asyncIndex]->transientEntry),
            allocator.getPlacement(nodes[2]->transientEntry),
            allocator.getSize(nodes[2]->transientEntry)
        )) << nodes[asyncIndex]->name.baseCString();
    }

    executeAndExpectClean();
    expectUniformColor(readback.get(), gp::math::Color(0u, 0u, 255u, 255u));
}

TEST_F(RDGTransientAliasingVulkanTest, TransientBuffersShareHeapBytesOnceTheirLifetimesEnd)
{
    // Chain of four buffers: pass `i` writes buffer `i` and reads buffer `i - 1`. Buffer 0 is discarded before pass 3
    // acquires buffer 3, so first fit hands buffer 3 the bytes of buffer 0.
    constexpr gp::UInt32 kBufferCount = 4u;
    const rhi::resource::BufferDesc desc =
        rhi::resource::BufferCreateDesc::createStructured("Chain", 4096u, 16u)
            .addUsage(
                rhi::resource::BufferUsageFlags::Static | rhi::resource::BufferUsageFlags::UnorderedAccess |
                rhi::resource::BufferUsageFlags::ShaderResource
            );
    const rhi::view::ViewDesc uavDesc = rhi::view::ViewDesc::createBufferUAV()
                                            .setType(rhi::view::BufferViewType::Structured)
                                            .setStride(16u)
                                            .setNumElements(256u)
                                            .asViewDesc();
    RDGBufferHandle buffers[kBufferCount]{};
    for (gp::UInt32 i = 0u; i < kBufferCount; ++i)
    {
        buffers[i] = m_builder.createBuffer("Chain", desc);
        const RDGUAVHandle uav = m_builder.createUAV(buffers[i], uavDesc);
        const RDGBufferHandle written = buffers[i];
        const RDGBufferHandle read = (i == 0u) ? RDGBufferHandle{} : buffers[i - 1u];
        static_cast<void>(m_builder.addPass<EmptyPassData>(
            "BufferStep",
            RDGPassFlags::Compute | RDGPassFlags::NeverCull,
            [written, read](RDGPassBuilder& builder, EmptyPassData&) -> void
        {
            EXPECT_TRUE(builder.writeBuffer(written, ResourceAccess::UAVCompute));
            if (read.isValid())
            {
                EXPECT_TRUE(builder.readBuffer(read, ResourceAccess::SRVCompute));
            }
        },
            [uav, i](const RDGPassExecutionContext& ctx, const EmptyPassData&) -> void
        {
            ctx.cmdList.clearUAVUint(ctx.resources.getUAV(uav), rhi::resource::UIntVector4(i, i, i, i));
        }
        ));
    }

    const RDGCompileResult result = m_builder.compile(m_pool, rhi::command::getImmediateCommandList());
    ASSERT_EQ(result.status, RDGCompileStatus::Success);
    RDGTransientAllocator& allocator = m_pool.getTransientAllocator();
    gp::UInt32 entries[kBufferCount]{};
    for (gp::UInt32 i = 0u; i < kBufferCount; ++i)
    {
        entries[i] = m_builder.getBufferNode(buffers[i])->transientEntry;
        ASSERT_NE(entries[i], RDGTransientAllocator::kInvalidEntry) << "buffer " << i;
    }
    EXPECT_EQ(allocator.getPlacement(entries[0]).heapIndex, allocator.getPlacement(entries[3]).heapIndex);
    EXPECT_EQ(allocator.getPlacement(entries[0]).offset, allocator.getPlacement(entries[3]).offset);
    for (gp::UInt32 i = 0u; i + 1u < kBufferCount; ++i)
    {
        EXPECT_FALSE(areBytesOverlapping(
            allocator.getPlacement(entries[i]),
            allocator.getSize(entries[i]),
            allocator.getPlacement(entries[i + 1u]),
            allocator.getSize(entries[i + 1u])
        )) << i;
    }
    executeAndExpectClean();
}

TEST_F(RDGTransientAliasingVulkanTest, AliasedFramesReplayOnTheRHIThread)
{
    rhi::command::CommandListExecutor& executor = rhi::command::getCommandListExecutor();
    ASSERT_TRUE(executor.startRHIThread());
    rhi::resource::TextureRef readback = createReadbackTarget();
    ASSERT_TRUE(readback.isValid());
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();

    // Frames end with `endFrame()` only, as in the engine loop: frame N + 1 is compiled and recorded, reusing the
    // transient heaps, while the RHI thread may still translate frame N.
    constexpr gp::UInt32 kFrameCount = 4u;
    for (gp::UInt32 frame = 0u; frame < kFrameCount; ++frame)
    {
        if (frame != 0u)
        {
            advanceFrame();
        }
        RDGTextureHandle chain[kChainLength]{};
        buildChain(chain, readback.get());
        ASSERT_EQ(m_builder.compile(m_pool, cmdList).status, RDGCompileStatus::Success);
        ASSERT_TRUE(m_builder.execute(cmdList));
        cmdList.endFrame();
    }
    EXPECT_TRUE(executor.isRHIThreadRunning());

    // The readback flushes the RHI thread before it reads.
    constexpr gp::UInt32 kLastIndex = kChainLength - 1u;
    expectUniformColor(
        readback.get(),
        (kLastIndex % 2u == 0u) ? gp::math::Color(255u, 0u, 0u, 255u) : gp::math::Color(0u, 255u, 0u, 255u)
    );
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
    EXPECT_EQ(m_vulkanErrors.m_errorCount, 0u) << m_vulkanErrors.m_lastMessage.data();
    // TearDown's `rhiExit()` joins the thread.
}

}   // namespace gp::rdg::tests
