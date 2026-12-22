// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "virtualgeometry/streaming/PageStreamingExtension.hpp"
#include "builder/RDGBuilder.hpp"
#include "resources/GpuResourceManager.hpp"
#include "sync/SyncEnums.hpp"
#include "virtualgeometry/streaming/GeometryPagePool.hpp"
#include "virtualgeometry/streaming/PageStreamingFrameData.hpp"
#include "virtualgeometry/streaming/PageStreamingManager.hpp"

namespace gp::renderer
{

void PageStreamingExtension::onSceneUpdate(
    [[maybe_unused]] const RenderScene& scene,
    const GpuResourceManager& resources,
    [[maybe_unused]] const GpuScene& gpuScene
) noexcept
{
    m_pagePool = &resources.getPagePool();
    m_manager = resources.getPageStreamingManager();
}

void PageStreamingExtension::preRender(
    gp::rdg::RDGBuilder& builder, [[maybe_unused]] const gp::ConstVectorView<RenderView> views
) noexcept
{
    using gp::rhi::sync::ResourceAccess;
    PageStreamingFrameData& frameData = builder.getBlackboard().create<PageStreamingFrameData>();

    // Pages and residency are written by uploads outside the graph, which leave them in the traversal's read state.
    constexpr ResourceAccess kPageReadAccess = ResourceAccess::SRVCompute | ResourceAccess::SRVGraphicsNonPixel;
    if (m_pagePool != nullptr && m_pagePool->isValid())
    {
        frameData.pagePool = builder.importExternalBuffer(
            "GeometryPagePool.Pages", m_pagePool->getPageBuffer(), kPageReadAccess, kPageReadAccess
        );
        frameData.residencyTable = builder.importExternalBuffer(
            "GeometryPagePool.Residency", m_pagePool->getResidencyBuffer(), kPageReadAccess, kPageReadAccess
        );
        frameData.residencyCapacity = m_pagePool->getStats().maxVirtualPages;
    }
    if (m_manager != nullptr && m_manager->isValid() && m_manager->getActiveFeedbackBuffer() != nullptr)
    {
        frameData.feedbackRing = builder.importExternalBuffer(
            "PageStreaming.FeedbackRing",
            m_manager->getActiveFeedbackBuffer(),
            ResourceAccess::UAVCompute,
            ResourceAccess::UAVCompute
        );
    }
}

void PageStreamingExtension::postRender(gp::rdg::RDGBuilder& builder) noexcept
{
    const PageStreamingFrameData* const frameData = builder.getBlackboard().tryGet<PageStreamingFrameData>();
    if (frameData != nullptr && frameData->isFeedbackWritten && m_manager != nullptr)
    {
        m_manager->enqueueFeedbackReadback(builder, frameData->feedbackRing);
        m_manager->markFeedbackSlotActive();
    }
}

void PageStreamingExtension::release() noexcept
{
    m_pagePool = nullptr;
    m_manager = nullptr;
}

PageStreamingManager* PageStreamingExtension::getManager() const noexcept
{
    return m_manager;
}

}   // namespace gp::renderer
