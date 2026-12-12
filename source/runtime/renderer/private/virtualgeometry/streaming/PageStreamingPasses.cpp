// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

/// @file PageStreamingPasses.cpp
/// @brief Virtual geometry page streaming inputs of the culling stage (`NG-304` / `NG-305`): the resident page pool,
///        its residency table and the GPU feedback ring the cluster DAG traversal writes page requests into.

#include "virtualgeometry/streaming/PageStreamingPasses.hpp"
#include "builder/RDGBuilder.hpp"
#include "geometry/ClusterPageResidency.hpp"
#include "resources/GeometryPool.hpp"
#include "virtualgeometry/streaming/GeometryPagePool.hpp"
#include "virtualgeometry/streaming/PageStreamingManager.hpp"

namespace gp::renderer::deferred
{

void importPageStreaming(
    gp::rdg::RDGBuilder& builder,
    const GeometryPagePool& pagePool,
    PageStreamingManager* const pageStreamer,
    CullingData& outCulling
) noexcept
{
    constexpr ResourceAccess kPageReadAccess = ResourceAccess::SRVCompute | ResourceAccess::SRVGraphicsNonPixel;
    if (pagePool.isValid())
    {
        outCulling.pagePoolBuffer = builder.importExternalBuffer(
            "GeometryPagePool.Pages", pagePool.getPageBuffer(), kPageReadAccess, kPageReadAccess
        );
        outCulling.pageResidencyTable = builder.importExternalBuffer(
            "GeometryPagePool.Residency", pagePool.getResidencyBuffer(), kPageReadAccess, kPageReadAccess
        );
        outCulling.pageResidencyCapacity = pagePool.getStats().maxVirtualPages;
    }
    if (pageStreamer != nullptr && pageStreamer->isValid() && pageStreamer->getActiveFeedbackBuffer() != nullptr)
    {
        outCulling.pageFeedbackRing = builder.importExternalBuffer(
            "PageStreaming.FeedbackRing",
            pageStreamer->getActiveFeedbackBuffer(),
            ResourceAccess::UAVCompute,
            ResourceAccess::UAVCompute
        );
        outCulling.usePageStreaming = outCulling.clusterPageFixups.isValid() && outCulling.pagePoolBuffer.isValid() &&
                                      outCulling.pageResidencyTable.isValid() && outCulling.pageFeedbackRing.isValid();
    }

    if (!outCulling.pageResidencyTable.isValid())
    {
        outCulling.pageResidencyTable = builder.createBuffer(
            "PageResidencyFallback",
            gp::rhi::resource::BufferCreateDesc::createStructured(
                "PageResidencyFallback",
                static_cast<gp::UInt32>(sizeof(rendercore::PageResidencyEntry)),
                static_cast<gp::UInt32>(sizeof(rendercore::PageResidencyEntry))
            )
                .addUsage(gp::rhi::resource::BufferUsageFlags::ShaderResource)
        );
        outCulling.pageResidencyCapacity = 1u;
    }
    if (!outCulling.pageFeedbackRing.isValid())
    {
        outCulling.pageFeedbackRing = builder.createBuffer(
            "PageFeedbackFallback",
            gp::rhi::resource::BufferCreateDesc::createByteAddress("PageFeedbackFallback", 32u, 4u)
                .addUsage(gp::rhi::resource::BufferUsageFlags::UnorderedAccess)
        );
    }
    if (!outCulling.pagePoolBuffer.isValid())
    {
        outCulling.pagePoolBuffer = builder.createBuffer(
            "PagePoolFallback",
            gp::rhi::resource::BufferCreateDesc::createByteAddress("PagePoolFallback", 64u, 4u)
                .addUsage(gp::rhi::resource::BufferUsageFlags::ShaderResource)
        );
    }
    if (!outCulling.clusterPageFixups.isValid())
    {
        outCulling.clusterPageFixups = builder.createBuffer(
            "ClusterPageFixupFallback",
            gp::rhi::resource::BufferCreateDesc::createStructured(
                "ClusterPageFixupFallback",
                GeometryPool::getArenaStride(GeometryArena::ClusterPageFixup),
                GeometryPool::getArenaStride(GeometryArena::ClusterPageFixup)
            )
                .addUsage(gp::rhi::resource::BufferUsageFlags::ShaderResource)
        );
        outCulling.clusterPageFixupCapacity = 1u;
    }
}

}   // namespace gp::renderer::deferred
