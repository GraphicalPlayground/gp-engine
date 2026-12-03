// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "hotreload/RDGPassRegistry.hpp"
#include "diagnostics/AssertionMacros.hpp"

namespace gp::rdg
{

void RDGPassRegistry::registerPass(
    const RDGFeatureId feature, const RDGBuildFunction build, void* const userData
) noexcept
{
    GP_CHECKF(build != nullptr, "RDGPassRegistry::registerPass() requires a build callback.");
    if (build != nullptr)
    {
        m_entries.pushBack(Entry{ feature, build, userData });
    }
}

gp::UInt32 RDGPassRegistry::unregisterFeature(const RDGFeatureId feature) noexcept
{
    // Stable compaction: surviving entries keep their relative order, so other features' passes do not reorder.
    gp::USize kept = 0u;
    for (gp::USize index = 0u; index < m_entries.size(); ++index)
    {
        if (m_entries[index].feature != feature)
        {
            m_entries[kept++] = m_entries[index];
        }
    }
    const gp::USize removed = m_entries.size() - kept;
    if (removed > 0u)
    {
        m_entries.removeAt(kept, removed);
    }
    return static_cast<gp::UInt32>(removed);
}

void RDGPassRegistry::reset() noexcept
{
    m_entries.clear();
}

void RDGPassRegistry::addPasses(RDGBuilder& builder, const RDGTextureHandle backBuffer) const noexcept
{
    for (const Entry& entry: m_entries)
    {
        entry.build(builder, backBuffer, entry.userData);
    }
}

gp::UInt32 RDGPassRegistry::getPassCount(const RDGFeatureId feature) const noexcept
{
    gp::UInt32 count = 0u;
    for (const Entry& entry: m_entries)
    {
        count += entry.feature == feature ? 1u : 0u;
    }
    return count;
}

}   // namespace gp::rdg
