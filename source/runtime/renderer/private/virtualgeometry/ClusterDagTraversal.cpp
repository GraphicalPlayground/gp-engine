// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "virtualgeometry/ClusterDagTraversal.hpp"

namespace gp::renderer
{

ClusterDagTraverseParams makeClusterDagTraverseParams(
    const UInt32 maxQueueItems,
    const UInt32 dagInstanceCount,
    const UInt32 viewCount,
    const UInt32 visibleCapacity,
    const UInt32 drawsPerView,
    const CullPass pass
) noexcept
{
    ClusterDagTraverseParams params{};
    params.queueLimits[0] = maxQueueItems;
    params.queueLimits[1] = dagInstanceCount;
    params.queueLimits[3] = viewCount;
    params.outputLimits[0] = visibleCapacity;
    params.outputLimits[1] = drawsPerView;
    params.outputLimits[2] = static_cast<UInt32>(pass);
    return params;
}

}   // namespace gp::renderer
