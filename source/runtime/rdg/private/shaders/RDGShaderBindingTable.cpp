// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "shaders/RDGShaderBindingTable.hpp"

namespace gp::rdg
{

namespace
{

/// @brief Strict weak ordering of bindings by name hash (the table's sort key).
/// @param[in] lhs Left binding.
/// @param[in] rhs Right binding.
/// @return True when `lhs` sorts before `rhs`.
[[nodiscard]] bool isHashLess(const RDGShaderBinding& lhs, const RDGShaderBinding& rhs) noexcept
{
    return lhs.nameHash < rhs.nameHash;
}

}   // namespace

bool RDGShaderBindingTable::addBinding(const RDGShaderBinding& binding) noexcept
{
    const gp::USize index = m_bindings.lowerBound(binding, &isHashLess);
    if (index < m_bindings.size() && m_bindings[index].nameHash == binding.nameHash)
    {
        return false;
    }
    static_cast<void>(m_bindings.insert(m_bindings.cbegin() + index, binding));
    return true;
}

const RDGShaderBinding* RDGShaderBindingTable::findByHash(const gp::UInt64 nameHash) const noexcept
{
    RDGShaderBinding key{};
    key.nameHash = nameHash;
    const gp::USize index = m_bindings.lowerBound(key, &isHashLess);
    if (index < m_bindings.size() && m_bindings[index].nameHash == nameHash)
    {
        return &m_bindings[index];
    }
    return nullptr;
}

gp::ConstVectorView<RDGShaderBinding> RDGShaderBindingTable::getBindings() const noexcept
{
    return gp::ConstVectorView<RDGShaderBinding>(m_bindings.data(), m_bindings.size());
}

gp::USize RDGShaderBindingTable::getBindingCount() const noexcept
{
    return m_bindings.size();
}

bool RDGShaderBindingTable::isEmpty() const noexcept
{
    return m_bindings.isEmpty();
}

void RDGShaderBindingTable::clear() noexcept
{
    m_bindings.clear();
}

}   // namespace gp::rdg
