// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "resources/RDGResourcePool.hpp"
#include "commands/CommandListExecutor.hpp"
#include "core/Resource.hpp"
#include "core/ResourceDeletionQueue.hpp"
#include "device/DynamicRHI.hpp"
#include "device/RHIModuleDiscovery.hpp"
#include "modules/ModuleManager.hpp"
#include <gtest/gtest.h>

namespace gp::rdg::tests
{

namespace
{

[[nodiscard]] rhi::resource::TextureCreateDesc makeColorTargetDesc(
    const gp::StringView debugName,
    const gp::Int32 width,
    const gp::Int32 height,
    const rhi::PixelFormat format = rhi::PixelFormat::R16G16B16A16_Float
) noexcept
{
    return rhi::resource::TextureCreateDesc::create2D(debugName, width, height, format)
        .setFlags(
            rhi::resource::TextureCreateFlags::RenderTargetable | rhi::resource::TextureCreateFlags::ShaderResource
        )
        .setInitialState(rhi::sync::ResourceAccess::RTV);
}

[[nodiscard]] rhi::resource::BufferCreateDesc makeStorageBufferDesc(
    const gp::StringView debugName,
    const gp::UInt32 sizeInBytes,
    const gp::UInt32 stride = 16u,
    const rhi::resource::BufferUsageFlags usage = rhi::resource::BufferUsageFlags::StructuredBuffer |
                                                  rhi::resource::BufferUsageFlags::ShaderResource |
                                                  rhi::resource::BufferUsageFlags::UnorderedAccess
) noexcept
{
    return rhi::resource::BufferCreateDesc::create(debugName, sizeInBytes, stride, usage)
        .setInitialState(rhi::sync::ResourceAccess::UAVCompute);
}

class RDGResourcePoolTest : public ::testing::Test
{
protected:
    gp::modules::ModuleManager m_moduleManager{};
    gp::USize m_baselineTrackedResources{ 0u };

    virtual void SetUp() override
    {
        if (rhi::hasValidDynamicRHI())
        {
            rhi::rhiExit();
        }

        ASSERT_TRUE(rhi::initNullRHI(m_moduleManager));
        ASSERT_TRUE(rhi::hasValidDynamicRHI());

        rhi::resource::ResourceDeletionQueue::flushPendingDeletes(true);
#if GP_RHI_ENABLE_RESOURCE_INFO
        rhi::resource::Resource::startTrackingAllResources();
        m_baselineTrackedResources = rhi::resource::Resource::getTrackedResourceCount();
#endif
    }

