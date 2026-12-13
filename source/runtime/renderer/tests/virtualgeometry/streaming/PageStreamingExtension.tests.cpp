// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// The extension binds the page pool and the feedback ring into the frame graph and commits the feedback slot after the
// frame; the null RHI's shared lock memory stands in for the GPU writing feedback.

#include "virtualgeometry/streaming/PageStreamingExtension.hpp"
#include "../../support/RendererTestRHI.hpp"
#include "builder/RDGBlackboard.hpp"
#include "builder/RDGBuilder.hpp"
#include "geometry/ClusterPageFeedback.hpp"
#include "memory/allocators/LinearAllocator.hpp"
#include "resources/GpuResourceManager.hpp"
#include "resources/GpuUploader.hpp"
#include "scene/GpuScene.hpp"
#include "scene/RenderScene.hpp"
#include "scene/RenderView.hpp"
#include "virtualgeometry/streaming/GeometryPagePool.hpp"
#include "virtualgeometry/streaming/PageStreamingFrameData.hpp"
#include "virtualgeometry/streaming/PageStreamingManager.hpp"
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

/// @brief Null RHI, a resource manager with its page pool, an optional streaming manager and an open graph.
class PageStreamingExtensionTest : public ::testing::Test
{
protected:
    virtual void SetUp() override
    {
        ASSERT_TRUE(m_rhi.initialize(rhi::kNullRHIModuleName));
        m_uploader = gp::makeUnique<GpuUploader>();
        m_resources = gp::makeUnique<GpuResourceManager>();
        m_builder.beginGraph(m_arena, 0ULL);
    }

    virtual void TearDown() override
    {
        m_builder.endGraph();
        if (m_resources != nullptr)
        {
            m_resources->setPageStreamingManager(nullptr);
        }
        m_manager.reset();
        m_resources.reset();
        m_uploader.reset();
    }

    /// @brief Creates a streaming manager on the resource manager's page pool and hands it to the resources.
    void attachManager() noexcept
    {
        PageStreamingManagerDesc desc{};
        desc.pagePool = &m_resources->getPagePool();
        desc.uploader = m_uploader.get();
        desc.maxRequestsPerFrame = 16u;
        m_manager = gp::makeUnique<PageStreamingManager>(desc);
        m_resources->setPageStreamingManager(m_manager.get());
    }

    /// @brief Runs the extension's scene update and pre-render hooks for one view.
    /// @param[in,out] extension Extension under test.
    void beginFrame(PageStreamingExtension& extension) noexcept
    {
        const RenderView view{};
        extension.onSceneUpdate(m_scene, *m_resources, m_gpuScene);
        extension.preRender(m_builder, gp::ConstVectorView<RenderView>(&view, 1u));
    }

    /// @brief Writes `count` feedback entries into the active ring slot as the GPU traversal would.
    /// @param[in] count Entries to write.
    void writeGpuFeedback(const UInt32 count) noexcept
    {
        rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
        rhi::resource::Buffer* const buffer = m_manager->getActiveFeedbackBuffer();
        const UInt32 bytes =
            static_cast<UInt32>(sizeof(rendercore::PageFeedbackHeader) + count * sizeof(rendercore::PageFeedbackEntry));
        void* const mapped = cmdList.lockBuffer(buffer, 0u, bytes, rhi::resource::ResourceLockMode::WriteOnly);
        ASSERT_NE(mapped, nullptr);
        rendercore::PageFeedbackHeader header{};
        header.requestCount = count;
        header.capacity = 16u;
        gp::memory::copyMemory(mapped, &header, sizeof(header));
        for (UInt32 i = 0u; i < count; ++i)
        {
            const rendercore::PageFeedbackEntry entry{ 1000u + i, 1u };
            gp::memory::copyMemory(
                static_cast<UInt8*>(mapped) + sizeof(header) + i * sizeof(entry), &entry, sizeof(entry)
            );
        }
        cmdList.unlockBuffer(buffer);
    }

    ValidationRHIScope m_rhi{};
    alignas(64) gp::Byte m_arenaStorage[64 * 1024]{};
    gp::memory::LinearAllocator m_arena{ m_arenaStorage, sizeof(m_arenaStorage), "PageStreamingExtensionTest" };
    gp::rdg::RDGBuilder m_builder;
    gp::UniquePtr<GpuUploader> m_uploader{};   ///< Created after the RHI: it records buffers on construction.
    gp::UniquePtr<GpuResourceManager> m_resources{};
    gp::UniquePtr<PageStreamingManager> m_manager{};
    RenderScene m_scene{};
    GpuScene m_gpuScene{};
};

}   // namespace

