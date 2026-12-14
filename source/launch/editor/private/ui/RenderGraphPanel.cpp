// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "ui/RenderGraphPanel.hpp"
#include "debug/RDGGraphSnapshot.hpp"
#include "imgui.h"
#include "logging/LogFormatter.hpp"

namespace gp::editor
{

namespace
{

/// @brief Queue colors, matching `r.RDG.Dump`'s GraphViz output (graphics blue, async compute orange).
constexpr ImVec4 kGraphicsColor{ 0.62f, 0.79f, 0.88f, 1.0f };
constexpr ImVec4 kAsyncColor{ 0.99f, 0.68f, 0.42f, 1.0f };

/// @brief Write-access, persistent-resource, active texture-inspect, and pause-badge colors.
constexpr ImVec4 kWriteColor{ 0.95f, 0.55f, 0.55f, 1.0f };
constexpr ImVec4 kPersistentColor{ 0.74f, 0.62f, 0.92f, 1.0f };
constexpr ImVec4 kInspectColor{ 0.45f, 0.90f, 0.62f, 1.0f };
constexpr ImVec4 kPausedColor{ 0.98f, 0.78f, 0.30f, 1.0f };

/// @brief Snaps a GPU frame span in milliseconds up to a clean readable ruler ceiling.
/// @param[in] spanMs Measured GPU span in milliseconds.
/// @return Clean bucket ceiling `>= spanMs`.
[[nodiscard]] gp::Float32 snapAxisCeilingMs(const gp::Float32 spanMs) noexcept
{
    static constexpr gp::Float32 kBuckets[] = { 0.10f, 0.25f, 0.50f, 1.0f, 2.0f, 4.0f, 8.0f, 16.67f, 33.33f, 66.67f };
    for (const gp::Float32 bucket: kBuckets)
    {
        if (spanMs <= bucket)
        {
            return bucket;
        }
    }
    return spanMs * 1.15f;
}

/// @brief Maximum non-overlapping visual sub-rows per queue lane in the timeline.
constexpr gp::UInt32 kMaxTimelineSubRows = 4u;

/// @brief Layout entry for one pass bar placed inside a queue swimlane.
struct TimelineBarLayout
{
    gp::UInt32 passIndex{ 0u };
    gp::UInt32 lane{ 0u };
    gp::UInt32 subRow{ 0u };
    gp::Float32 x0{ 0.0f };
    gp::Float32 x1{ 0.0f };
};

/// @brief Returns the kind label of a pass.
/// @param[in] flags Declared pass flags.
/// @return Short label.
[[nodiscard]] const char* passKindLabel(const gp::rdg::RDGPassFlags flags) noexcept
{
    if ((flags & gp::rdg::RDGPassFlags::Raster) != gp::rdg::RDGPassFlags::None)
    {
        return "Raster";
    }
    if ((flags & (gp::rdg::RDGPassFlags::Compute | gp::rdg::RDGPassFlags::AsyncCompute)) != gp::rdg::RDGPassFlags::None)
    {
        return "Compute";
    }
    if ((flags & gp::rdg::RDGPassFlags::Copy) != gp::rdg::RDGPassFlags::None)
    {
        return "Copy";
    }
    if ((flags & gp::rdg::RDGPassFlags::RayTracing) != gp::rdg::RDGPassFlags::None)
    {
        return "RayTracing";
    }
    return "-";
}

/// @brief Returns the label of a resource lifetime class.
/// @param[in] lifetime Lifetime class.
/// @return Short label.
[[nodiscard]] const char* lifetimeLabel(const gp::rdg::RDGResourceLifetime lifetime) noexcept
{
    switch (lifetime)
    {
    case gp::rdg::RDGResourceLifetime::Transient:
        return "Transient";
    case gp::rdg::RDGResourceLifetime::External:
        return "Imported";
    case gp::rdg::RDGResourceLifetime::Extracted:
        return "Extracted";
    default:
        break;
    }
    return "?";
}

/// @brief Returns the label of a resource kind.
/// @param[in] kind Resource kind.
/// @return Short label.
[[nodiscard]] const char* resourceKindLabel(const gp::rdg::RDGResourceKind kind) noexcept
{
    switch (kind)
    {
    case gp::rdg::RDGResourceKind::Texture:
        return "Texture";
    case gp::rdg::RDGResourceKind::Buffer:
        return "Buffer";
    case gp::rdg::RDGResourceKind::AccelStruct:
        return "AccelStruct";
    default:
        break;
    }
    return "?";
}

/// @brief Writes the GPU access state as `|`-joined bit names (`SRVGraphicsPixel|SRVGraphicsNonPixel`).
/// @param[in] access Access state.
/// @param[out] outText Destination buffer.
/// @param[in] capacity Size of `outText` in bytes.
void formatAccess(const gp::rhi::sync::ResourceAccess access, char* const outText, const gp::USize capacity) noexcept
{
    // One name per bit of `ResourceAccess`, in bit order.
    static constexpr const char* kBitNames[] = {
        "CPURead",
        "Present",
        "IndirectArgs",
        "VertexOrIndexBuffer",
        "SRVCompute",
        "SRVGraphicsPixel",
        "SRVGraphicsNonPixel",
        "CopySrc",
        "ResolveSrc",
        "DSVRead",
        "UAVCompute",
        "UAVGraphics",
        "RTV",
        "CopyDest",
        "ResolveDst",
        "DSVWrite",
        "BVHRead",
        "BVHWrite",
        "Discard",
        "ShadingRateSource",
    };
    const gp::UInt32 bits = static_cast<gp::UInt32>(access);
    const gp::USize limit = capacity - 1u;   // Keep one byte for the null terminator.
    gp::USize length = 0u;
    const auto appendText = [outText, limit, &length](const char* text) noexcept -> void
    {
        for (; *text != '\0' && length < limit; ++text)
        {
            outText[length++] = *text;
        }
    };
    for (gp::UInt32 bit = 0u; bit < sizeof(kBitNames) / sizeof(kBitNames[0]); ++bit)
    {
        if ((bits & (1u << bit)) == 0u)
        {
            continue;
        }
        appendText(length == 0u ? "" : "|");
        appendText(kBitNames[bit]);
    }
    if (bits == 0u)
    {
        appendText("Unknown");
    }
    outText[length] = '\0';
}

}   // namespace

void RenderGraphPanel::updateDisplaySnapshot(const gp::rdg::RDGGraphSnapshot& liveSnapshot) noexcept
{
    if (liveSnapshot.passes.isEmpty())
    {
        return;
    }

    const gp::Float64 now = ImGui::GetTime();
    const bool isInitial = m_displaySnapshot.passes.isEmpty();
    const bool isCapture = m_captureNextFrame;
    if (!isInitial && !isCapture)
    {
        if (m_isPaused || m_isHoverHeld)
        {
            return;
        }
        if (m_refreshIntervalSeconds > 0.0f && m_lastUpdateTime >= 0.0 &&
            (now - m_lastUpdateTime) < static_cast<gp::Float64>(m_refreshIntervalSeconds))
        {
            return;
        }
    }

    const gp::Float32 dt =
        (m_lastUpdateTime >= 0.0 && now > m_lastUpdateTime) ? static_cast<gp::Float32>(now - m_lastUpdateTime) : 0.0f;
    m_lastUpdateTime = now;
    m_captureNextFrame = false;

    const bool canSmooth = !isInitial && !isCapture && m_displaySnapshot.livePassCount == liveSnapshot.livePassCount &&
                           m_displaySnapshot.passes.size() == liveSnapshot.passes.size();
    bool namesMatch = canSmooth;
    if (namesMatch)
    {
        for (gp::UInt32 i = 0u; i < liveSnapshot.livePassCount; ++i)
        {
            if (m_displaySnapshot.passes[i].name != liveSnapshot.passes[i].name)
            {
                namesMatch = false;
                break;
            }
        }
    }

    if (namesMatch)
    {
        constexpr gp::Float32 kAlpha = 0.25f;
        m_displaySnapshot.frameIndex = liveSnapshot.frameIndex;
        m_displaySnapshot.waveCount = liveSnapshot.waveCount;
        m_displaySnapshot.accesses = liveSnapshot.accesses;
        if (liveSnapshot.gpuFrameSpanMilliseconds >= 0.0f)
        {
            m_displaySnapshot.gpuFrameSpanMilliseconds =
                (m_displaySnapshot.gpuFrameSpanMilliseconds >= 0.0f)
                    ? (m_displaySnapshot.gpuFrameSpanMilliseconds +
                       kAlpha * (liveSnapshot.gpuFrameSpanMilliseconds - m_displaySnapshot.gpuFrameSpanMilliseconds))
                    : liveSnapshot.gpuFrameSpanMilliseconds;
        }
        for (gp::USize i = 0u; i < liveSnapshot.passes.size(); ++i)
        {
            gp::rdg::RDGSnapshotPass& dst = m_displaySnapshot.passes[i];
            const gp::rdg::RDGSnapshotPass& src = liveSnapshot.passes[i];
            const gp::Float32 prevMs = dst.gpuMilliseconds;
            const gp::Float32 prevBegin = dst.gpuBeginMilliseconds;
            const gp::Float32 prevEnd = dst.gpuEndMilliseconds;
            dst = src;
            if (src.gpuMilliseconds >= 0.0f && prevMs >= 0.0f)
            {
                dst.gpuMilliseconds = prevMs + kAlpha * (src.gpuMilliseconds - prevMs);
            }
            if (src.gpuBeginMilliseconds >= 0.0f && prevBegin >= 0.0f)
            {
                dst.gpuBeginMilliseconds = prevBegin + kAlpha * (src.gpuBeginMilliseconds - prevBegin);
            }
            if (src.gpuEndMilliseconds >= 0.0f && prevEnd >= 0.0f)
            {
                dst.gpuEndMilliseconds = prevEnd + kAlpha * (src.gpuEndMilliseconds - prevEnd);
            }
        }
    }
    else
    {
        m_displaySnapshot = liveSnapshot;
    }

    // Hysteresis-snapped time axis ceiling: step up immediately, step down only after 2 seconds of headroom.
    const gp::Float32 spanMs = m_displaySnapshot.gpuFrameSpanMilliseconds;
    if (spanMs > 0.0f)
    {
        const gp::Float32 desiredCeiling = snapAxisCeilingMs(spanMs * 1.10f);
        if (m_axisMaxMs <= 0.0f || spanMs > m_axisMaxMs || isCapture)
        {
            m_axisMaxMs = desiredCeiling;
            m_belowThresholdSeconds = 0.0f;
        }
        else if (desiredCeiling < m_axisMaxMs && (spanMs * 1.25f) <= desiredCeiling)
        {
            m_belowThresholdSeconds += dt;
            if (m_belowThresholdSeconds >= 2.0f)
            {
                m_axisMaxMs = desiredCeiling;
                m_belowThresholdSeconds = 0.0f;
            }
        }
        else
        {
            m_belowThresholdSeconds = 0.0f;
        }
    }
}

bool RenderGraphPanel::draw(
    const gp::rdg::RDGGraphSnapshot& snapshot,
    bool& isOpen,
    const gp::Float32 uiScale,
    RenderGraphInspectTarget* const ioInspectedTexture
) noexcept
{
    if (!ImGui::Begin("Render Graph", &isOpen))
    {
        m_isHoverHeld = false;
        ImGui::End();
        return false;
    }

    updateDisplaySnapshot(snapshot);
    const gp::rdg::RDGGraphSnapshot& viewSnapshot = m_displaySnapshot.passes.isEmpty() ? snapshot : m_displaySnapshot;

    // Top control strip: Pause/Resume, Capture Frame, Refresh rate, stats, and inspected texture badge.
    if (m_isPaused)
    {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.45f, 0.34f, 0.12f, 1.0f));
    }
    if (ImGui::SmallButton(m_isPaused ? "Resume##rdgpause" : "Pause##rdgpause"))
    {
        m_isPaused = !m_isPaused;
    }
    if (m_isPaused)
    {
        ImGui::PopStyleColor();
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Capture##rdgcapture"))
    {
        m_isPaused = true;
        m_captureNextFrame = true;
    }
    if (ImGui::IsItemHovered())
    {
        ImGui::SetTooltip("Freeze an exact single-frame GPU snapshot (no smoothing).");
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(112.0f * uiScale);
    const char* const rateLabel =
        (m_refreshIntervalSeconds <= 0.0f) ? "Live (Smooth)" : ((m_refreshIntervalSeconds >= 0.9f) ? "1 Hz" : "3 Hz");
    if (ImGui::BeginCombo("##rdgrate", rateLabel, ImGuiComboFlags_NoArrowButton))
    {
        if (ImGui::Selectable("3 Hz (Smooth)", m_refreshIntervalSeconds > 0.1f && m_refreshIntervalSeconds < 0.9f))
        {
            m_refreshIntervalSeconds = 0.33f;
        }
        if (ImGui::Selectable("1 Hz (Steady)", m_refreshIntervalSeconds >= 0.9f))
        {
            m_refreshIntervalSeconds = 1.0f;
        }
        if (ImGui::Selectable("Live (Smooth)", m_refreshIntervalSeconds <= 0.0f))
        {
            m_refreshIntervalSeconds = 0.0f;
        }
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered())
    {
        ImGui::SetTooltip("Display refresh rate for live timings.");
    }

    gp::UInt32 barrierCount = 0u;
    gp::Float32 gpuPassSumMs = 0.0f;
    for (const gp::rdg::RDGSnapshotPass& pass: viewSnapshot.passes)
    {
        barrierCount += pass.barrierCount;
        gpuPassSumMs += pass.gpuMilliseconds > 0.0f ? pass.gpuMilliseconds : 0.0f;
    }
    ImGui::SameLine();
    if (viewSnapshot.gpuFrameSpanMilliseconds >= 0.0f)
    {
        ImGui::TextDisabled(
            "Frame %llu  |  %u live, %u culled  |  %u waves  |  %u barriers  |  %.3f ms wall (%.3f ms sum)",
            static_cast<unsigned long long>(viewSnapshot.frameIndex),
            viewSnapshot.livePassCount,
            static_cast<gp::UInt32>(viewSnapshot.passes.size()) - viewSnapshot.livePassCount,
            viewSnapshot.waveCount,
            barrierCount,
            static_cast<gp::Float64>(viewSnapshot.gpuFrameSpanMilliseconds),
            static_cast<gp::Float64>(gpuPassSumMs)
        );
    }
    else
    {
        ImGui::TextDisabled(
            "Frame %llu  |  %u live, %u culled  |  %u waves  |  %u barriers  |  %.3f ms GPU",
            static_cast<unsigned long long>(viewSnapshot.frameIndex),
            viewSnapshot.livePassCount,
            static_cast<gp::UInt32>(viewSnapshot.passes.size()) - viewSnapshot.livePassCount,
            viewSnapshot.waveCount,
            barrierCount,
            static_cast<gp::Float64>(gpuPassSumMs)
        );
    }

    if (m_isPaused)
    {
        ImGui::SameLine();
        ImGui::TextColored(kPausedColor, "[PAUSED]");
    }
    else if (m_isHoverHeld)
    {
        ImGui::SameLine();
        ImGui::TextColored(kPausedColor, "[HELD]");
    }

    if (ioInspectedTexture != nullptr && !ioInspectedTexture->texture.isNone())
    {
        ImGui::SameLine();
        if (ioInspectedTexture->version > 0u)
        {
            ImGui::TextColored(
                kInspectColor,
                "  |  Inspecting: %s@%u",
                ioInspectedTexture->texture.baseCString(),
                ioInspectedTexture->version
            );
        }
        else
        {
            ImGui::TextColored(kInspectColor, "  |  Inspecting: %s", ioInspectedTexture->texture.baseCString());
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("Clear##clearinspect"))
        {
            *ioInspectedTexture = RenderGraphInspectTarget{};
        }
    }

    // Reset hover-hold unless Timeline tab sets it this frame.
    m_isHoverHeld = false;

    if (ImGui::BeginTabBar("##rdgtabs"))
    {
        if (ImGui::BeginTabItem("Timeline"))
        {
            drawTimelineTab(viewSnapshot, uiScale, ioInspectedTexture);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Passes"))
        {
            drawPassesTab(viewSnapshot, uiScale, ioInspectedTexture);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Resources"))
        {
            drawResourcesTab(viewSnapshot, uiScale, ioInspectedTexture);
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }

    ImGui::End();
    return true;
}

void RenderGraphPanel::drawTimelineTab(
    const gp::rdg::RDGGraphSnapshot& snapshot,
    const gp::Float32 uiScale,
    RenderGraphInspectTarget* const ioInspectedTexture
) noexcept
{
    if (snapshot.livePassCount == 0u)
    {
        ImGui::TextDisabled("No live passes in the captured frame.");
        return;
    }

    bool hasGpuSpans = snapshot.gpuFrameSpanMilliseconds > 0.0f;
    if (hasGpuSpans)
    {
        bool foundTimedPass = false;
        for (gp::UInt32 i = 0u; i < snapshot.livePassCount; ++i)
        {
            if (snapshot.passes[i].gpuBeginMilliseconds >= 0.0f && snapshot.passes[i].gpuEndMilliseconds >= 0.0f)
            {
                foundTimedPass = true;
                break;
            }
        }
        hasGpuSpans = foundTimedPass;
    }

    const gp::Float32 axisMaxMs = hasGpuSpans ? ((m_axisMaxMs > snapshot.gpuFrameSpanMilliseconds)
                                                     ? m_axisMaxMs
                                                     : snapAxisCeilingMs(snapshot.gpuFrameSpanMilliseconds))
                                              : 1.0f;

    // Zoom controls row.
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("Zoom");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(140.0f * uiScale);
    ImGui::SliderFloat("##tlzoom", &m_timelineZoom, 1.0f, 16.0f, "%.1fx");
    ImGui::SameLine();
    if (ImGui::SmallButton("Reset##tlzoomreset"))
    {
        m_timelineZoom = 1.0f;
    }
    ImGui::SameLine();
    ImGui::TextDisabled(
        "  |  Axis: 0 .. %.2f ms  |  Hover holds updates; Ctrl+Wheel zooms; click bar to inspect",
        static_cast<gp::Float64>(axisMaxMs)
    );

    const gp::Float32 availWidth = ImGui::GetContentRegionAvail().x;
    const gp::Float32 labelWidth = 104.0f * uiScale;
    const gp::Float32 baseTrackWidth =
        (availWidth - labelWidth - 20.0f * uiScale) > 120.0f ? (availWidth - labelWidth - 20.0f * uiScale) : 120.0f;
    const gp::Float32 trackWidth = baseTrackWidth * m_timelineZoom;
    const gp::Float32 minBarWidth = 6.0f * uiScale;
    const gp::Float32 waveCountFloat = static_cast<gp::Float32>(snapshot.waveCount > 0u ? snapshot.waveCount : 1u);

    // Pre-compute non-overlapping sub-row placement per queue lane so tiny adjacent passes never obscure each other.
    gp::Vector<TimelineBarLayout> bars{};
    bars.reserve(snapshot.livePassCount);
    gp::Float32 subRowRight[2][kMaxTimelineSubRows]{};
    gp::UInt32 laneRowCount[2] = { 1u, 1u };

    for (gp::UInt32 i = 0u; i < snapshot.livePassCount; ++i)
    {
        const gp::rdg::RDGSnapshotPass& pass = snapshot.passes[i];
        const gp::UInt32 lane = pass.isAsyncCompute ? 1u : 0u;

        gp::Float32 relX0 = 0.0f;
        gp::Float32 relX1 = minBarWidth;
        if (hasGpuSpans && pass.gpuBeginMilliseconds >= 0.0f && pass.gpuEndMilliseconds >= 0.0f)
        {
            const gp::Float32 t0 = pass.gpuBeginMilliseconds / axisMaxMs;
            const gp::Float32 t1 = pass.gpuEndMilliseconds / axisMaxMs;
            relX0 = (t0 < 0.0f ? 0.0f : (t0 > 1.0f ? 1.0f : t0)) * trackWidth;
            relX1 = (t1 < 0.0f ? 0.0f : (t1 > 1.0f ? 1.0f : t1)) * trackWidth;
            if (relX1 - relX0 < minBarWidth)
            {
                relX1 = relX0 + minBarWidth;
            }
        }
        else
        {
            const gp::Float32 t0 = static_cast<gp::Float32>(pass.waveLevel) / waveCountFloat;
            const gp::Float32 t1 = static_cast<gp::Float32>(pass.waveLevel + 1u) / waveCountFloat;
            relX0 = t0 * trackWidth + 1.0f;
            relX1 = t1 * trackWidth - 1.0f;
            if (relX1 - relX0 < minBarWidth)
            {
                relX1 = relX0 + minBarWidth;
            }
        }

        gp::UInt32 chosenRow = 0u;
        bool placed = false;
        for (gp::UInt32 row = 0u; row < kMaxTimelineSubRows; ++row)
        {
            if (subRowRight[lane][row] <= relX0 + 0.5f)
            {
                chosenRow = row;
                placed = true;
                break;
            }
        }
        if (!placed)
        {
            // Pick the sub-row with the smallest right edge when all sub-rows are busy.
            gp::Float32 bestRight = subRowRight[lane][0];
            for (gp::UInt32 row = 1u; row < kMaxTimelineSubRows; ++row)
            {
                if (subRowRight[lane][row] < bestRight)
                {
                    bestRight = subRowRight[lane][row];
                    chosenRow = row;
                }
            }
        }
        subRowRight[lane][chosenRow] = relX1 + 2.0f * uiScale;
        if (chosenRow + 1u > laneRowCount[lane])
        {
            laneRowCount[lane] = chosenRow + 1u;
        }
        bars.pushBack(TimelineBarLayout{ .passIndex = i, .lane = lane, .subRow = chosenRow, .x0 = relX0, .x1 = relX1 });
    }

    const gp::Float32 rulerHeight = 22.0f * uiScale;
    const gp::Float32 subRowHeight = 24.0f * uiScale;
    const gp::Float32 subRowGap = 3.0f * uiScale;
    const gp::Float32 lanePadding = 4.0f * uiScale;
    const gp::Float32 laneGap = 8.0f * uiScale;
    const gp::Float32 laneHeights[2] = { lanePadding * 2.0f + static_cast<gp::Float32>(laneRowCount[0]) * subRowHeight +
                                             static_cast<gp::Float32>(laneRowCount[0] - 1u) * subRowGap,
                                         lanePadding * 2.0f + static_cast<gp::Float32>(laneRowCount[1]) * subRowHeight +
                                             static_cast<gp::Float32>(laneRowCount[1] - 1u) * subRowGap };
    const gp::Float32 contentHeight = rulerHeight + laneHeights[0] + laneGap + laneHeights[1] + 6.0f * uiScale;
    const gp::Float32 scrollBarPad = (m_timelineZoom > 1.01f) ? 18.0f * uiScale : 6.0f * uiScale;
    const gp::Float32 childHeight = contentHeight + scrollBarPad;

    const gp::rdg::RDGSnapshotPass* hoveredPass = nullptr;
    if (ImGui::BeginChild(
            "##rdgtimelinecanvas",
            ImVec2(0.0f, childHeight),
            ImGuiChildFlags_Borders,
            ImGuiWindowFlags_HorizontalScrollbar
        ))
    {
        const bool isCanvasHovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
        if (isCanvasHovered)
        {
            m_isHoverHeld = true;
            const ImGuiIO& io = ImGui::GetIO();
            if (io.KeyCtrl && io.MouseWheel != 0.0f)
            {
                const gp::Float32 factor = (io.MouseWheel > 0.0f) ? 1.25f : 0.80f;
                const gp::Float32 nextZoom = m_timelineZoom * factor;
                m_timelineZoom = (nextZoom < 1.0f) ? 1.0f : ((nextZoom > 16.0f) ? 16.0f : nextZoom);
            }
        }

        const ImVec2 canvasOrigin = ImGui::GetCursorScreenPos();
        const gp::Float32 trackLeft = canvasOrigin.x + labelWidth;
        const gp::Float32 trackRight = trackLeft + trackWidth;
        ImDrawList* const drawList = ImGui::GetWindowDrawList();

        constexpr const char* kLaneLabels[2] = { "Graphics", "Async Compute" };
        const ImVec4 laneColors[2] = { kGraphicsColor, kAsyncColor };
        const gp::Float32 laneTops[2] = { canvasOrigin.y + rulerHeight,
                                          canvasOrigin.y + rulerHeight + laneHeights[0] + laneGap };

        for (gp::UInt32 lane = 0u; lane < 2u; ++lane)
        {
            const gp::Float32 top = laneTops[lane];
            const gp::Float32 bottom = top + laneHeights[lane];
            drawList->AddRectFilled(
                ImVec2(trackLeft, top), ImVec2(trackRight, bottom), IM_COL32(255, 255, 255, 14), 3.0f * uiScale
            );
            drawList->AddRect(
                ImVec2(trackLeft, top), ImVec2(trackRight, bottom), IM_COL32(255, 255, 255, 32), 3.0f * uiScale
            );
            const ImVec2 labelSize = ImGui::CalcTextSize(kLaneLabels[lane]);
            drawList->AddText(
                ImVec2(canvasOrigin.x + 4.0f * uiScale, top + (laneHeights[lane] - labelSize.y) * 0.5f),
                ImGui::GetColorU32(laneColors[lane]),
                kLaneLabels[lane]
            );
        }

        // Time ruler gridlines (more subdivisions when zoomed in).
        if (hasGpuSpans)
        {
            const gp::UInt32 tickCount = (m_timelineZoom >= 4.0f) ? 16u : ((m_timelineZoom >= 2.0f) ? 10u : 5u);
            for (gp::UInt32 tick = 0u; tick <= tickCount; ++tick)
            {
                const gp::Float32 t = static_cast<gp::Float32>(tick) / static_cast<gp::Float32>(tickCount);
                const gp::Float32 x = trackLeft + t * trackWidth;
                drawList->AddLine(
                    ImVec2(x, canvasOrigin.y + rulerHeight - 4.0f * uiScale),
                    ImVec2(x, laneTops[1] + laneHeights[1]),
                    IM_COL32(255, 255, 255, 26)
                );
                char tickLabel[24]{};
                (void)gp::log::formatTo(tickLabel, "{:.2f} ms", static_cast<gp::Float64>(axisMaxMs * t));
                const ImVec2 textSize = ImGui::CalcTextSize(tickLabel);
                gp::Float32 labelX = x - textSize.x * 0.5f;
                if (tick == 0u)
                {
                    labelX = x;
                }
                else if (tick == tickCount)
                {
                    labelX = x - textSize.x;
                }
                drawList->AddText(
                    ImVec2(labelX, canvasOrigin.y + 1.0f * uiScale),
                    ImGui::GetColorU32(ImGuiCol_TextDisabled),
                    tickLabel
                );
            }

            // Draw a subtle vertical marker at the measured GPU frame end.
            const gp::Float32 frameEndT = snapshot.gpuFrameSpanMilliseconds / axisMaxMs;
            if (frameEndT > 0.0f && frameEndT <= 1.0f)
            {
                const gp::Float32 endX = trackLeft + frameEndT * trackWidth;
                drawList->AddLine(
                    ImVec2(endX, laneTops[0]),
                    ImVec2(endX, laneTops[1] + laneHeights[1]),
                    IM_COL32(255, 220, 120, 120),
                    1.5f
                );
            }
        }
        else
        {
            drawList->AddText(
                ImVec2(trackLeft, canvasOrigin.y + 1.0f * uiScale),
                ImGui::GetColorU32(ImGuiCol_TextDisabled),
                "Logical waves (waiting for GPU timestamps...)"
            );
        }

        const ImVec2 mousePos = ImGui::GetIO().MousePos;
        for (const TimelineBarLayout& bar: bars)
        {
            const gp::rdg::RDGSnapshotPass& pass = snapshot.passes[bar.passIndex];
            const gp::Float32 x0 = trackLeft + bar.x0;
            const gp::Float32 x1 = trackLeft + bar.x1;
            const gp::Float32 y0 =
                laneTops[bar.lane] + lanePadding + static_cast<gp::Float32>(bar.subRow) * (subRowHeight + subRowGap);
            const gp::Float32 y1 = y0 + subRowHeight;

            const bool isHovered =
                isCanvasHovered && mousePos.x >= x0 && mousePos.x <= x1 && mousePos.y >= y0 && mousePos.y <= y1;
            const bool isSelected = pass.name == m_selectedPass;
            if (isHovered)
            {
                hoveredPass = &pass;
                if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
                {
                    m_selectedPass = pass.name;
                }
            }

            ImVec4 fillColor = laneColors[bar.lane];
            fillColor.w = isHovered ? 0.96f : (isSelected ? 0.90f : 0.76f);
            drawList->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), ImGui::GetColorU32(fillColor), 3.0f * uiScale);
            drawList->AddRect(
                ImVec2(x0, y0),
                ImVec2(x1, y1),
                isSelected ? IM_COL32(255, 255, 255, 240) : IM_COL32(0, 0, 0, 150),
                3.0f * uiScale,
                isSelected ? 1.5f * uiScale : 1.0f,
                ImDrawFlags_None
            );

            const gp::Float32 barWidth = x1 - x0;
            if (barWidth >= 24.0f * uiScale)
            {
                const char* const nameText = pass.name.baseCString();
                const ImVec2 textPos(x0 + 4.0f * uiScale, y0 + (y1 - y0 - ImGui::GetTextLineHeight()) * 0.5f);
                drawList->PushClipRect(ImVec2(x0 + 2.0f * uiScale, y0), ImVec2(x1 - 2.0f * uiScale, y1), true);
                drawList->AddText(textPos, IM_COL32(16, 18, 22, 245), nameText);
                drawList->PopClipRect();
            }
        }

        ImGui::Dummy(ImVec2(labelWidth + trackWidth + 8.0f * uiScale, contentHeight));
    }
    ImGui::EndChild();

    if (hoveredPass != nullptr)
    {
        ImGui::BeginTooltip();
        ImGui::TextColored(
            hoveredPass->isAsyncCompute ? kAsyncColor : kGraphicsColor,
            "%s (%s)",
            hoveredPass->name.baseCString(),
            hoveredPass->isAsyncCompute ? "Async Compute" : "Graphics"
        );
        ImGui::TextDisabled(
            "Order #%u  |  Wave %u  |  %s  |  %u barriers",
            hoveredPass->compiledOrder,
            hoveredPass->waveLevel,
            passKindLabel(hoveredPass->flags),
            hoveredPass->barrierCount
        );
        if (hoveredPass->gpuMilliseconds >= 0.0f)
        {
            ImGui::Text(
                "Duration: %.3f ms (%.1f us)",
                static_cast<gp::Float64>(hoveredPass->gpuMilliseconds),
                static_cast<gp::Float64>(hoveredPass->gpuMilliseconds * 1000.0f)
            );
            if (hoveredPass->gpuBeginMilliseconds >= 0.0f && hoveredPass->gpuEndMilliseconds >= 0.0f)
            {
                ImGui::TextDisabled(
                    "Span: [%.3f ms .. %.3f ms]",
                    static_cast<gp::Float64>(hoveredPass->gpuBeginMilliseconds),
                    static_cast<gp::Float64>(hoveredPass->gpuEndMilliseconds)
                );
            }
        }
        ImGui::EndTooltip();
    }

    // Queue totals + async overlap summary + pinned selected-pass details with clickable textures.
    gp::Float32 graphicsSumMs = 0.0f;
    gp::Float32 asyncSumMs = 0.0f;
    gp::UInt32 graphicsPasses = 0u;
    gp::UInt32 asyncPasses = 0u;
    const gp::rdg::RDGSnapshotPass* selectedPass = nullptr;
    for (gp::UInt32 i = 0u; i < snapshot.livePassCount; ++i)
    {
        const gp::rdg::RDGSnapshotPass& pass = snapshot.passes[i];
        if (pass.name == m_selectedPass)
        {
            selectedPass = &pass;
        }
        const gp::Float32 ms = pass.gpuMilliseconds > 0.0f ? pass.gpuMilliseconds : 0.0f;
        if (pass.isAsyncCompute)
        {
            ++asyncPasses;
            asyncSumMs += ms;
        }
        else
        {
            ++graphicsPasses;
            graphicsSumMs += ms;
        }
    }
    const gp::Float32 totalSumMs = graphicsSumMs + asyncSumMs;
    const gp::Float32 spanMs = snapshot.gpuFrameSpanMilliseconds;
    const gp::Float32 overlapMs = (hasGpuSpans && totalSumMs > spanMs) ? (totalSumMs - spanMs) : 0.0f;
    ImGui::TextColored(
        kGraphicsColor, "Graphics: %u passes (%.3f ms)", graphicsPasses, static_cast<gp::Float64>(graphicsSumMs)
    );
    ImGui::SameLine();
    ImGui::TextDisabled("  |  ");
    ImGui::SameLine();
    ImGui::TextColored(
        kAsyncColor, "Async Compute: %u passes (%.3f ms)", asyncPasses, static_cast<gp::Float64>(asyncSumMs)
    );
    if (hasGpuSpans && overlapMs > 0.0005f)
    {
        ImGui::SameLine();
        ImGui::TextDisabled(
            "  |  Async overlap saved: %.3f ms (%.1f%%)",
            static_cast<gp::Float64>(overlapMs),
            static_cast<gp::Float64>((overlapMs / totalSumMs) * 100.0f)
        );
    }

    if (selectedPass != nullptr)
    {
        ImGui::Separator();
        ImGui::TextColored(
            selectedPass->isAsyncCompute ? kAsyncColor : kGraphicsColor, "%s", selectedPass->name.baseCString()
        );
        ImGui::SameLine();
        ImGui::TextDisabled(
            "  #%u  |  Wave %u  |  %s  |  %.3f ms (%.1f us)",
            selectedPass->compiledOrder,
            selectedPass->waveLevel,
            passKindLabel(selectedPass->flags),
            static_cast<gp::Float64>(selectedPass->gpuMilliseconds > 0.0f ? selectedPass->gpuMilliseconds : 0.0f),
            static_cast<gp::Float64>(
                (selectedPass->gpuMilliseconds > 0.0f ? selectedPass->gpuMilliseconds : 0.0f) * 1000.0f
            )
        );
        if (ioInspectedTexture != nullptr)
        {
            for (gp::UInt32 idx = 0u; idx < selectedPass->accessCount; ++idx)
            {
                const gp::rdg::RDGSnapshotAccess& access = snapshot.accesses[selectedPass->accessOffset + idx];
                if (access.resourceKind != gp::rdg::RDGResourceKind::Texture)
                {
                    continue;
                }
                ImGui::SameLine();
                const bool isInspected =
                    ioInspectedTexture->texture == access.resourceName && ioInspectedTexture->version == 0u;
                ImGui::PushID(static_cast<int>(idx));
                if (isInspected)
                {
                    ImGui::PushStyleColor(ImGuiCol_Text, kInspectColor);
                }
                char btnLabel[80]{};
                (void)gp::log::formatTo(
                    btnLabel, "{} {}", access.isWrite ? "W:" : "R:", access.resourceName.baseCString()
                );
                if (ImGui::SmallButton(btnLabel))
                {
                    *ioInspectedTexture =
                        isInspected ? RenderGraphInspectTarget{} : RenderGraphInspectTarget{ access.resourceName, 0u };
                }
                if (isInspected)
                {
                    ImGui::PopStyleColor();
                }
                ImGui::PopID();
            }
        }
    }
}

void RenderGraphPanel::drawPassesTab(
    const gp::rdg::RDGGraphSnapshot& snapshot,
    const gp::Float32 uiScale,
    RenderGraphInspectTarget* const ioInspectedTexture
) noexcept
{
    const gp::rdg::RDGSnapshotPass* selected = nullptr;

    // Left: pass list (resizable). Right: the selected pass's accesses.
    ImGui::BeginChild("##rdgpasses", ImVec2(ImGui::GetContentRegionAvail().x * 0.58f, 0.0f), ImGuiChildFlags_ResizeX);
    constexpr ImGuiTableFlags kTableFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
                                            ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit;
    // Bars are scaled to the slowest pass, so the expensive ones stand out.
    gp::Float32 slowestMilliseconds = 0.0f;
    for (const gp::rdg::RDGSnapshotPass& pass: snapshot.passes)
    {
        slowestMilliseconds = pass.gpuMilliseconds > slowestMilliseconds ? pass.gpuMilliseconds : slowestMilliseconds;
    }
    if (ImGui::BeginTable("##rdgpasstable", 7, kTableFlags))
    {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed, 28.0f * uiScale);
        ImGui::TableSetupColumn("Pass", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Queue");
        ImGui::TableSetupColumn("Kind");
        ImGui::TableSetupColumn("Wave");
        ImGui::TableSetupColumn("Barriers");
        ImGui::TableSetupColumn("GPU ms", ImGuiTableColumnFlags_WidthFixed, 120.0f * uiScale);
        ImGui::TableHeadersRow();

        for (const gp::rdg::RDGSnapshotPass& pass: snapshot.passes)
        {
            const bool isLive = pass.isLive();
            const bool isSelected = pass.name == m_selectedPass;
            if (isSelected)
            {
                selected = &pass;
            }

            ImGui::TableNextRow();
            ImGui::PushID(&pass);
            if (!isLive)
            {
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            }

            ImGui::TableNextColumn();
            if (isLive)
            {
                ImGui::Text("%u", pass.compiledOrder);
            }
            else
            {
                ImGui::TextUnformatted("-");
            }

            ImGui::TableNextColumn();
            char label[96]{};
            (void)gp::log::formatTo(
                label,
                "{}{}{}",
                pass.isMergedWithPrevious ? "  + " : "",
                pass.name.baseCString(),
                isLive ? "" : " (culled)"
            );
            if (ImGui::Selectable(label, isSelected, ImGuiSelectableFlags_SpanAllColumns))
            {
                m_selectedPass = pass.name;
                selected = &pass;
            }
            if (pass.isMergedWithPrevious && ImGui::IsItemHovered())
            {
                ImGui::SetTooltip("Continues the previous pass's hardware render pass (no end/begin between them).");
            }

            ImGui::TableNextColumn();
            if (isLive)
            {
                ImGui::TextColored(
                    pass.isAsyncCompute ? kAsyncColor : kGraphicsColor, "%s", pass.isAsyncCompute ? "Async" : "Graphics"
                );
            }

            ImGui::TableNextColumn();
            ImGui::TextUnformatted(passKindLabel(pass.flags));

            ImGui::TableNextColumn();
            if (isLive)
            {
                ImGui::Text("%u", pass.waveLevel);
            }

            ImGui::TableNextColumn();
            if (isLive && pass.barrierCount > 0u)
            {
                ImGui::Text("%u", pass.barrierCount);
            }

            ImGui::TableNextColumn();
            if (isLive && pass.gpuMilliseconds >= 0.0f)
            {
                char timeLabel[16]{};
                (void)gp::log::formatTo(timeLabel, "{:.3f}", static_cast<gp::Float64>(pass.gpuMilliseconds));
                ImGui::ProgressBar(
                    slowestMilliseconds > 0.0f ? pass.gpuMilliseconds / slowestMilliseconds : 0.0f,
                    ImVec2(-FLT_MIN, 0.0f),
                    timeLabel
                );
            }

            if (!isLive)
            {
                ImGui::PopStyleColor();
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    ImGui::EndChild();

    ImGui::SameLine();
    ImGui::BeginChild("##rdgpassdetails", ImVec2(0.0f, 0.0f));
    if (selected == nullptr)
    {
        ImGui::TextDisabled("Select a pass to see the resources it reads and writes.");
        ImGui::EndChild();
        return;
    }

    ImGui::Text("%s", selected->name.baseCString());
    ImGui::TextDisabled(
        "%s on %s  |  %u accesses",
        passKindLabel(selected->flags),
        selected->isAsyncCompute ? "async compute" : "graphics",
        selected->accessCount
    );
    if (ImGui::BeginTable("##rdgaccesses", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV))
    {
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 44.0f * uiScale);
        ImGui::TableSetupColumn("Resource", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Kind", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn("State", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableHeadersRow();
        for (gp::UInt32 index = 0u; index < selected->accessCount; ++index)
        {
            const gp::rdg::RDGSnapshotAccess& access = snapshot.accesses[selected->accessOffset + index];
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextColored(access.isWrite ? kWriteColor : kGraphicsColor, "%s", access.isWrite ? "Write" : "Read");
            ImGui::TableNextColumn();
            if (ioInspectedTexture != nullptr && access.resourceKind == gp::rdg::RDGResourceKind::Texture)
            {
                // A write row shows what this pass left in the texture (`name@version`), a read row its final contents.
                const gp::UInt32 version =
                    access.isWrite
                        ? gp::rdg::findSnapshotTextureVersion(
                              snapshot, static_cast<gp::UInt32>(selected - snapshot.passes.data()), access.resourceIndex
                          )
                        : 0u;
                const bool isInspected =
                    ioInspectedTexture->texture == access.resourceName && ioInspectedTexture->version == version;
                ImGui::PushID(static_cast<int>(index));
                if (isInspected)
                {
                    ImGui::PushStyleColor(ImGuiCol_Text, kInspectColor);
                }
                if (ImGui::Selectable(access.resourceName.baseCString(), isInspected))
                {
                    *ioInspectedTexture = isInspected ? RenderGraphInspectTarget{}
                                                      : RenderGraphInspectTarget{ access.resourceName, version };
                }
                if (isInspected)
                {
                    ImGui::PopStyleColor();
                }
                if (ImGui::IsItemHovered())
                {
                    ImGui::SetTooltip(
                        "%s",
                        isInspected ? "Inspecting live in Viewport (click to clear)"
                                    : "Click to inspect this RDG texture live in Viewport"
                    );
                }
                ImGui::PopID();
            }
            else
            {
                ImGui::TextUnformatted(access.resourceName.baseCString());
            }
            ImGui::TableNextColumn();
            ImGui::TextDisabled("%s", resourceKindLabel(access.resourceKind));
            ImGui::TableNextColumn();
            char state[160]{};
            formatAccess(access.access, state, sizeof(state));
            ImGui::TextUnformatted(state);
        }
        ImGui::EndTable();
    }
    ImGui::EndChild();
}

void RenderGraphPanel::drawResourcesTab(
    const gp::rdg::RDGGraphSnapshot& snapshot,
    const gp::Float32 uiScale,
    RenderGraphInspectTarget* const ioInspectedTexture
) noexcept
{
    // One span per resource over the live passes; passes are in execution order, so only the end moves.
    m_resourceSpans.clear();
    for (gp::UInt32 order = 0u; order < snapshot.livePassCount; ++order)
    {
        const gp::rdg::RDGSnapshotPass& pass = snapshot.passes[order];
        for (gp::UInt32 index = 0u; index < pass.accessCount; ++index)
        {
            const gp::UInt32 accessIndex = pass.accessOffset + index;
            const gp::rdg::RDGSnapshotAccess& access = snapshot.accesses[accessIndex];
            bool isKnown = false;
            for (ResourceSpan& span: m_resourceSpans)
            {
                const gp::rdg::RDGSnapshotAccess& first = snapshot.accesses[span.accessIndex];
                if (first.resourceKind == access.resourceKind && first.resourceIndex == access.resourceIndex)
                {
                    span.lastOrder = order;
                    isKnown = true;
                    break;
                }
            }
            if (!isKnown)
            {
                m_resourceSpans.pushBack(ResourceSpan{ accessIndex, order, order });
            }
        }
    }

    constexpr ImGuiTableFlags kTableFlags =
        ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable;
    if (!ImGui::BeginTable("##rdgresources", 4, kTableFlags))
    {
        return;
    }
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("Resource", ImGuiTableColumnFlags_WidthFixed, 180.0f * uiScale);
    ImGui::TableSetupColumn("Kind", ImGuiTableColumnFlags_WidthFixed, 70.0f * uiScale);
    ImGui::TableSetupColumn("Lifetime", ImGuiTableColumnFlags_WidthFixed, 80.0f * uiScale);
    ImGui::TableSetupColumn("Live range over execution order", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableHeadersRow();

    const gp::Float32 passCount = static_cast<gp::Float32>(snapshot.livePassCount > 0u ? snapshot.livePassCount : 1u);
    gp::UInt32 rowIndex = 0u;
    for (const ResourceSpan& span: m_resourceSpans)
    {
        const gp::rdg::RDGSnapshotAccess& access = snapshot.accesses[span.accessIndex];
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        if (ioInspectedTexture != nullptr && access.resourceKind == gp::rdg::RDGResourceKind::Texture)
        {
            const bool isInspected =
                ioInspectedTexture->texture == access.resourceName && ioInspectedTexture->version == 0u;
            ImGui::PushID(static_cast<int>(rowIndex));
            if (isInspected)
            {
                ImGui::PushStyleColor(ImGuiCol_Text, kInspectColor);
            }
            if (ImGui::Selectable(access.resourceName.baseCString(), isInspected))
            {
                *ioInspectedTexture =
                    isInspected ? RenderGraphInspectTarget{} : RenderGraphInspectTarget{ access.resourceName, 0u };
            }
            if (isInspected)
            {
                ImGui::PopStyleColor();
            }
            if (ImGui::IsItemHovered())
            {
                ImGui::SetTooltip(
                    "%s",
                    isInspected ? "Inspecting live in Viewport (click to clear)"
                                : "Click to inspect this RDG texture live in Viewport"
                );
            }
            ImGui::PopID();
        }
        else
        {
            ImGui::TextUnformatted(access.resourceName.baseCString());
        }
        ++rowIndex;
        ImGui::TableNextColumn();
        ImGui::TextDisabled("%s", resourceKindLabel(access.resourceKind));
        ImGui::TableNextColumn();
        ImGui::TextDisabled("%s", lifetimeLabel(access.lifetime));
        ImGui::TableNextColumn();

        // One slot per live pass; the bar covers the slots from first to last use.
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        const gp::Float32 width = ImGui::GetContentRegionAvail().x;
        const gp::Float32 height = ImGui::GetTextLineHeight();
        const gp::Float32 slot = width / passCount;
        const bool isTransient = access.lifetime == gp::rdg::RDGResourceLifetime::Transient;
        ImDrawList* const drawList = ImGui::GetWindowDrawList();
        drawList->AddRectFilled(
            ImVec2(origin.x + slot * static_cast<gp::Float32>(span.firstOrder) + 1.0f, origin.y + 2.0f),
            ImVec2(origin.x + slot * static_cast<gp::Float32>(span.lastOrder + 1u) - 1.0f, origin.y + height - 2.0f),
            ImGui::GetColorU32(isTransient ? kGraphicsColor : kPersistentColor),
            3.0f * uiScale
        );
        ImGui::Dummy(ImVec2(width, height));
        if (ImGui::IsItemHovered())
        {
            const gp::rdg::RDGSnapshotPass& firstPass = snapshot.passes[span.firstOrder];
            const gp::rdg::RDGSnapshotPass& lastPass = snapshot.passes[span.lastOrder];
            ImGui::SetTooltip(
                "#%u %s  ->  #%u %s",
                span.firstOrder,
                firstPass.name.baseCString(),
                span.lastOrder,
                lastPass.name.baseCString()
            );
        }
    }
    ImGui::EndTable();
}

}   // namespace gp::editor