    virtual void TearDown() override
    {
        rhi::resource::ResourceDeletionQueue::flushPendingDeletes(true);
#if GP_RHI_ENABLE_RESOURCE_INFO
        EXPECT_EQ(rhi::resource::Resource::getTrackedResourceCount(), m_baselineTrackedResources);
        rhi::resource::Resource::stopTrackingAllResources();
#endif

        if (rhi::hasValidDynamicRHI())
        {
            rhi::rhiExit();
        }
    }
};

}   // namespace

TEST_F(RDGResourcePoolTest, DescriptorMatchReuseAcrossFrames)
{
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    RDGResourcePool pool;

    // Frame 0: allocate HDR target (miss).
    pool.beginFrame(0ULL);
    RDGPooledTextureHandle handleFrame0{};
    rhi::resource::Texture* const texFrame0 =
        pool.acquireTexture(cmdList, makeColorTargetDesc("SceneColorA", 1920, 1080), handleFrame0);
    ASSERT_NE(texFrame0, nullptr);
    ASSERT_TRUE(handleFrame0.isValid());
    EXPECT_EQ(pool.resolveTexture(handleFrame0), texFrame0);
    EXPECT_EQ(pool.getTexturePool().getLastAccess(handleFrame0), rhi::sync::ResourceAccess::RTV);
    EXPECT_EQ(pool.endFrame(), 0u);

    // Frame 1: same descriptor with different debugName reuses exact physical Texture*.
    pool.beginFrame(1ULL);
    RDGPooledTextureHandle handleFrame1{};
    rhi::resource::Texture* const texFrame1 =
        pool.acquireTexture(cmdList, makeColorTargetDesc("SceneColorB", 1920, 1080), handleFrame1);
    ASSERT_NE(texFrame1, nullptr);
    EXPECT_EQ(texFrame1, texFrame0);
    EXPECT_EQ(handleFrame1, handleFrame0);

    // Different dimensions miss and allocate a distinct Texture*.
    RDGPooledTextureHandle handleHalfRes{};
    rhi::resource::Texture* const texHalfRes =
        pool.acquireTexture(cmdList, makeColorTargetDesc("HalfRes", 960, 540), handleHalfRes);
    ASSERT_NE(texHalfRes, nullptr);
    EXPECT_NE(texHalfRes, texFrame0);
    EXPECT_NE(handleHalfRes, handleFrame0);

    const RDGResourcePoolStats stats = pool.getStats();
    EXPECT_EQ(stats.pooledTextureCount, 2u);
    EXPECT_EQ(stats.activeTextureCount, 2u);
    EXPECT_EQ(stats.textureCacheHits, 1ULL);
    EXPECT_EQ(stats.textureCacheMisses, 2ULL);

    EXPECT_EQ(pool.endFrame(), 0u);
    EXPECT_EQ(pool.getStats().activeTextureCount, 0u);

    pool.shutdown();
}

TEST_F(RDGResourcePoolTest, NoAliasingWithinSameFrameForIdenticalDescriptors)
{
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    RDGResourcePool pool;

    const rhi::resource::TextureCreateDesc texDesc = makeColorTargetDesc("PingPongRT", 1280, 720);
    const rhi::resource::BufferCreateDesc bufDesc = makeStorageBufferDesc("ScratchBuf", 4096u, 16u);

    // Frame 0: two identical texture requests and two identical buffer requests must return distinct resources.
    pool.beginFrame(0ULL);

    RDGPooledTextureHandle texHandleA{};
    RDGPooledTextureHandle texHandleB{};
    rhi::resource::Texture* const texA = pool.acquireTexture(cmdList, texDesc, texHandleA);
    rhi::resource::Texture* const texB = pool.acquireTexture(cmdList, texDesc, texHandleB);

    ASSERT_NE(texA, nullptr);
    ASSERT_NE(texB, nullptr);
    EXPECT_NE(texA, texB);
    EXPECT_NE(texHandleA, texHandleB);

    RDGPooledBufferHandle bufHandleA{};
    RDGPooledBufferHandle bufHandleB{};
    rhi::resource::Buffer* const bufA = pool.acquireBuffer(cmdList, bufDesc, bufHandleA);
    rhi::resource::Buffer* const bufB = pool.acquireBuffer(cmdList, bufDesc, bufHandleB);

    ASSERT_NE(bufA, nullptr);
    ASSERT_NE(bufB, nullptr);
    EXPECT_NE(bufA, bufB);
    EXPECT_NE(bufHandleA, bufHandleB);

    EXPECT_EQ(pool.getStats().activeTextureCount, 2u);
    EXPECT_EQ(pool.getStats().activeBufferCount, 2u);
    EXPECT_EQ(pool.endFrame(), 0u);

    // Frame 1: acquiring two matching textures and two matching buffers reuses both pairs with zero new allocations.
    pool.beginFrame(1ULL);

    RDGPooledTextureHandle nextTexA{};
    RDGPooledTextureHandle nextTexB{};
    rhi::resource::Texture* const reusedTexA = pool.acquireTexture(cmdList, texDesc, nextTexA);
    rhi::resource::Texture* const reusedTexB = pool.acquireTexture(cmdList, texDesc, nextTexB);
    EXPECT_NE(reusedTexA, reusedTexB);
    EXPECT_TRUE((reusedTexA == texA && reusedTexB == texB) || (reusedTexA == texB && reusedTexB == texA));

    RDGPooledBufferHandle nextBufA{};
    RDGPooledBufferHandle nextBufB{};
    rhi::resource::Buffer* const reusedBufA = pool.acquireBuffer(cmdList, bufDesc, nextBufA);
    rhi::resource::Buffer* const reusedBufB = pool.acquireBuffer(cmdList, bufDesc, nextBufB);
    EXPECT_NE(reusedBufA, reusedBufB);
    EXPECT_TRUE((reusedBufA == bufA && reusedBufB == bufB) || (reusedBufA == bufB && reusedBufB == bufA));

    const RDGResourcePoolStats stats = pool.getStats();
    EXPECT_EQ(stats.pooledTextureCount, 2u);
    EXPECT_EQ(stats.textureCacheHits, 2ULL);
    EXPECT_EQ(stats.textureCacheMisses, 2ULL);
    EXPECT_EQ(stats.pooledBufferCount, 2u);
    EXPECT_EQ(stats.bufferCacheHits, 2ULL);
    EXPECT_EQ(stats.bufferCacheMisses, 2ULL);

    pool.shutdown();
}

TEST_F(RDGResourcePoolTest, AgeBasedEvictionAtDefault60Frames)
{
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    RDGResourcePool pool;
    EXPECT_EQ(pool.getTexturePool().getEvictFrameAge(), kDefaultPoolEvictFrameAge);
    EXPECT_EQ(pool.getBufferPool().getEvictFrameAge(), kDefaultPoolEvictFrameAge);

    pool.beginFrame(0ULL);
    RDGPooledTextureHandle texHandle{};
    RDGPooledBufferHandle bufHandle{};
    ASSERT_NE(pool.acquireTexture(cmdList, makeColorTargetDesc("TempTex", 512, 512), texHandle), nullptr);
    ASSERT_NE(pool.acquireBuffer(cmdList, makeStorageBufferDesc("TempBuf", 1024u, 16u), bufHandle), nullptr);
    EXPECT_EQ(pool.endFrame(), 0u);

    // Unused for frames 1..59: age reaches 59 (< 60), so neither resource is evicted yet.
    for (gp::UInt64 frame = 1ULL; frame < static_cast<gp::UInt64>(kDefaultPoolEvictFrameAge); ++frame)
    {
        pool.beginFrame(frame);
        EXPECT_EQ(pool.endFrame(), 0u);
    }
    EXPECT_TRUE(pool.getTexturePool().isValid(texHandle));
    EXPECT_TRUE(pool.getBufferPool().isValid(bufHandle));

    // Frame 60: age hits 60 -> both idle resources are evicted and their handles become stale.
    pool.beginFrame(static_cast<gp::UInt64>(kDefaultPoolEvictFrameAge));
    EXPECT_EQ(pool.endFrame(), 2u);

    EXPECT_FALSE(pool.getTexturePool().isValid(texHandle));
    EXPECT_FALSE(pool.getBufferPool().isValid(bufHandle));
    EXPECT_EQ(pool.resolveTexture(texHandle), nullptr);
    EXPECT_EQ(pool.resolveBuffer(bufHandle), nullptr);

    const RDGResourcePoolStats stats = pool.getStats();
    EXPECT_EQ(stats.pooledTextureCount, 0u);
    EXPECT_EQ(stats.pooledBufferCount, 0u);
    EXPECT_EQ(stats.textureEvictions, 1ULL);
    EXPECT_EQ(stats.bufferEvictions, 1ULL);

    rhi::resource::ResourceDeletionQueue::flushPendingDeletes(true);
#if GP_RHI_ENABLE_RESOURCE_INFO
    EXPECT_EQ(rhi::resource::Resource::getTrackedResourceCount(), m_baselineTrackedResources);
#endif
}

TEST_F(RDGResourcePoolTest, ExtractedResourcesSurviveEvictionAndReturnToPoolOnRelease)
{
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    RDGResourcePool pool;

    const rhi::resource::TextureCreateDesc hiZDesc =
        makeColorTargetDesc("HiZHistory", 1024, 1024, rhi::PixelFormat::R8G8B8A8_UNorm);
    const rhi::resource::BufferCreateDesc argsDesc = makeStorageBufferDesc("IndirectHistory", 256u, 4u);

    // Frame 0: acquire and extract both texture and buffer as cross-frame history resources.
    pool.beginFrame(0ULL);
    RDGPooledTextureHandle extractedTexHandle{};
    RDGPooledBufferHandle extractedBufHandle{};
    rhi::resource::Texture* const extractedTex = pool.acquireTexture(cmdList, hiZDesc, extractedTexHandle);
    rhi::resource::Buffer* const extractedBuf = pool.acquireBuffer(cmdList, argsDesc, extractedBufHandle);
    ASSERT_NE(extractedTex, nullptr);
    ASSERT_NE(extractedBuf, nullptr);

    ASSERT_TRUE(pool.extractTexture(
        extractedTexHandle, rhi::sync::ResourceAccess::SRVCompute, rhi::sync::PipelineStage::AsyncCompute
    ));
    ASSERT_TRUE(pool.extractBuffer(
        extractedBufHandle, rhi::sync::ResourceAccess::IndirectArgs, rhi::sync::PipelineStage::Graphics
    ));
    EXPECT_TRUE(pool.getTexturePool().isExtracted(extractedTexHandle));
    EXPECT_TRUE(pool.getBufferPool().isExtracted(extractedBufHandle));
    EXPECT_EQ(pool.endFrame(), 0u);

    // Frame 1: requesting identical descriptors must allocate separate transient instances (never hijack extracted!).
    pool.beginFrame(1ULL);
    RDGPooledTextureHandle scratchTexHandle{};
    RDGPooledBufferHandle scratchBufHandle{};
    rhi::resource::Texture* const scratchTex = pool.acquireTexture(cmdList, hiZDesc, scratchTexHandle);
    rhi::resource::Buffer* const scratchBuf = pool.acquireBuffer(cmdList, argsDesc, scratchBufHandle);
    ASSERT_NE(scratchTex, nullptr);
    ASSERT_NE(scratchBuf, nullptr);
    EXPECT_NE(scratchTex, extractedTex);
    EXPECT_NE(scratchBuf, extractedBuf);
    EXPECT_EQ(pool.endFrame(), 0u);

    // Advance well past the 60-frame eviction window: scratch resources evict, extracted resources stay pinned!
    for (gp::UInt64 frame = 2ULL; frame <= 100ULL; ++frame)
    {
        pool.beginFrame(frame);
        static_cast<void>(pool.endFrame());
    }

    EXPECT_FALSE(pool.getTexturePool().isValid(scratchTexHandle));
    EXPECT_FALSE(pool.getBufferPool().isValid(scratchBufHandle));
    EXPECT_TRUE(pool.getTexturePool().isValid(extractedTexHandle));
    EXPECT_TRUE(pool.getBufferPool().isValid(extractedBufHandle));
    EXPECT_EQ(pool.resolveTexture(extractedTexHandle), extractedTex);
    EXPECT_EQ(pool.resolveBuffer(extractedBufHandle), extractedBuf);
    EXPECT_EQ(pool.getTexturePool().getLastAccess(extractedTexHandle), rhi::sync::ResourceAccess::SRVCompute);
    EXPECT_EQ(pool.getTexturePool().getLastPipeline(extractedTexHandle), rhi::sync::PipelineStage::AsyncCompute);
    EXPECT_EQ(pool.getBufferPool().getLastAccess(extractedBufHandle), rhi::sync::ResourceAccess::IndirectArgs);

    // Release extracted pins: resources stay alive and seamlessly re-enter the reusable transient pool!
    ASSERT_TRUE(pool.releaseExtractedTexture(extractedTexHandle));
    ASSERT_TRUE(pool.releaseExtractedBuffer(extractedBufHandle));
    EXPECT_FALSE(pool.releaseExtractedTexture(extractedTexHandle));
    EXPECT_FALSE(pool.releaseExtractedBuffer(extractedBufHandle));
    EXPECT_FALSE(pool.getTexturePool().isExtracted(extractedTexHandle));
    EXPECT_FALSE(pool.getBufferPool().isExtracted(extractedBufHandle));

    pool.beginFrame(101ULL);
    RDGPooledTextureHandle reusedTexHandle{};
    RDGPooledBufferHandle reusedBufHandle{};
    rhi::resource::Texture* const reusedTex = pool.acquireTexture(cmdList, hiZDesc, reusedTexHandle);
    rhi::resource::Buffer* const reusedBuf = pool.acquireBuffer(cmdList, argsDesc, reusedBufHandle);
    EXPECT_EQ(reusedTex, extractedTex);
    EXPECT_EQ(reusedBuf, extractedBuf);
    EXPECT_EQ(reusedTexHandle, extractedTexHandle);
    EXPECT_EQ(reusedBufHandle, extractedBufHandle);

    pool.shutdown();
}

TEST_F(RDGResourcePoolTest, BufferDescriptorMatchingAndZeroLeakShutdown)
{
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    RDGResourcePool pool;

    pool.beginFrame(0ULL);

    RDGPooledBufferHandle hSizeA{};
    RDGPooledBufferHandle hStrideB{};
    RDGPooledBufferHandle hUsageC{};
    rhi::resource::Buffer* const bA = pool.acquireBuffer(cmdList, makeStorageBufferDesc("BufA", 2048u, 16u), hSizeA);
    rhi::resource::Buffer* const bB = pool.acquireBuffer(cmdList, makeStorageBufferDesc("BufB", 2048u, 32u), hStrideB);
    rhi::resource::Buffer* const bC = pool.acquireBuffer(
        cmdList,
        makeStorageBufferDesc(
            "BufC",
            2048u,
            16u,
            rhi::resource::BufferUsageFlags::DrawIndirect | rhi::resource::BufferUsageFlags::UnorderedAccess
        ),
        hUsageC
    );

    ASSERT_NE(bA, nullptr);
    ASSERT_NE(bB, nullptr);
    ASSERT_NE(bC, nullptr);
    EXPECT_NE(bA, bB);
    EXPECT_NE(bA, bC);
    EXPECT_NE(bB, bC);
    ASSERT_TRUE(pool.extractBuffer(hSizeA));

    // Shutdown releases both transient and extracted entries with zero leaks after deletion flush.
    pool.shutdown();
    EXPECT_EQ(pool.getStats().pooledBufferCount, 0u);
    EXPECT_EQ(pool.getStats().extractedBufferCount, 0u);
    EXPECT_FALSE(pool.getBufferPool().isValid(hSizeA));
    EXPECT_EQ(pool.resolveBuffer(hSizeA), nullptr);

    rhi::resource::ResourceDeletionQueue::flushPendingDeletes(true);
#if GP_RHI_ENABLE_RESOURCE_INFO
    EXPECT_EQ(rhi::resource::Resource::getTrackedResourceCount(), m_baselineTrackedResources);
#endif
}

}   // namespace gp::rdg::tests
