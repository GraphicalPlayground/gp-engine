// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "ui/VirtualGeometryPanel.hpp"
#include "geometry/ClusterPageResidency.hpp"
#include "virtualgeometry/raster/RasterBins.hpp"
#include <imgui.h>

namespace gp::editor
{

namespace
{

[[nodiscard]] const char* describePageResidency(const gp::UInt32 pageIndex, const gp::UInt32 pageFlags) noexcept
{
    if (pageIndex == gp::renderer::kVirtualGeometryInvalidId)
    {
        return "Unpaged";
    }
    const gp::rendercore::PageResidencyFlags flags = static_cast<gp::rendercore::PageResidencyFlags>(pageFlags);
    if ((flags & gp::rendercore::PageResidencyFlags::Pinned) != gp::rendercore::PageResidencyFlags::None)
    {
        return "Pinned (Root)";
    }
    if ((flags & gp::rendercore::PageResidencyFlags::Resident) != gp::rendercore::PageResidencyFlags::None)
    {
        return "Resident";
    }
    if ((flags & gp::rendercore::PageResidencyFlags::PendingUpload) != gp::rendercore::PageResidencyFlags::None)
    {
        return "Pending Upload";
    }
    return "Not Resident";
}

}   // namespace

bool VirtualGeometryPanel::draw(
    const gp::renderer::VirtualGeometryInspectData& inspectData,
    bool& isOpen,
    gp::renderer::BufferVisualization& ioVisualization,
    bool* const ioEnableShaderPrint
) noexcept
{
    if (!isOpen)
    {
        return false;
    }

    bool isVisible = false;
    if (ImGui::Begin("Virtual Geometry", &isOpen))
    {
        isVisible = true;

        // 1. Visualization mode quick switcher.
        ImGui::SeparatorText("Visualization");

        struct ModeButton
        {
            const char* label;
            gp::renderer::BufferVisualization mode;
        };

        constexpr ModeButton kModes[] = {
            {            "Off",            gp::renderer::BufferVisualization::Off },
            {     "Cluster ID",      gp::renderer::BufferVisualization::ClusterID },
            {    "Triangle ID",     gp::renderer::BufferVisualization::TriangleID },
            {       "HW vs SW", gp::renderer::BufferVisualization::RasterizerPath },
            {     "Raster Bin",      gp::renderer::BufferVisualization::RasterBin },
            {    "Shading Bin",     gp::renderer::BufferVisualization::ShadingBin },
            {      "LOD Level",       gp::renderer::BufferVisualization::LodLevel },
            {      "DAG Group",   gp::renderer::BufferVisualization::ClusterGroup },
            { "Page Residency",  gp::renderer::BufferVisualization::PageResidency },
            {       "Overdraw",       gp::renderer::BufferVisualization::Overdraw },
        };
        for (gp::UInt32 i = 0u; i < static_cast<gp::UInt32>(sizeof(kModes) / sizeof(kModes[0])); ++i)
        {
            if (i > 0u && (i % 5u) != 0u)
            {
                ImGui::SameLine();
            }
            const bool active = (ioVisualization == kModes[i].mode);
            if (active)
            {
                ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
            }
            if (ImGui::SmallButton(kModes[i].label))
            {
                ioVisualization = kModes[i].mode;
            }
            if (active)
            {
                ImGui::PopStyleColor();
            }
        }

        // 2. Pixel Picker readout.
        ImGui::SeparatorText("Pixel Picker");
        ImGui::Checkbox("Follow Viewport Cursor", &m_followCursor);
        if (ioEnableShaderPrint != nullptr)
        {
            ImGui::SameLine();
            ImGui::Checkbox("ShaderPrint Crosshair", ioEnableShaderPrint);
        }

        const gp::renderer::VirtualGeometryPickResult& pick = inspectData.pick;
        ImGui::Text("Pixel: (%u, %u)  [%s]", pick.pixelX, pick.pixelY, pick.valid != 0u ? "Geometry" : "Sky");
        if (pick.valid != 0u)
        {
            if (ImGui::BeginTable("VgPickTable", 2, ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp))
            {
                const auto rowU32 = [](const char* const label, const gp::UInt32 value)
                {
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0);
                    ImGui::TextUnformatted(label);
                    ImGui::TableSetColumnIndex(1);
                    ImGui::Text("%u", value);
                };
                const auto rowOptId = [](const char* const label, const gp::UInt32 value)
                {
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0);
                    ImGui::TextUnformatted(label);
                    ImGui::TableSetColumnIndex(1);
                    if (value == gp::renderer::kVirtualGeometryInvalidId)
                    {
                        ImGui::TextUnformatted("N/A (Unpaged)");
                    }
                    else
                    {
                        ImGui::Text("%u", value);
                    }
                };
                const auto rowStr = [](const char* const label, const char* const value)
                {
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0);
                    ImGui::TextUnformatted(label);
                    ImGui::TableSetColumnIndex(1);
                    ImGui::TextUnformatted(value);
                };

                rowU32("Instance", pick.instanceIndex);
                rowU32("Cluster Slot", pick.clusterSlot);
                rowU32("Meshlet / Fixup", pick.meshletIndex);
                rowU32("Triangle ID", pick.triangleId);
                rowOptId("DAG Group", pick.groupIndex);
                rowOptId("Virtual Page", pick.pageIndex);
                rowOptId("Physical Pool Slot", pick.physicalSlot);
                rowStr("Page Residency", describePageResidency(pick.pageIndex, pick.pageFlags));
                rowU32("LOD / Hierarchy Depth", pick.lodLevel);
                rowStr("Rasterizer", pick.isSwRaster != 0u ? "SW Compute" : "HW Graphics");
                rowStr(
                    "Raster Bin",
                    pick.rasterBin == static_cast<gp::UInt32>(gp::renderer::RasterBinKind::Masked)
                        ? "Masked (Alpha-Tested)"
                        : "Fixed-Function (Opaque)"
                );
                rowU32("Shading Bin (Material)", pick.materialIndex);
                ImGui::EndTable();
            }
        }

        // 3. Hierarchy / LOD Depth Histogram.
        ImGui::SeparatorText("Hierarchy / LOD Depth Histogram");
        gp::Float32 histFloats[gp::renderer::kVirtualGeometryMaxLodBuckets]{};
        gp::UInt64 totalPixels = 0ull;
        gp::Float32 maxBucket = 1.0f;
        gp::UInt32 highestActiveLod = 0u;
        for (gp::UInt32 i = 0u; i < gp::renderer::kVirtualGeometryMaxLodBuckets; ++i)
        {
            const gp::UInt32 count = inspectData.lodHistogram[i];
            histFloats[i] = static_cast<gp::Float32>(count);
            totalPixels += static_cast<gp::UInt64>(count);
            if (histFloats[i] > maxBucket)
            {
                maxBucket = histFloats[i];
            }
            if (count > 0u)
            {
                highestActiveLod = i;
            }
        }
        const gp::UInt32 plotBins = (highestActiveLod + 1u < 8u) ? 8u : (highestActiveLod + 1u);
        ImGui::PlotHistogram(
            "##LodHist",
            histFloats,
            static_cast<int>(plotBins),
            0,
            "Pixels per LOD Depth",
            0.0f,
            maxBucket,
            ImVec2(-1.0f, 80.0f)
        );
        if (totalPixels > 0ull &&
            ImGui::BeginTable("VgLodHistTable", 3, ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchSame))
        {
            ImGui::TableSetupColumn("LOD");
            ImGui::TableSetupColumn("Pixels");
            ImGui::TableSetupColumn("Share");
            ImGui::TableHeadersRow();
            for (gp::UInt32 i = 0u; i <= highestActiveLod; ++i)
            {
                const gp::UInt32 count = inspectData.lodHistogram[i];
                if (count == 0u)
                {
                    continue;
                }
                const gp::Float32 pct =
                    100.0f * static_cast<gp::Float32>(count) / static_cast<gp::Float32>(totalPixels);
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::Text("LOD %u", i);
                ImGui::TableSetColumnIndex(1);
                ImGui::Text("%u", count);
                ImGui::TableSetColumnIndex(2);
                ImGui::Text("%.1f%%", static_cast<double>(pct));
            }
            ImGui::EndTable();
        }
    }
    ImGui::End();
    return isVisible;
}

}   // namespace gp::editor
