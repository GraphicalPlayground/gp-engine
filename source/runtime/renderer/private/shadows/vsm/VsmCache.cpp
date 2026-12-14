// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "shadows/vsm/VsmCache.hpp"
#include "maths/vector/Vector3.hpp"
#include "scene/GpuScene.hpp"
#include "scene/RenderSceneTypes.hpp"
#include "shadows/vsm/VsmPagePool.hpp"

namespace gp::renderer
{

VsmCacheInvalidationStats invalidateVsmCacheFromGpuScene(VsmPhysicalPagePool& pool, const GpuScene& gpuScene) noexcept
{
    VsmCacheInvalidationStats stats{};
    const gp::ConstVectorView<GpuSceneDirtyBoundsRecord> records = gpuScene.getDirtyBoundsRecords();
    const UInt32 castShadowBit = static_cast<UInt32>(RenderInstanceFlags::CastShadows);
    const UInt32 dynamicBit = static_cast<UInt32>(RenderInstanceFlags::Dynamic);

    for (USize i = 0u; i < records.size(); ++i)
    {
        const GpuSceneDirtyBoundsRecord& rec = records[i];
        ++stats.instancesProcessed;
        if ((rec.flags & castShadowBit) == 0u)
        {
            continue;
        }

        const bool isDynamic = (rec.flags & dynamicBit) != 0u;

        // Invalidate previous-frame bounds when the instance existed previously (`radius > 0`).
        if (rec.prevBounds[3] > 0.0f)
        {
            const Float32 r = rec.prevBounds[3];
            const math::Vector3F minCorner{ rec.prevBounds[0] - r, rec.prevBounds[1] - r, rec.prevBounds[2] - r };
            const math::Vector3F maxCorner{ rec.prevBounds[0] + r, rec.prevBounds[1] + r, rec.prevBounds[2] + r };
            if (isDynamic)
            {
                pool.invalidateDynamicBounds(minCorner, maxCorner);
                ++stats.dynamicBoundsInvalidated;
            }
            else
            {
                pool.invalidateStaticBounds(minCorner, maxCorner);
                ++stats.staticBoundsInvalidated;
            }
        }

        // Invalidate current-frame bounds when the instance is still live (`radius > 0`).
        if (rec.currBounds[3] > 0.0f)
        {
            const Float32 r = rec.currBounds[3];
            const math::Vector3F minCorner{ rec.currBounds[0] - r, rec.currBounds[1] - r, rec.currBounds[2] - r };
            const math::Vector3F maxCorner{ rec.currBounds[0] + r, rec.currBounds[1] + r, rec.currBounds[2] + r };
            if (isDynamic)
            {
                pool.invalidateDynamicBounds(minCorner, maxCorner);
                ++stats.dynamicBoundsInvalidated;
            }
            else
            {
                pool.invalidateStaticBounds(minCorner, maxCorner);
                ++stats.staticBoundsInvalidated;
            }
        }
    }

    return stats;
}

void partitionDirtyVsmPages(
    const VsmPhysicalPagePool& pool,
    gp::Vector<VsmDirtyPageRecord>& outStaticPages,
    gp::Vector<VsmDirtyPageRecord>& outDynamicPages
) noexcept
{
    outStaticPages.clear();
    outDynamicPages.clear();

    const gp::ConstVectorView<VsmDirtyPageRecord> dirtyPages = pool.getDirtyPages();
    const UInt32 staticBit = static_cast<UInt32>(VsmPageFlags::DirtyStatic);
    const UInt32 dynamicBit = static_cast<UInt32>(VsmPageFlags::DirtyDynamic);

    for (USize i = 0u; i < dirtyPages.size(); ++i)
    {
        const VsmDirtyPageRecord& rec = dirtyPages[i];
        const UInt32 entry = pool.getPageTableEntry(rec.vsmId, rec.pageX, rec.pageY);
        if ((entry & staticBit) != 0u)
        {
            outStaticPages.pushBack(rec);
        }
        if ((entry & dynamicBit) != 0u)
        {
            outDynamicPages.pushBack(rec);
        }
    }
}

}   // namespace gp::renderer