TEST_F(PageStreamingExtensionTest, SceneUpdateCapturesTheResourcesStreamingManager)
{
    PageStreamingExtension extension{};
    EXPECT_EQ(extension.getManager(), nullptr);

    extension.onSceneUpdate(m_scene, *m_resources, m_gpuScene);
    EXPECT_EQ(extension.getManager(), nullptr);

    attachManager();
    ASSERT_TRUE(m_manager->isValid());
    extension.onSceneUpdate(m_scene, *m_resources, m_gpuScene);
    EXPECT_EQ(extension.getManager(), m_manager.get());
}

TEST_F(PageStreamingExtensionTest, PreRenderBindsThePagePoolWithoutAFeedbackRingWhenNothingStreams)
{
    PageStreamingExtension extension{};
    beginFrame(extension);

    const PageStreamingFrameData* const frameData = m_builder.getBlackboard().tryGet<PageStreamingFrameData>();
    ASSERT_NE(frameData, nullptr);
    ASSERT_TRUE(m_resources->getPagePool().isValid());
    EXPECT_TRUE(frameData->pagePool.isValid());
    EXPECT_TRUE(frameData->residencyTable.isValid());
    EXPECT_EQ(frameData->residencyCapacity, m_resources->getPagePool().getStats().maxVirtualPages);
    EXPECT_FALSE(frameData->feedbackRing.isValid());
    EXPECT_FALSE(frameData->isFeedbackWritten);
    EXPECT_FALSE(frameData->canStream());
}

TEST_F(PageStreamingExtensionTest, PreRenderBindsTheActiveFeedbackRingOfAValidManager)
{
    attachManager();
    PageStreamingExtension extension{};
    beginFrame(extension);

    const PageStreamingFrameData& frameData = m_builder.getBlackboard().get<PageStreamingFrameData>();
    EXPECT_TRUE(frameData.feedbackRing.isValid());
    EXPECT_TRUE(frameData.canStream());
}

TEST_F(PageStreamingExtensionTest, PreRenderBeforeAnySceneUpdatePublishesEmptyBindings)
{
    PageStreamingExtension extension{};
    const RenderView view{};
    extension.preRender(m_builder, gp::ConstVectorView<RenderView>(&view, 1u));

    const PageStreamingFrameData& frameData = m_builder.getBlackboard().get<PageStreamingFrameData>();
    EXPECT_FALSE(frameData.pagePool.isValid());
    EXPECT_FALSE(frameData.residencyTable.isValid());
    EXPECT_EQ(frameData.residencyCapacity, 0u);
    EXPECT_FALSE(frameData.canStream());
}

TEST_F(PageStreamingExtensionTest, PostRenderCommitsTheFeedbackSlotOnlyWhenTheFrameWroteIt)
{
    attachManager();
    PageStreamingExtension extension{};
    beginFrame(extension);
    writeGpuFeedback(3u);

    // Not written this frame: the slot stays idle, so an immediate readback finds nothing.
    extension.postRender(m_builder);
    m_manager->update(true, false);
    EXPECT_EQ(m_manager->getStats().totalFeedbackRequests, 0u);

    writeGpuFeedback(3u);
    m_builder.getBlackboard().get<PageStreamingFrameData>().isFeedbackWritten = true;
    extension.postRender(m_builder);
    m_manager->update(true, false);
    EXPECT_EQ(m_manager->getStats().totalFeedbackRequests, 3u);
}

TEST_F(PageStreamingExtensionTest, PostRenderWithoutPreRenderIsANoOp)
{
    attachManager();
    PageStreamingExtension extension{};
    extension.onSceneUpdate(m_scene, *m_resources, m_gpuScene);

    extension.postRender(m_builder);
    m_manager->update(true, false);
    EXPECT_EQ(m_manager->getStats().totalFeedbackRequests, 0u);
}

TEST_F(PageStreamingExtensionTest, ReleaseForgetsTheBindings)
{
    attachManager();
    PageStreamingExtension extension{};
    extension.onSceneUpdate(m_scene, *m_resources, m_gpuScene);
    ASSERT_NE(extension.getManager(), nullptr);

    extension.release();
    EXPECT_EQ(extension.getManager(), nullptr);

    const RenderView view{};
    extension.preRender(m_builder, gp::ConstVectorView<RenderView>(&view, 1u));
    EXPECT_FALSE(m_builder.getBlackboard().get<PageStreamingFrameData>().pagePool.isValid());
}

}   // namespace gp::renderer::tests
