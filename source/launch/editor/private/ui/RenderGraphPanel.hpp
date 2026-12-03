// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "containers/strings/Name.hpp"
#include "CoreMinimal.hpp"
#include "RDGForward.hpp"

namespace gp::editor
{

/// @brief Editor "Render Graph" panel: the passes of the last compiled frame and the resources they touch.
/// @details Reads an `RDGGraphSnapshot` (one frame behind, because the UI is built before the frame's graph):
///          - **Passes:** execution order, queue (graphics or async compute), kind, dependency wave, merged render
///            passes, barrier count, GPU time (timestamp queries, a few frames behind), then the culled passes greyed
///            out. Selecting a pass lists its reads and writes with the GPU state each one needs.
///          - **Resources:** one row per resource with its lifetime as a bar over the execution order, which shows
///            what transient aliasing can overlap.
/// @note Main thread only.
class RenderGraphPanel
{
public:
    /// @brief Draws the panel window.
    /// @param[in] snapshot Last captured graph.
    /// @param[in,out] isOpen Window visibility; cleared by the window's close button.
    /// @param[in] uiScale DPI scale of the editor UI.
    /// @return True if the panel's contents were visible this frame (open and not a hidden tab).
    bool draw(const gp::rdg::RDGGraphSnapshot& snapshot, bool& isOpen, gp::Float32 uiScale) noexcept;

private:
    /// @brief First and last live pass touching one resource.
    struct ResourceSpan
    {
        gp::UInt32 accessIndex{ 0u };
        gp::UInt32 firstOrder{ 0u };
        gp::UInt32 lastOrder{ 0u };
    };

    /// @brief Draws the pass table and the selected pass's accesses.
    /// @param[in] snapshot Last captured graph.
    /// @param[in] uiScale DPI scale of the editor UI.
    void drawPassesTab(const gp::rdg::RDGGraphSnapshot& snapshot, gp::Float32 uiScale) noexcept;

    /// @brief Draws one row per resource with its lifetime bar.
    /// @param[in] snapshot Last captured graph.
    /// @param[in] uiScale DPI scale of the editor UI.
    void drawResourcesTab(const gp::rdg::RDGGraphSnapshot& snapshot, gp::Float32 uiScale) noexcept;

    /// @brief Selected pass, kept by name so the selection survives from one frame's graph to the next.
    gp::Name m_selectedPass{};

    /// @brief Per-resource spans rebuilt every frame the Resources tab is open (capacity reused).
    gp::Vector<ResourceSpan> m_resourceSpans{};
};

}   // namespace gp::editor
