// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "containers/strings/FixedString.hpp"
#include "containers/strings/Name.hpp"
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "core/RDGTypes.hpp"
#include "CoreMinimal.hpp"
#include "RDGBase.hpp"
#include "RDGForward.hpp"

namespace gp::rdg
{

/// @brief Slash-separated names of a scope and its ancestors (`"Culling/ClusterDag/Pass1"`).
/// @details A fixed string rather than a `gp::Name`: a `Name` would read a trailing `_2` as a numeric suffix, and the
///          breadcrumb and the editor print the path as written. Longer paths are truncated.
using RDGEventScopePath = gp::FixedString<128>;

/// @brief One named GPU event scope of a frame graph.
/// @details Scopes group passes for GPU captures, crash breadcrumbs and timings. A scope spans every pass recorded
///          while it is open, including the passes of its nested scopes.
struct RDGEventScope
{
    /// @brief Name given to `RDGBuilder::pushEventScope()`.
    gp::Name name{};

    /// @brief Names of the scope and its ancestors, root first.
    RDGEventScopePath path{};

    /// @brief Index of the enclosing scope, or `kInvalidEventScope` for a root scope.
    gp::UInt32 parent{ kInvalidEventScope };

    /// @brief Nesting depth (`0` for a root scope).
    gp::UInt32 depth{ 0u };
};

/// @brief The scopes of one frame graph and the one currently open.
/// @details Scopes are stored in push order and never removed during a frame: a pass keeps the index of the scope that
///          was open when it was added, so the scope must outlive it. Closing a scope only moves the cursor back to its
///          parent. `reset()` keeps the capacity, so a steady-state frame does not allocate.
/// @note Render thread only, like the builder that owns it.
class GP_RDG_API RDGEventScopeStack final
{
public:
    /// @brief Forgets every scope and closes the open ones.
    void reset() noexcept;

    /// @brief Opens a scope nested in the current one.
    /// @param[in] name Scope name; must not be `None`.
    /// @return Index of the new scope, now current.
    gp::UInt32 push(gp::Name name) noexcept;

    /// @brief Closes the current scope and makes its parent current.
    /// @note Asserts when no scope is open, and then does nothing.
    void pop() noexcept;

    /// @brief Returns the innermost open scope.
    /// @return Scope index, or `kInvalidEventScope` when none is open.
    [[nodiscard]] gp::UInt32 getCurrent() const noexcept;

    /// @brief Returns how many scopes are open.
    /// @return Open scope count (`0` when balanced).
    [[nodiscard]] gp::UInt32 getOpenCount() const noexcept;

    /// @brief Returns a scope by index.
    /// @param[in] index Scope index.
    /// @return Scope, or `nullptr` when `index` is out of range (`kInvalidEventScope` included).
    [[nodiscard]] const RDGEventScope* find(gp::UInt32 index) const noexcept;

    /// @brief Returns every scope pushed since the last `reset()`, in push order.
    /// @return Scope view, valid until the next `push()` or `reset()`.
    [[nodiscard]] gp::ConstVectorView<RDGEventScope> getScopes() const noexcept;

private:
    gp::Vector<RDGEventScope> m_scopes{};
    gp::UInt32 m_current{ kInvalidEventScope };
};

/// @brief Opens an event scope on construction and closes it on destruction.
/// @details Prefer `GP_RDG_EVENT_SCOPE`, which names the guard for you.
class GP_RDG_API RDGEventScopeGuard final
{
public:
    /// @brief Opens `name` on `builder`.
    /// @param[in,out] builder Builder with an active graph.
    /// @param[in] name Scope name.
    RDGEventScopeGuard(RDGBuilder& builder, gp::Name name) noexcept;

    /// @brief Closes the scope opened by the constructor.
    ~RDGEventScopeGuard() noexcept;

    RDGEventScopeGuard(const RDGEventScopeGuard&) = delete;
    RDGEventScopeGuard& operator=(const RDGEventScopeGuard&) = delete;
    RDGEventScopeGuard(RDGEventScopeGuard&&) = delete;
    RDGEventScopeGuard& operator=(RDGEventScopeGuard&&) = delete;

private:
    RDGBuilder& m_builder;
};

}   // namespace gp::rdg

#define GP_RDG_EVENT_SCOPE_JOIN_INNER(a, b) a##b
#define GP_RDG_EVENT_SCOPE_JOIN(a, b) GP_RDG_EVENT_SCOPE_JOIN_INNER(a, b)

/// @brief Groups every pass added until the end of the enclosing C++ block under the scope `name`.
/// @details Scopes nest. Each pass's breadcrumb carries the scope path, and the graph snapshot times each scope from
///          the first begin to the last end of its passes.
#define GP_RDG_EVENT_SCOPE(builder, name) \
    const ::gp::rdg::RDGEventScopeGuard GP_RDG_EVENT_SCOPE_JOIN(rdgEventScope_, __LINE__)((builder), (name))
