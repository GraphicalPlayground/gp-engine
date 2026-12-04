// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "component/ComponentRegistry.hpp"
#include "diagnostics/AssertionMacros.hpp"

namespace gp::ecs
{

ComponentId ComponentRegistry::registerComponent(const ComponentTypeInfo& info) noexcept
{
    GP_ASSERT(info.size > 0u && info.alignment > 0u, "Component size and alignment must be non-zero.");

    if (const ComponentId* const existing = m_idsByNameHash.findPtr(info.nameHash))
    {
        const ComponentTypeInfo& known = m_infos[*existing];
        GP_ASSERT(
            known.size == info.size && known.alignment == info.alignment,
            "Two different component types share the same name hash."
        );
        return *existing;
    }

    if (m_count >= kMaxComponents)
    {
        return kInvalidComponentId;
    }

    const ComponentId id = static_cast<ComponentId>(m_count++);
    m_infos[id] = info;
    m_idsByNameHash.insert(info.nameHash, id);
    return id;
}

ComponentId ComponentRegistry::find(const UInt64 nameHash) const noexcept
{
    const ComponentId* const id = m_idsByNameHash.findPtr(nameHash);
    return id != nullptr ? *id : kInvalidComponentId;
}

const ComponentTypeInfo& ComponentRegistry::getInfo(const ComponentId id) const noexcept
{
    GP_ASSERT(id < m_count, "Component id is not registered.");
    return m_infos[id];
}

UInt32 ComponentRegistry::getCount() const noexcept
{
    return m_count;
}

}   // namespace gp::ecs
