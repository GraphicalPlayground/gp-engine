// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "ui/RenderGraphPanel.hpp"
#include "imgui.h"
#include "RDGGraphSnapshot.hpp"
#include <cstdio>

namespace gp::editor
{

namespace
{

/// @brief Queue colors, matching `r.RDG.Dump`'s GraphViz output (graphics blue, async compute orange).
constexpr ImVec4 kGraphicsColor{ 0.62f, 0.79f, 0.88f, 1.0f };
constexpr ImVec4 kAsyncColor{ 0.99f, 0.68f, 0.42f, 1.0f };

/// @brief Write-access and imported/extracted-resource colors.
constexpr ImVec4 kWriteColor{ 0.95f, 0.55f, 0.55f, 1.0f };
constexpr ImVec4 kPersistentColor{ 0.74f, 0.62f, 0.92f, 1.0f };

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
    gp::USize length = 0u;
    outText[0] = '\0';
    for (gp::UInt32 bit = 0u; bit < sizeof(kBitNames) / sizeof(kBitNames[0]); ++bit)
    {
        if ((bits & (1u << bit)) == 0u || length >= capacity)
        {
            continue;
        }
        const int written =
            std::snprintf(outText + length, capacity - length, length == 0u ? "%s" : "|%s", kBitNames[bit]);
        length += (written > 0) ? static_cast<gp::USize>(written) : 0u;
    }
    if (bits == 0u)
    {
        (void)std::snprintf(outText, capacity, "Unknown");
    }
}

}   // namespace

bool RenderGraphPanel::draw(const gp::rdg::RDGGraphSnapshot& snapshot, bool& isOpen, const gp::Float32 uiScale) noexcept
{
    if (!ImGui::Begin("Render Graph", &isOpen))
    {
        ImGui::End();
        return false;
    }

    gp::UInt32 barrierCount = 0u;
    gp::Float32 gpuMilliseconds = 0.0f;
    for (const gp::rdg::RDGSnapshotPass& pass: snapshot.passes)
    {
        barrierCount += pass.barrierCount;
        gpuMilliseconds += pass.gpuMilliseconds > 0.0f ? pass.gpuMilliseconds : 0.0f;
    }
    ImGui::TextDisabled(
        "Frame %llu  |  %u live, %u culled  |  %u waves  |  %u barriers  |  %.3f ms GPU (sum of passes)",
        static_cast<unsigned long long>(snapshot.frameIndex),
        snapshot.livePassCount,
        static_cast<gp::UInt32>(snapshot.passes.size()) - snapshot.livePassCount,
        snapshot.waveCount,
        barrierCount,
        static_cast<gp::Float64>(gpuMilliseconds)
    );

    if (ImGui::BeginTabBar("##rdgtabs"))
    {
        if (ImGui::BeginTabItem("Passes"))
        {
            drawPassesTab(snapshot, uiScale);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Resources"))
        {
            drawResourcesTab(snapshot, uiScale);
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }

    ImGui::End();
    return true;
}

void RenderGraphPanel::drawPassesTab(const gp::rdg::RDGGraphSnapshot& snapshot, const gp::Float32 uiScale) noexcept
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
            (void)std::snprintf(
                label,
                sizeof(label),
                "%s%s%s",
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
                (void)std::snprintf(
                    timeLabel, sizeof(timeLabel), "%.3f", static_cast<gp::Float64>(pass.gpuMilliseconds)
                );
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
            ImGui::TextUnformatted(access.resourceName.baseCString());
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

void RenderGraphPanel::drawResourcesTab(const gp::rdg::RDGGraphSnapshot& snapshot, const gp::Float32 uiScale) noexcept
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
    for (const ResourceSpan& span: m_resourceSpans)
    {
        const gp::rdg::RDGSnapshotAccess& access = snapshot.accesses[span.accessIndex];
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(access.resourceName.baseCString());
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
