// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "virtualgeometry/streaming/PageDependencyTracker.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "maths/base/Arithmetic.hpp"

namespace gp::renderer
{

PageDependencyTracker::PageDependencyTracker(const UInt32 maxVirtualPages) noexcept
{
    m_pageMeshBase.resize(maxVirtualPages, rendercore::kInvalidVirtualPageId);
}

bool PageDependencyTracker::registerMesh(const VirtualPageRange& range, const PageDependencyDesc& desc) noexcept
{
    if (!range.isValid() || static_cast<UInt64>(range.baseVirtualPageId) + range.pageCount > m_pageMeshBase.size() ||
        m_meshes.contains(range.baseVirtualPageId))
    {
        return false;
    }
    const UInt32 pageCount = range.pageCount;

    MeshDependencies mesh{};
    mesh.baseVirtualPageId = range.baseVirtualPageId;
    mesh.pageCount = pageCount;

    // Trust boundary: the tables come from a cooked asset. A cycle in parent edges would park pages forever.
    if (!desc.ranges.isEmpty())
    {
        if (desc.ranges.size() != pageCount)
        {
            return false;
        }
        for (UInt32 p = 0u; p < pageCount; ++p)
        {
            const rendercore::ClusterPageDependencyRange& r = desc.ranges[p];
            const UInt64 end = static_cast<UInt64>(r.firstDependency) + r.parentCount + r.partCount;
            if (end > desc.pages.size())
            {
                return false;
            }
            for (UInt32 i = 0u; i < r.parentCount + r.partCount; ++i)
            {
                const UInt32 dep = desc.pages[r.firstDependency + i];
                const bool isParent = i < r.parentCount;
                if (dep == p || dep >= pageCount || (isParent && dep > p))
                {
                    return false;
                }
            }
        }
        mesh.ranges.assign(desc.ranges.data(), desc.ranges.size());
        mesh.dependencyVirtualPages.resize(desc.pages.size());
        for (USize i = 0u; i < desc.pages.size(); ++i)
        {
            mesh.dependencyVirtualPages[i] = range.baseVirtualPageId + desc.pages[i];
        }
    }

    // Group parts: unique (page, group) pairs from the per-cluster fixups, bucketed per page.
    UInt32 groupCount = 0u;
    gp::Vector<UInt64> pageGroupKeys;
    pageGroupKeys.reserve(desc.fixups.size());
    for (USize c = 0u; c < desc.fixups.size(); ++c)
    {
        const rendercore::ClusterPageFixupEntry& fixup = desc.fixups[c];
        if (fixup.pageIndex >= pageCount)
        {
            return false;
        }
        groupCount = gp::math::max(groupCount, fixup.groupIndex + 1u);
        pageGroupKeys.pushBack((static_cast<UInt64>(fixup.pageIndex) << 32u) | fixup.groupIndex);
    }
    static_cast<void>(pageGroupKeys.sortAndDeduplicate());

    mesh.pageGroupOffsets.resize(pageCount + 1u, 0u);
    mesh.pageGroups.resize(pageGroupKeys.size());
    mesh.groupPartCount.resize(groupCount, 0u);
    mesh.groupResidentParts.resize(groupCount, 0u);
    mesh.pageResident.resize(pageCount, 0u);
    for (USize i = 0u; i < pageGroupKeys.size(); ++i)
    {
        const UInt32 page = static_cast<UInt32>(pageGroupKeys[i] >> 32u);
        const UInt32 group = static_cast<UInt32>(pageGroupKeys[i] & 0xFFFFFFFFu);
        mesh.pageGroups[i] = group;
        ++mesh.pageGroupOffsets[page + 1u];
        ++mesh.groupPartCount[group];
    }
    for (UInt32 p = 0u; p < pageCount; ++p)
    {
        mesh.pageGroupOffsets[p + 1u] += mesh.pageGroupOffsets[p];
    }

    for (UInt32 p = 0u; p < pageCount; ++p)
    {
        m_pageMeshBase[range.baseVirtualPageId + p] = range.baseVirtualPageId;
    }
    m_meshes.insert(range.baseVirtualPageId, std::move(mesh));
    return true;
}

void PageDependencyTracker::unregisterMesh(const VirtualPageRange& range) noexcept
{
    if (!m_meshes.remove(range.baseVirtualPageId))
    {
        return;
    }
    for (UInt32 p = 0u; p < range.pageCount; ++p)
    {
        m_pageMeshBase[range.baseVirtualPageId + p] = rendercore::kInvalidVirtualPageId;
    }
}

gp::ConstVectorView<UInt32> PageDependencyTracker::getParentDependencies(const UInt32 virtualPageId) const noexcept
{
    UInt32 local = 0u;
    const MeshDependencies* const mesh = findMesh(virtualPageId, local);
    if (mesh == nullptr || mesh->ranges.isEmpty())
    {
        return {};
    }
    const rendercore::ClusterPageDependencyRange& r = mesh->ranges[local];
    return gp::ConstVectorView<UInt32>(mesh->dependencyVirtualPages.data() + r.firstDependency, r.parentCount);
}

gp::ConstVectorView<UInt32> PageDependencyTracker::getPartDependencies(const UInt32 virtualPageId) const noexcept
{
    UInt32 local = 0u;
    const MeshDependencies* const mesh = findMesh(virtualPageId, local);
    if (mesh == nullptr || mesh->ranges.isEmpty())
    {
        return {};
    }
    const rendercore::ClusterPageDependencyRange& r = mesh->ranges[local];
    return gp::ConstVectorView<UInt32>(
        mesh->dependencyVirtualPages.data() + r.firstDependency + r.parentCount, r.partCount
    );
}

void PageDependencyTracker::onPageResident(const UInt32 virtualPageId) noexcept
{
    UInt32 local = 0u;
    MeshDependencies* const mesh = findMesh(virtualPageId, local);
    if (mesh == nullptr || mesh->pageResident[local] != 0u)
    {
        return;
    }
    mesh->pageResident[local] = 1u;
    for (UInt32 i = mesh->pageGroupOffsets[local]; i < mesh->pageGroupOffsets[local + 1u]; ++i)
    {
        ++mesh->groupResidentParts[mesh->pageGroups[i]];
    }
}

void PageDependencyTracker::onPageReleased(const UInt32 virtualPageId) noexcept
{
    UInt32 local = 0u;
    MeshDependencies* const mesh = findMesh(virtualPageId, local);
    if (mesh == nullptr || mesh->pageResident[local] == 0u)
    {
        return;
    }
    mesh->pageResident[local] = 0u;
    for (UInt32 i = mesh->pageGroupOffsets[local]; i < mesh->pageGroupOffsets[local + 1u]; ++i)
    {
        --mesh->groupResidentParts[mesh->pageGroups[i]];
    }
}

bool PageDependencyTracker::isGroupLoaded(const UInt32 baseVirtualPageId, const UInt32 groupIndex) const noexcept
{
    const MeshDependencies* const mesh = m_meshes.findPtr(baseVirtualPageId);
    if (mesh == nullptr || groupIndex >= mesh->groupPartCount.size())
    {
        return false;
    }
    const UInt32 parts = mesh->groupPartCount[groupIndex];
    return parts > 0u && mesh->groupResidentParts[groupIndex] == parts;
}

void PageDependencyTracker::addRequest(
    const UInt32 virtualPageId, const UInt32 priority, gp::Map<UInt32, UInt32>& inOutPriorities
) const noexcept
{
    raiseWithParents(virtualPageId, priority, inOutPriorities);
    const gp::ConstVectorView<UInt32> parts = getPartDependencies(virtualPageId);
    for (USize i = 0u; i < parts.size(); ++i)
    {
        raiseWithParents(parts[i], priority, inOutPriorities);
    }
}

const PageDependencyTracker::MeshDependencies*
    PageDependencyTracker::findMesh(const UInt32 virtualPageId, UInt32& outLocalPage) const noexcept
{
    outLocalPage = 0u;
    if (virtualPageId >= m_pageMeshBase.size() || m_pageMeshBase[virtualPageId] == rendercore::kInvalidVirtualPageId)
    {
        return nullptr;
    }
    const UInt32 base = m_pageMeshBase[virtualPageId];
    outLocalPage = virtualPageId - base;
    return m_meshes.findPtr(base);
}

PageDependencyTracker::MeshDependencies*
    PageDependencyTracker::findMesh(const UInt32 virtualPageId, UInt32& outLocalPage) noexcept
{
    const PageDependencyTracker* const self = this;
    return const_cast<MeshDependencies*>(self->findMesh(virtualPageId, outLocalPage));
}

void PageDependencyTracker::raiseWithParents(
    const UInt32 virtualPageId, const UInt32 priority, gp::Map<UInt32, UInt32>& inOutPriorities
) const noexcept
{
    UInt32* const existing = inOutPriorities.findPtr(virtualPageId);
    if (existing != nullptr)
    {
        // Its ancestors already hold at least `*existing + 1` from the walk that set it.
        if (*existing >= priority)
        {
            return;
        }
        *existing = priority;
    }
    else
    {
        inOutPriorities.insert(virtualPageId, priority);
    }

    const UInt32 parentPriority = (priority == 0xFFFFFFFFu) ? priority : priority + 1u;
    const gp::ConstVectorView<UInt32> parents = getParentDependencies(virtualPageId);
    for (USize i = 0u; i < parents.size(); ++i)
    {
        raiseWithParents(parents[i], parentPriority, inOutPriorities);
    }
}

}   // namespace gp::renderer
