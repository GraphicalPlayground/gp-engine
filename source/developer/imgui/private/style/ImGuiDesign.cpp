// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "style/ImGuiDesign.hpp"
#include "imgui.h"
#include "imgui_internal.h"   // ImFabs, ImMax.
#include "style/ImGuiEditorFonts.inl"
#include "style/ImGuiTheme.hpp"
#include <cmath>

namespace gp::imgui
{

namespace
{

/// @brief Number of `FontRole` values.
constexpr gp::USize kFontRoleCount = 4u;

/// @brief Fonts registered by `addThemeFont()`, indexed by `FontRole`.
ImFont* g_themeFonts[kFontRoleCount]{};

/// @brief Global animation switch; see `setMotionEnabled()`.
bool g_isMotionEnabled = true;

/// @brief Adds one embedded TrueType blob to @p atlas.
/// @param[in,out] atlas Target atlas.
/// @param[in] data Font data in static storage.
/// @param[in] dataSize Size of @p data in bytes.
/// @param[in] name Debug name shown in ImGui's metrics window.
/// @return The new font, or `nullptr` on failure.
[[nodiscard]] ImFont* addEmbeddedFont(
    ImFontAtlas& atlas, const gp::UInt8* const data, const gp::USize dataSize, const char* const name
) noexcept
{
    ImFontConfig config{};
    config.FontDataOwnedByAtlas = false;   // Read-only static storage; the atlas must never free it.
    ImStrncpy(config.Name, name, sizeof(config.Name));
    // ImGui's API takes `void*` for historical reasons; with `FontDataOwnedByAtlas = false` it never writes to it.
    return atlas.AddFontFromMemoryTTF(const_cast<gp::UInt8*>(data), static_cast<int>(dataSize), 14.0f, &config);
}

}   // namespace

ImFont* addThemeFont(const ImGuiTheme theme, ImFontAtlas& atlas) noexcept
{
    for (ImFont*& font: g_themeFonts)
    {
        font = nullptr;
    }

    if (theme != ImGuiTheme::Modern)
    {
        ImFont* const fallback = atlas.AddFontDefaultVector();
        for (ImFont*& font: g_themeFonts)
        {
            font = fallback;
        }
        return fallback;
    }

    ImFont* const body =
        addEmbeddedFont(atlas, detail::kMonaSansRegularTtf, sizeof(detail::kMonaSansRegularTtf), "Mona Sans");
    if (body == nullptr)
    {
        return nullptr;
    }
    ImFont* const label =
        addEmbeddedFont(atlas, detail::kMonaSansMediumTtf, sizeof(detail::kMonaSansMediumTtf), "Mona Sans Medium");
    ImFont* const heading = addEmbeddedFont(
        atlas, detail::kMonaSansSemiBoldTtf, sizeof(detail::kMonaSansSemiBoldTtf), "Mona Sans SemiBold"
    );
    ImFont* const mono = addEmbeddedFont(
        atlas, detail::kMonaSansMonoRegularTtf, sizeof(detail::kMonaSansMonoRegularTtf), "Mona Sans Mono"
    );

    // A role whose face failed to load degrades to the body font instead of leaving a null in the registry.
    g_themeFonts[static_cast<gp::USize>(FontRole::Body)] = body;
    g_themeFonts[static_cast<gp::USize>(FontRole::Label)] = label != nullptr ? label : body;
    g_themeFonts[static_cast<gp::USize>(FontRole::Heading)] = heading != nullptr ? heading : body;
    g_themeFonts[static_cast<gp::USize>(FontRole::Mono)] = mono != nullptr ? mono : body;
    return body;
}

void clearThemeFonts() noexcept
{
    for (ImFont*& font: g_themeFonts)
    {
        font = nullptr;
    }
}

ImFont* getThemeFont(const FontRole role) noexcept
{
    ImFont* const font = g_themeFonts[static_cast<gp::USize>(role)];
    return font != nullptr ? font : ImGui::GetFont();
}

void pushThemeFont(const FontRole role) noexcept
{
    ImGui::PushFont(getThemeFont(role), ImGui::GetStyle().FontSizeBase);
}

void popThemeFont() noexcept
{
    ImGui::PopFont();
}

void setMotionEnabled(const bool isEnabled) noexcept
{
    g_isMotionEnabled = isEnabled;
}

bool isMotionEnabled() noexcept
{
    return g_isMotionEnabled;
}

gp::Float32 animateTowards(const ImGuiID id, const gp::Float32 target, const gp::Float32 durationSeconds) noexcept
{
    ImGuiStorage* const storage = ImGui::GetStateStorage();
    const gp::Float32 current =
        storage->GetFloat(id, target);   // First sight: start at the target, no intro animation.
    if (!g_isMotionEnabled || durationSeconds <= 0.0f)
    {
        storage->SetFloat(id, target);
        return target;
    }

    const gp::Float32 tau = durationSeconds / 3.0f;
    const gp::Float32 blend = 1.0f - std::exp(-ImGui::GetIO().DeltaTime / tau);
    gp::Float32 next = current + (target - current) * blend;
    if (ImFabs(target - next) < 0.001f)
    {
        next = target;   // Snap the tail so settled widgets stop changing (and stop re-rasterizing differently).
    }
    storage->SetFloat(id, next);
    return next;
}

}   // namespace gp::imgui
