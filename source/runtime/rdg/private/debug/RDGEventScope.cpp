// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "debug/RDGEventScope.hpp"
#include "builder/RDGBuilder.hpp"
#include "diagnostics/Assert.hpp"   // IWYU pragma: keep
#include "logging/LogFormatter.hpp"

namespace gp::rdg
{

void RDGEventScopeStack::reset() noexcept
{
    m_scopes.clear();
    m_current = kInvalidEventScope;
}

gp::UInt32 RDGEventScopeStack::push(const gp::Name name) noexcept
{
    GP_CHECKF(!name.isNone(), "RDG event scopes need a name.");
    const RDGEventScope* const parent = find(m_current);

    RDGEventScope scope{};
    scope.name = name;
    scope.parent = m_current;
    scope.depth = (parent != nullptr) ? parent->depth + 1u : 0u;
    if (parent != nullptr)
    {
        static_cast<void>(gp::log::formatTo(scope.path, "{}/{}", parent->path.view(), name));
    }
    else
    {
        static_cast<void>(gp::log::formatTo(scope.path, "{}", name));
    }

    m_scopes.pushBack(scope);
    m_current = static_cast<gp::UInt32>(m_scopes.size() - 1u);
    return m_current;
}

void RDGEventScopeStack::pop() noexcept
{
    const RDGEventScope* const current = find(m_current);
    GP_CHECKF(current != nullptr, "RDGEventScopeStack::pop() without an open scope.");
    if (current != nullptr)
    {
        m_current = current->parent;
    }
}

gp::UInt32 RDGEventScopeStack::getCurrent() const noexcept
{
    return m_current;
}

gp::UInt32 RDGEventScopeStack::getOpenCount() const noexcept
{
    const RDGEventScope* const current = find(m_current);
    return (current != nullptr) ? current->depth + 1u : 0u;
}

const RDGEventScope* RDGEventScopeStack::find(const gp::UInt32 index) const noexcept
{
    return (index < m_scopes.size()) ? &m_scopes[index] : nullptr;
}

gp::ConstVectorView<RDGEventScope> RDGEventScopeStack::getScopes() const noexcept
{
    return gp::ConstVectorView<RDGEventScope>(m_scopes.data(), m_scopes.size());
}

RDGEventScopeGuard::RDGEventScopeGuard(RDGBuilder& builder, const gp::Name name) noexcept
    : m_builder(builder)
{
    m_builder.pushEventScope(name);
}

RDGEventScopeGuard::~RDGEventScopeGuard() noexcept
{
    m_builder.popEventScope();
}

}   // namespace gp::rdg
