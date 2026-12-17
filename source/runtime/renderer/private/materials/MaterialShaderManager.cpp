// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "materials/MaterialShaderManager.hpp"

namespace gp::renderer
{

MaterialShaderId MaterialShaderManager::registerShader(const MaterialShaderDesc& desc) noexcept
{
    if (desc.hlsl.isEmpty())
    {
        return kInvalidMaterialShaderId;
    }

    for (UInt32 i = 0u; i < m_entries.size(); ++i)
    {
        if (m_entries[i].desc.key == desc.key)
        {
            return i + 1u;
        }
    }

    Entry& entry = m_entries.emplaceBack();
    entry.desc = desc;
    return static_cast<MaterialShaderId>(m_entries.size());
}

const MaterialShaderDesc* MaterialShaderManager::getDesc(const MaterialShaderId id) const noexcept
{
    const Entry* const entry = findEntry(id);
    return entry != nullptr ? &entry->desc : nullptr;
}

MaterialShaderState MaterialShaderManager::getState(const MaterialShaderId id) const noexcept
{
    const Entry* const entry = findEntry(id);
    return entry != nullptr ? entry->state : MaterialShaderState::Failed;
}

rdg::ShaderAssetHandle MaterialShaderManager::getShader(const MaterialShaderId id) const noexcept
{
    const Entry* const entry = findEntry(id);
    return (entry != nullptr && entry->state == MaterialShaderState::Ready) ? entry->stages.shade
                                                                            : rdg::ShaderAssetHandle{};
}

const MaterialShaderParameter*
    MaterialShaderManager::findParameter(const MaterialShaderId id, const gp::StringView name) const noexcept
{
    const Entry* const entry = findEntry(id);
    if (entry == nullptr)
    {
        return nullptr;
    }

    for (const MaterialShaderParameter& parameter: entry->desc.parameters)
    {
        if (parameter.name.view() == name)
        {
            return &parameter;
        }
    }
    return nullptr;
}

MaterialShaderId MaterialShaderManager::getNextPendingShader() const noexcept
{
    for (UInt32 i = 0u; i < m_entries.size(); ++i)
    {
        if (m_entries[i].state == MaterialShaderState::Pending)
        {
            return i + 1u;
        }
    }
    return kInvalidMaterialShaderId;
}

const MaterialShaderStages* MaterialShaderManager::getStages(const MaterialShaderId id) const noexcept
{
    const Entry* const entry = findEntry(id);
    return (entry != nullptr && entry->state == MaterialShaderState::Ready) ? &entry->stages : nullptr;
}

void MaterialShaderManager::setCompiled(const MaterialShaderId id, const MaterialShaderStages& stages) noexcept
{
    if (id != kInvalidMaterialShaderId && id <= m_entries.size())
    {
        m_entries[id - 1u].state = MaterialShaderState::Ready;
        m_entries[id - 1u].stages = stages;
    }
}

void MaterialShaderManager::setFailed(const MaterialShaderId id) noexcept
{
    if (id != kInvalidMaterialShaderId && id <= m_entries.size())
    {
        m_entries[id - 1u].state = MaterialShaderState::Failed;
    }
}

UInt32 MaterialShaderManager::getShaderCount() const noexcept
{
    return static_cast<UInt32>(m_entries.size());
}

const MaterialShaderManager::Entry* MaterialShaderManager::findEntry(const MaterialShaderId id) const noexcept
{
    return (id != kInvalidMaterialShaderId && id <= m_entries.size()) ? &m_entries[id - 1u] : nullptr;
}

}   // namespace gp::renderer
