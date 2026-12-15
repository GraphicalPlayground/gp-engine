// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "ui/GiPanel.hpp"
#include "deferred/DeferredRenderer.hpp"
#include "gi/GiTypes.hpp"
#include "imgui.h"
#include "style/ImGuiDesign.hpp"
#include "style/ImGuiTheme.hpp"   // IWYU pragma: keep
#include "widgets/ImGuiEditorWidgets.hpp"
#include "widgets/ImGuiPropertyGrid.hpp"

namespace gp::editor
{

namespace
{

constexpr const char* kGiMethodLabels[] = {
    "None",
    "SSGI",
    "Dynamic",
    "PathTraced",
};

constexpr gp::Int32 kGiMethodCount = 4;

}   // namespace

void drawGiSection(
    gp::renderer::DeferredRendererSettings* const rendererSettings, const gp::renderer::GiSceneStats* const giStats
) noexcept
{
    if (rendererSettings == nullptr)
    {
        return;
    }

    if (!ImGui::SectionHeader("Global Illumination"))
    {
        return;
    }

    const gp::renderer::GiMethod activeMethod = gp::renderer::getConfiguredGiMethod();
    gp::Int32 methodIndex = static_cast<gp::Int32>(activeMethod);
    if (methodIndex < 0 || methodIndex >= kGiMethodCount)
    {
        methodIndex = 0;
    }

    if (ImGui::BeginPropertyGrid("##gi"))
    {
        ImGui::PropertyRow("GI Method");
        if (ImGui::Combo("##gimethod", &methodIndex, kGiMethodLabels, kGiMethodCount))
        {
            gp::renderer::setConfiguredGiMethod(static_cast<gp::renderer::GiMethod>(methodIndex));
        }

        const bool isDynamicGi =
            (activeMethod == gp::renderer::GiMethod::Dynamic) || (activeMethod == gp::renderer::GiMethod::SSGI);

        ImGui::BeginDisabled(!isDynamicGi);
        ImGui::PropertyRow("Hardware RT Fallback");
        ImGui::ToggleSwitch("##gihwrt", &rendererSettings->enableGiHardwareRayTracing);
        ImGui::PropertyRow("Diffuse Intensity");
        ImGui::SliderFloat("##gidiffuse", &rendererSettings->giDiffuseIntensity, 0.0f, 4.0f, "%.2f");
        ImGui::PropertyRow("Reflection Intensity");
        ImGui::SliderFloat("##girefl", &rendererSettings->giReflectionIntensity, 0.0f, 4.0f, "%.2f");
        ImGui::PropertyRow("Reflection Max Rough");
        ImGui::SliderFloat("##gireflrough", &rendererSettings->giReflectionMaxRoughness, 0.05f, 1.0f, "%.2f");
        ImGui::PropertyRow("Stochastic Many-Lights");
        ImGui::ToggleSwitch("##gimanylights", &rendererSettings->enableStochasticManyLights);
        ImGui::BeginDisabled(!rendererSettings->enableStochasticManyLights);
        ImGui::PropertyRow("Many-Lights Blend");
        ImGui::SliderFloat("##gimanylightsblend", &rendererSettings->stochasticManyLightsBlend, 0.0f, 1.0f, "%.2f");
        ImGui::EndDisabled();
        ImGui::EndDisabled();

        ImGui::EndPropertyGrid();
    }

    if (giStats != nullptr)
    {
        gp::imgui::pushThemeFont(gp::imgui::FontRole::Mono);
        ImGui::TextDisabled(
            "GI State: %s (%s, gen %u)",
            gp::renderer::toString(giStats->activeMethod),
            giStats->isSceneDataAllocated ? "allocated" : "idle",
            giStats->allocationGeneration
        );
        if (giStats->isSceneDataAllocated)
        {
            ImGui::TextDisabled(
                "GI Scene: instances %u  dirty %u  views %u",
                giStats->trackedInstanceCount,
                giStats->dirtyBoundsCount,
                giStats->viewStateCount
            );
        }
        gp::imgui::popThemeFont();
    }
}

}   // namespace gp::editor
