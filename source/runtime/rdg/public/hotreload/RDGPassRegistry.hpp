// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "core/RDGHandle.hpp"
#include "CoreMinimal.hpp"
#include "RDGBase.hpp"
#include "RDGForward.hpp"

namespace gp::rdg
{

/// @brief Fills one frame's graph; `backBuffer` is invalid when the host runs headless.
using RDGBuildFunction = void (*)(RDGBuilder& builder, RDGTextureHandle backBuffer, void* userData);

/// @brief Stable 64-bit identity of a render feature: FNV-1a of its canonical module name.
using RDGFeatureId = gp::UInt64;

/// @brief Persistent, ordered list of the graph-building callbacks render features contribute each frame.
/// @details Entries hold a function pointer and user data that live in the contributing feature module, so a feature
///          must be removed (`unregisterFeature()`) before its module is unloaded. Removal keeps the relative order of
///          the remaining entries; a reloaded feature's entries are appended at the end.
/// @note Render-thread only, between frames.
class GP_RDG_API RDGPassRegistry final
{
public:
    /// @brief Appends a graph-building callback owned by `feature`.
    /// @param[in] feature Owning feature.
    /// @param[in] build Non-null callback invoked once per frame.
    /// @param[in] userData Opaque pointer forwarded to `build`.
    void registerPass(RDGFeatureId feature, RDGBuildFunction build, void* userData) noexcept;

    /// @brief Removes every callback owned by `feature`.
    /// @param[in] feature Feature to remove.
    /// @return Number of callbacks removed.
    gp::UInt32 unregisterFeature(RDGFeatureId feature) noexcept;

    /// @brief Removes every callback.
    void reset() noexcept;

    /// @brief Invokes every callback in registration order.
    /// @param[in,out] builder Builder with an active graph.
    /// @param[in] backBuffer Imported backbuffer of the frame (invalid when headless).
    void addPasses(RDGBuilder& builder, RDGTextureHandle backBuffer) const noexcept;

    /// @brief Returns the number of callbacks owned by `feature`.
    /// @param[in] feature Feature to count.
    /// @return Callback count.
    [[nodiscard]] gp::UInt32 getPassCount(RDGFeatureId feature) const noexcept;

    /// @brief Returns the total number of callbacks.
    /// @return Callback count.
    [[nodiscard]] gp::UInt32 getPassCount() const noexcept
    {
        return static_cast<gp::UInt32>(m_entries.size());
    }

private:
    /// @brief One registered callback.
    struct Entry
    {
        RDGFeatureId feature{ 0ULL };
        RDGBuildFunction build{ nullptr };
        void* userData{ nullptr };
    };

    gp::Vector<Entry> m_entries{};
};

}   // namespace gp::rdg
