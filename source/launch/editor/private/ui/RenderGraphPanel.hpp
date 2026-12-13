// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "containers/strings/Name.hpp"
#include "CoreMinimal.hpp"
#include "debug/RDGGraphSnapshot.hpp"
#include "RDGForward.hpp"

namespace gp::editor
{

/// @brief Graph texture shown fullscreen in the viewport, as `name@version`.
struct RenderGraphInspectTarget
{
    /// @brief Texture name; none turns the inspector off.
    gp::Name texture{};
    /// @brief Contents after the `version`-th pass writing it; 0 shows its final contents.
    gp::UInt32 version{ 0u };
};

/// @brief Editor "Render Graph" panel: GPU queue timeline, pass inspector, and live texture picker.
/// @details Reads an `RDGGraphSnapshot` (one frame behind, because the UI is built before the frame's graph) into a
///          smoothed or frozen display snapshot so timings remain readable at high frame rates:
///          - **Timeline:** multi-queue horizontal swimlanes (Graphics vs. Async Compute) plotted on a hysteresis-
///            snapped GPU millisecond axis with Pause/Capture, hover-hold, zoom, and non-overlapping sub-rows.
///          - **Passes:** execution order, queue (graphics or async compute), kind, dependency wave, merged render
///            passes, barrier count, GPU time (timestamp queries, a few frames behind), then the culled passes greyed
///            out. Selecting a pass lists its reads and writes with clickable textures for live inspection.
///          - **Resources:** one row per resource with its lifetime as a bar over the execution order and click-to-
///            inspect for any 2D RDG texture.
/// @note Main thread only.
class RenderGraphPanel
{
public:
    /// @brief Draws the panel window.
    /// @param[in] snapshot Last captured graph.
    /// @param[in,out] isOpen Window visibility; cleared by the window's close button.
    /// @param[in] uiScale DPI scale of the editor UI.
    /// @param[in,out] ioInspectedTexture Optional live-inspected RDG texture toggled by clicking texture rows.
    /// @return True if the panel's contents were visible this frame (open and not a hidden tab).
    bool draw(
        const gp::rdg::RDGGraphSnapshot& snapshot,
        bool& isOpen,
        gp::Float32 uiScale,
        RenderGraphInspectTarget* ioInspectedTexture = nullptr
    ) noexcept;

private:
    /// @brief First and last live pass touching one resource.
    struct ResourceSpan
    {
        gp::UInt32 accessIndex{ 0u };
        gp::UInt32 firstOrder{ 0u };
        gp::UInt32 lastOrder{ 0u };
    };

    /// @brief Updates `m_displaySnapshot` from `liveSnapshot` according to pause, hover-hold, and throttle state.
    /// @param[in] liveSnapshot Latest compiled graph snapshot from `RDGHost`.
    void updateDisplaySnapshot(const gp::rdg::RDGGraphSnapshot& liveSnapshot) noexcept;

    /// @brief Draws the multi-queue GPU timeline (Graphics vs. Async Compute swimlanes).
    /// @param[in] snapshot Display graph snapshot.
    /// @param[in] uiScale DPI scale of the editor UI.
    /// @param[in,out] ioInspectedTexture Optional live-inspected RDG texture.
    void drawTimelineTab(
        const gp::rdg::RDGGraphSnapshot& snapshot, gp::Float32 uiScale, RenderGraphInspectTarget* ioInspectedTexture
    ) noexcept;

    /// @brief Draws the pass table and the selected pass's accesses.
    /// @param[in] snapshot Display graph snapshot.
    /// @param[in] uiScale DPI scale of the editor UI.
    /// @param[in,out] ioInspectedTexture Optional live-inspected RDG texture.
    void drawPassesTab(
        const gp::rdg::RDGGraphSnapshot& snapshot, gp::Float32 uiScale, RenderGraphInspectTarget* ioInspectedTexture
    ) noexcept;

    /// @brief Draws one row per resource with its lifetime bar and click-to-inspect texture picker.
    /// @param[in] snapshot Display graph snapshot.
    /// @param[in] uiScale DPI scale of the editor UI.
    /// @param[in,out] ioInspectedTexture Optional live-inspected RDG texture.
    void drawResourcesTab(
        const gp::rdg::RDGGraphSnapshot& snapshot, gp::Float32 uiScale, RenderGraphInspectTarget* ioInspectedTexture
    ) noexcept;

    /// @brief Selected pass, kept by name so the selection survives from one frame's graph to the next.
    gp::Name m_selectedPass{};

    /// @brief Smoothed or frozen snapshot displayed by all tabs (reuses vector capacity across updates).
    gp::rdg::RDGGraphSnapshot m_displaySnapshot{};

    /// @brief Per-resource spans rebuilt every frame the Resources tab is open (capacity reused).
    gp::Vector<ResourceSpan> m_resourceSpans{};

    /// @brief Timestamp (`ImGui::GetTime()`) of the last display snapshot update.
    gp::Float64 m_lastUpdateTime{ -1.0 };

    /// @brief Minimum interval between live display updates in seconds (`0.33s` = 3 Hz default).
    gp::Float32 m_refreshIntervalSeconds{ 0.33f };

    /// @brief Hysteresis-snapped time axis ceiling in milliseconds so the timeline ruler never jitters.
    gp::Float32 m_axisMaxMs{ 0.0f };

    /// @brief Seconds elapsed while `gpuFrameSpanMilliseconds` fits inside a tighter axis bucket.
    gp::Float32 m_belowThresholdSeconds{ 0.0f };

    /// @brief Horizontal zoom factor for the timeline (`1.0x .. 16.0x`).
    gp::Float32 m_timelineZoom{ 1.0f };

    /// @brief True while the user paused snapshot updates.
    bool m_isPaused{ false };

    /// @brief True when the user requested a single exact-frame capture.
    bool m_captureNextFrame{ false };

    /// @brief True while the pointer hovers the timeline canvas, temporarily holding updates steady.
    bool m_isHoverHeld{ false };
};

}   // namespace gp::editor
