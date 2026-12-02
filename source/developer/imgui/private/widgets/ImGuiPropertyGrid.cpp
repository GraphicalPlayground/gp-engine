// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "widgets/ImGuiPropertyGrid.hpp"
#include "imgui.h"
#include "imgui_internal.h"   // ImLerp, ImClamp.

namespace ImGui
{

bool BeginPropertyGrid(const char* const strId, const gp::Float32 labelRatio) noexcept
{
    // Inner vertical border + resizable columns: the draggable label/value splitter of UE5's Details view.
    constexpr ImGuiTableFlags kFlags = ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_BordersInnerV |
                                       ImGuiTableFlags_Resizable | ImGuiTableFlags_NoSavedSettings;
    if (!ImGui::BeginTable(strId, 2, kFlags))
    {
        return false;
    }
    const gp::Float32 ratio = ImClamp(labelRatio, 0.05f, 0.95f);
    ImGui::TableSetupColumn("Label", ImGuiTableColumnFlags_WidthStretch, ratio);
    ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch, 1.0f - ratio);
    return true;
}

void EndPropertyGrid() noexcept
{
    ImGui::EndTable();
}

void PropertyRow(const char* const label) noexcept
{
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::AlignTextToFramePadding();
    // Labels sit between body text and disabled text: readable, yet visually subordinate to the values they name.
    const ImVec4 labelColor =
        ImLerp(ImGui::GetStyleColorVec4(ImGuiCol_Text), ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled), 0.35f);
    ImGui::PushStyleColor(ImGuiCol_Text, labelColor);
    ImGui::TextUnformatted(label);
    ImGui::PopStyleColor();
    ImGui::TableNextColumn();
    ImGui::SetNextItemWidth(-FLT_MIN);
}

}   // namespace ImGui
