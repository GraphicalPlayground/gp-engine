// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "widgets/ImGuiEditorWidgets.hpp"
#include "imgui.h"
#include "imgui_internal.h"   // ImLerp, ImFloor, ImMax, FindRenderedTextEnd.
#include "style/ImGuiDesign.hpp"
#include <cmath>

namespace gp::imgui
{

namespace
{

/// @brief UE5 play-in-editor green.
constexpr ImVec4 kPlayColor = ImVec4(0.24f, 0.75f, 0.35f, 1.0f);

/// @brief UE5 stop red.
constexpr ImVec4 kStopColor = ImVec4(0.88f, 0.29f, 0.24f, 1.0f);

/// @brief Fill of `ButtonVariant::Danger`.
constexpr ImVec4 kDangerColor = ImVec4(0.78f, 0.22f, 0.22f, 1.0f);

/// @brief Neutral control outline (checkbox box, switch track) before it turns accent.
constexpr ImVec4 kOutlineColor = ImVec4(0.32f, 0.32f, 0.32f, 1.0f);

/// @brief Linear blend of two colors, keeping the alpha of the blend (not of @p a).
/// @param[in] a Color at @p t = 0.
/// @param[in] b Color at @p t = 1.
/// @param[in] t Blend factor in `[0, 1]`.
/// @return Blended color.
[[nodiscard]] ImVec4 mix(const ImVec4& a, const ImVec4& b, const gp::Float32 t) noexcept
{
    return ImVec4(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t);
}

/// @brief Returns @p color with its alpha multiplied by @p factor.
/// @param[in] color Source color.
/// @param[in] factor Alpha multiplier.
/// @return Faded color.
[[nodiscard]] ImVec4 fade(const ImVec4& color, const gp::Float32 factor) noexcept
{
    return ImVec4(color.x, color.y, color.z, color.w * factor);
}

/// @brief Draws the keyboard-focus ring (accent, 1.5 px, outset 1 px) over the last item while it is nav-focused.
/// @details The ring fades over `motion::kFocus`. It is gated on `NavVisible`, so mouse users never see it (as in
///          browsers' `:focus-visible`), while keyboard and gamepad users always know where focus is.
/// @param[in] rounding Corner radius of the ring (the control's own radius plus the outset).
void drawFocusRing(const gp::Float32 rounding) noexcept
{
    const bool isFocused = ImGui::IsItemFocused() && ImGui::GetIO().NavVisible;
    const gp::Float32 t = animateTowards(ImGui::GetItemID() ^ 0x464F4355u, isFocused ? 1.0f : 0.0f, motion::kFocus);
    if (t <= 0.0f)
    {
        return;
    }
    const ImVec2 outset(1.0f, 1.0f);
    ImVec4 ring = ImGui::GetStyleColorVec4(ImGuiCol_CheckMark);
    ring.w *= t;
    ImGui::GetWindowDrawList()->AddRect(
        ImVec2(ImGui::GetItemRectMin().x - outset.x, ImGui::GetItemRectMin().y - outset.y),
        ImVec2(ImGui::GetItemRectMax().x + outset.x, ImGui::GetItemRectMax().y + outset.y),
        ImGui::GetColorU32(ring),
        rounding + 1.0f,
        1.5f
    );
}

/// @brief Draws a toolbar glyph centered on @p center.
/// @details Glyphs are built from filled triangles and rectangles only, snapped to whole pixels, so they stay crisp at
///          any DPI without an icon font. @p halfSize is the glyph's half-extent.
/// @param[in,out] drawList Target draw list.
/// @param[in] icon Glyph to draw.
/// @param[in] center Glyph center in screen space.
/// @param[in] halfSize Half-extent of the glyph in pixels.
/// @param[in] color Fill color.
void drawToolbarIcon(
    ImDrawList* const drawList,
    const ToolbarIcon icon,
    const ImVec2& center,
    const gp::Float32 halfSize,
    const ImU32 color
) noexcept
{
    const gp::Float32 cx = center.x;
    const gp::Float32 cy = center.y;
    const gp::Float32 s = halfSize;
    switch (icon)
    {
    case ToolbarIcon::Play:
        drawList->AddTriangleFilled(
            ImVec2(cx - s * 0.75f, cy - s), ImVec2(cx - s * 0.75f, cy + s), ImVec2(cx + s, cy), color
        );
        break;
    case ToolbarIcon::Pause:
        drawList->AddRectFilled(ImVec2(cx - s * 0.80f, cy - s), ImVec2(cx - s * 0.25f, cy + s), color);
        drawList->AddRectFilled(ImVec2(cx + s * 0.25f, cy - s), ImVec2(cx + s * 0.80f, cy + s), color);
        break;
    case ToolbarIcon::Stop:
        drawList->AddRectFilled(
            ImVec2(cx - s * 0.8f, cy - s * 0.8f), ImVec2(cx + s * 0.8f, cy + s * 0.8f), color, 1.0f
        );
        break;
    case ToolbarIcon::StepForward:
        drawList->AddTriangleFilled(ImVec2(cx - s, cy - s), ImVec2(cx - s, cy + s), ImVec2(cx + s * 0.40f, cy), color);
        drawList->AddRectFilled(ImVec2(cx + s * 0.50f, cy - s), ImVec2(cx + s, cy + s), color);
        break;
    case ToolbarIcon::None:
    default:
        break;
    }
}

/// @brief Picks the glyph color: semantic green/red for Play/Stop, the text color otherwise.
/// @param[in] icon Glyph.
/// @return Packed color (already multiplied by the style alpha, so disabled buttons fade).
[[nodiscard]] ImU32 toolbarIconColor(const ToolbarIcon icon) noexcept
{
    switch (icon)
    {
    case ToolbarIcon::Play:
        return ImGui::GetColorU32(kPlayColor);
    case ToolbarIcon::Stop:
        return ImGui::GetColorU32(kStopColor);
    case ToolbarIcon::None:
    case ToolbarIcon::Pause:
    case ToolbarIcon::StepForward:
    default:
        return ImGui::GetColorU32(ImGuiCol_Text);
    }
}

/// @brief Per-frame interaction state of a custom-drawn control, with animation already applied.
struct ControlState
{
    /// @brief True on the frame the control was activated.
    bool isPressed{ false };

    /// @brief Hover amount in `[0, 1]`.
    gp::Float32 hover{ 0.0f };

    /// @brief Held-down amount in `[0, 1]`.
    gp::Float32 press{ 0.0f };
};

/// @brief Submits an invisible button of @p size and returns its animated interaction state.
/// @details Two animated scalars share the control's ID: hover (fast, symmetric) and press (faster, so a click
///          registers visually before the mouse is released). IDs are derived from the item ID so they cannot collide
///          with the widget's own storage keys.
/// @param[in] label Item ID source.
/// @param[in] size Item size.
/// @return Interaction state.
[[nodiscard]] ControlState beginControl(const char* const label, const ImVec2& size) noexcept
{
    ControlState state{};
    state.isPressed = ImGui::InvisibleButton(label, size);
    const ImGuiID id = ImGui::GetItemID();
    state.hover = animateTowards(id ^ 0x484F5645u, ImGui::IsItemHovered() ? 1.0f : 0.0f, motion::kHover);
    state.press = animateTowards(id ^ 0x50524553u, ImGui::IsItemActive() ? 1.0f : 0.0f, motion::kPress);
    return state;
}

}   // namespace

}   // namespace gp::imgui

namespace ImGui
{

bool SectionHeader(const char* const label, const bool isDefaultOpen) noexcept
{
    const ImGuiStyle& style = ImGui::GetStyle();
    const gp::Float32 height = ImGui::GetFrameHeight() + 2.0f;
    const gp::Float32 width = ImMax(ImGui::GetContentRegionAvail().x, 1.0f);

    ImGui::PushID(label);
    const ImGuiID openId = ImGui::GetID("##open");
    ImGuiStorage* const storage = ImGui::GetStateStorage();
    bool isOpen = storage->GetInt(openId, isDefaultOpen ? 1 : 0) != 0;

    const gp::imgui::ControlState state = gp::imgui::beginControl("##header", ImVec2(width, height));
    if (state.isPressed)
    {
        isOpen = !isOpen;
        storage->SetInt(openId, isOpen ? 1 : 0);
    }
    const gp::Float32 openT =
        gp::imgui::animateTowards(openId ^ 0x4F50454Eu, isOpen ? 1.0f : 0.0f, gp::imgui::motion::kExpand);

    const ImVec2 rectMin = ImGui::GetItemRectMin();
    const ImVec2 rectMax = ImGui::GetItemRectMax();
    ImDrawList* const drawList = ImGui::GetWindowDrawList();

    const ImVec4 rest = ImGui::GetStyleColorVec4(ImGuiCol_TableHeaderBg);
    const ImVec4 hovered = gp::imgui::mix(rest, ImVec4(1.0f, 1.0f, 1.0f, rest.w), 0.07f);
    drawList->AddRectFilled(rectMin, rectMax, ImGui::GetColorU32(gp::imgui::mix(rest, hovered, state.hover)));
    drawList->AddLine(
        ImVec2(rectMin.x, rectMax.y - 0.5f), ImVec2(rectMax.x, rectMax.y - 0.5f), ImGui::GetColorU32(ImGuiCol_Border)
    );

    // Chevron: a right-pointing triangle rotated 90 degrees clockwise as the section opens.
    const gp::Float32 radius = ImFloor(ImGui::GetFontSize() * 0.22f) + 0.5f;
    const ImVec2 center(rectMin.x + style.FramePadding.x + radius + 2.0f, (rectMin.y + rectMax.y) * 0.5f);
    const gp::Float32 angle = openT * 1.5707963f;
    const gp::Float32 cosA = std::cos(angle);
    const gp::Float32 sinA = std::sin(angle);
    const ImVec2 base[3] = { ImVec2(-radius * 0.55f, -radius), ImVec2(-radius * 0.55f, radius), ImVec2(radius, 0.0f) };
    ImVec2 points[3];
    for (gp::Int32 index = 0; index < 3; ++index)
    {
        points[index] = ImVec2(
            center.x + base[index].x * cosA - base[index].y * sinA,
            center.y + base[index].x * sinA + base[index].y * cosA
        );
    }
    drawList->AddTriangleFilled(
        points[0], points[1], points[2], ImGui::GetColorU32(ImGuiCol_Text, 0.55f + 0.30f * state.hover)
    );

    gp::imgui::pushThemeFont(gp::imgui::FontRole::Heading);
    const gp::Float32 textX = center.x + radius + style.ItemInnerSpacing.x + 4.0f;
    const gp::Float32 textY = rectMin.y + ImFloor((height - ImGui::GetFontSize()) * 0.5f);
    drawList->AddText(
        ImVec2(textX, textY), ImGui::GetColorU32(ImGuiCol_Text), label, ImGui::FindRenderedTextEnd(label)
    );
    gp::imgui::popThemeFont();

    gp::imgui::drawFocusRing(0.0f);
    ImGui::PopID();
    return isOpen;
}

bool ToolbarButton(
    const char* const label, const gp::imgui::ToolbarIcon icon, const bool isToggled, const char* const tooltip
) noexcept
{
    const ImGuiStyle& style = ImGui::GetStyle();
    const gp::Float32 height = ImGui::GetFrameHeight();
    const char* const labelEnd = ImGui::FindRenderedTextEnd(label);
    const bool hasIcon = icon != gp::imgui::ToolbarIcon::None;
    const bool hasText = labelEnd != label;

    gp::Float32 width = hasIcon ? height : 0.0f;
    if (hasText)
    {
        width += ImGui::CalcTextSize(label, labelEnd).x + style.FramePadding.x * (hasIcon ? 1.0f : 2.0f);
    }
    width = ImMax(width, height);

    const gp::imgui::ControlState state = gp::imgui::beginControl(label, ImVec2(width, height));
    const gp::Float32 toggleT = gp::imgui::animateTowards(
        ImGui::GetItemID() ^ 0x544F4747u, isToggled ? 1.0f : 0.0f, gp::imgui::motion::kToggle
    );
    if (tooltip != nullptr)
    {
        ImGui::SetItemTooltip("%s", tooltip);
    }

    const ImVec2 rectMin = ImGui::GetItemRectMin();
    const ImVec2 rectMax = ImGui::GetItemRectMax();
    ImDrawList* const drawList = ImGui::GetWindowDrawList();

    // Flat at rest: toolbars in AAA editors are rows of glyphs, and only interaction or state paints a background.
    const ImVec4 accent = ImGui::GetStyleColorVec4(ImGuiCol_CheckMark);
    const ImVec4 hoverWash = gp::imgui::fade(ImGui::GetStyleColorVec4(ImGuiCol_ButtonHovered), state.hover);
    const ImVec4 pressWash = gp::imgui::fade(ImGui::GetStyleColorVec4(ImGuiCol_Button), state.press);
    drawList->AddRectFilled(rectMin, rectMax, ImGui::GetColorU32(hoverWash), style.FrameRounding);
    drawList->AddRectFilled(rectMin, rectMax, ImGui::GetColorU32(pressWash), style.FrameRounding);
    if (toggleT > 0.0f)
    {
        drawList->AddRectFilled(
            rectMin, rectMax, ImGui::GetColorU32(gp::imgui::fade(accent, 0.30f * toggleT)), style.FrameRounding
        );
        // The underline grows from the center, so toggling reads as a mode switch rather than a color flash.
        const gp::Float32 halfWidth = (rectMax.x - rectMin.x - 6.0f) * 0.5f * toggleT;
        const gp::Float32 midX = (rectMin.x + rectMax.x) * 0.5f;
        drawList->AddRectFilled(
            ImVec2(midX - halfWidth, rectMax.y - 2.0f), ImVec2(midX + halfWidth, rectMax.y), ImGui::GetColorU32(accent)
        );
    }

    if (hasIcon)
    {
        const ImVec2 center(ImFloor(rectMin.x + height * 0.5f), ImFloor(rectMin.y + height * 0.5f));
        gp::imgui::drawToolbarIcon(drawList, icon, center, ImFloor(height * 0.24f), gp::imgui::toolbarIconColor(icon));
    }
    if (hasText)
    {
        gp::imgui::pushThemeFont(gp::imgui::FontRole::Label);
        const gp::Float32 textX = rectMin.x + (hasIcon ? height : style.FramePadding.x);
        drawList->AddText(
            ImVec2(textX, rectMin.y + style.FramePadding.y), ImGui::GetColorU32(ImGuiCol_Text), label, labelEnd
        );
        gp::imgui::popThemeFont();
    }
    gp::imgui::drawFocusRing(style.FrameRounding);
    return state.isPressed;
}

void ToolbarSeparator() noexcept
{
    const gp::Float32 height = ImGui::GetFrameHeight();
    ImGui::SameLine();
    const ImVec2 position = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddRectFilled(
        ImVec2(ImFloor(position.x), position.y + ImFloor(height * 0.2f)),
        ImVec2(ImFloor(position.x) + 1.0f, position.y + height - ImFloor(height * 0.2f)),
        ImGui::GetColorU32(ImGuiCol_TextDisabled, 0.45f)
    );
    ImGui::Dummy(ImVec2(1.0f, height));
    ImGui::SameLine();
}

bool ActionButton(
    const char* const label, const gp::imgui::ButtonVariant variant, const gp::Float32 width, const gp::Float32 height
) noexcept
{
    const ImGuiStyle& style = ImGui::GetStyle();
    const char* const labelEnd = ImGui::FindRenderedTextEnd(label);

    gp::imgui::pushThemeFont(gp::imgui::FontRole::Label);
    const ImVec2 textSize = ImGui::CalcTextSize(label, labelEnd);
    gp::imgui::popThemeFont();

    const gp::Float32 buttonWidth = width > 0.0f
                                        ? width
                                        : (width < 0.0f ? ImMax(ImGui::GetContentRegionAvail().x + width + 1.0f, 1.0f)
                                                        : textSize.x + style.FramePadding.x * 2.0f);
    const gp::Float32 buttonHeight = height > 0.0f ? height : ImGui::GetFrameHeight();

    const gp::imgui::ControlState state = gp::imgui::beginControl(label, ImVec2(buttonWidth, buttonHeight));
    const ImVec2 rectMin = ImGui::GetItemRectMin();
    const ImVec2 rectMax = ImGui::GetItemRectMax();

    ImVec4 rest;
    ImVec4 hovered;
    ImVec4 pressed;
    ImVec4 border;
    ImVec4 text = ImGui::GetStyleColorVec4(ImGuiCol_Text);
    switch (variant)
    {
    case gp::imgui::ButtonVariant::Primary:
        rest = ImGui::GetStyleColorVec4(ImGuiCol_CheckMark);
        hovered = gp::imgui::mix(rest, ImVec4(1.0f, 1.0f, 1.0f, 1.0f), 0.14f);
        pressed = gp::imgui::mix(rest, ImVec4(0.0f, 0.0f, 0.0f, 1.0f), 0.18f);
        border = gp::imgui::mix(rest, ImVec4(0.0f, 0.0f, 0.0f, 1.0f), 0.35f);
        text = ImVec4(1.0f, 1.0f, 1.0f, 1.0f);
        break;
    case gp::imgui::ButtonVariant::Danger:
        rest = gp::imgui::kDangerColor;
        hovered = gp::imgui::mix(rest, ImVec4(1.0f, 1.0f, 1.0f, 1.0f), 0.14f);
        pressed = gp::imgui::mix(rest, ImVec4(0.0f, 0.0f, 0.0f, 1.0f), 0.18f);
        border = gp::imgui::mix(rest, ImVec4(0.0f, 0.0f, 0.0f, 1.0f), 0.35f);
        text = ImVec4(1.0f, 1.0f, 1.0f, 1.0f);
        break;
    case gp::imgui::ButtonVariant::Ghost:
        rest = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
        hovered = ImGui::GetStyleColorVec4(ImGuiCol_ButtonHovered);
        pressed = ImGui::GetStyleColorVec4(ImGuiCol_Button);
        border = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
        break;
    case gp::imgui::ButtonVariant::Default:
    default:
        rest = ImGui::GetStyleColorVec4(ImGuiCol_Button);
        hovered = ImGui::GetStyleColorVec4(ImGuiCol_ButtonHovered);
        pressed = gp::imgui::mix(rest, ImVec4(0.0f, 0.0f, 0.0f, 1.0f), 0.25f);
        border = ImGui::GetStyleColorVec4(ImGuiCol_Border);
        break;
    }

    const ImVec4 fill = gp::imgui::mix(gp::imgui::mix(rest, hovered, state.hover), pressed, state.press);
    ImDrawList* const drawList = ImGui::GetWindowDrawList();
    drawList->AddRectFilled(rectMin, rectMax, ImGui::GetColorU32(fill), style.FrameRounding);
    if (border.w > 0.0f)
    {
        drawList->AddRect(rectMin, rectMax, ImGui::GetColorU32(border), style.FrameRounding);
    }

    gp::imgui::pushThemeFont(gp::imgui::FontRole::Label);
    // One-pixel press offset sells the "physical" depression at no layout cost.
    const ImVec2 textPos(
        ImFloor(rectMin.x + (buttonWidth - textSize.x) * 0.5f),
        ImFloor(rectMin.y + (buttonHeight - textSize.y) * 0.5f + state.press)
    );
    drawList->AddText(textPos, ImGui::GetColorU32(text), label, labelEnd);
    gp::imgui::popThemeFont();

    gp::imgui::drawFocusRing(style.FrameRounding);
    return state.isPressed;
}

bool AnimatedCheckbox(const char* const label, bool* const value) noexcept
{
    const ImGuiStyle& style = ImGui::GetStyle();
    const gp::Float32 rowHeight = ImGui::GetFrameHeight();
    const gp::Float32 boxSize = ImFloor(rowHeight * 0.72f);
    const char* const labelEnd = ImGui::FindRenderedTextEnd(label);
    const bool hasText = labelEnd != label;
    const gp::Float32 textWidth = hasText ? ImGui::CalcTextSize(label, labelEnd).x + style.ItemInnerSpacing.x : 0.0f;

    const gp::imgui::ControlState state = gp::imgui::beginControl(label, ImVec2(boxSize + textWidth, rowHeight));
    bool isChanged = false;
    if (state.isPressed)
    {
        *value = !*value;
        isChanged = true;
    }
    const gp::Float32 checkT =
        gp::imgui::animateTowards(ImGui::GetItemID() ^ 0x43484B53u, *value ? 1.0f : 0.0f, gp::imgui::motion::kToggle);

    const ImVec2 rectMin = ImGui::GetItemRectMin();
    const ImVec2 boxMin(rectMin.x, rectMin.y + ImFloor((rowHeight - boxSize) * 0.5f));
    const ImVec2 boxMax(boxMin.x + boxSize, boxMin.y + boxSize);
    ImDrawList* const drawList = ImGui::GetWindowDrawList();

    const ImVec4 accent = ImGui::GetStyleColorVec4(ImGuiCol_CheckMark);
    const ImVec4 recess = ImGui::GetStyleColorVec4(ImGuiCol_FrameBg);
    const ImVec4 recessHover = gp::imgui::mix(recess, ImVec4(1.0f, 1.0f, 1.0f, 1.0f), 0.05f);
    const ImVec4 fill = gp::imgui::mix(gp::imgui::mix(recess, recessHover, state.hover), accent, checkT);
    const ImVec4 outline = gp::imgui::mix(
        gp::imgui::mix(gp::imgui::kOutlineColor, ImVec4(0.5f, 0.5f, 0.5f, 1.0f), state.hover), accent, checkT
    );
    drawList->AddRectFilled(boxMin, boxMax, ImGui::GetColorU32(fill), 3.0f);
    drawList->AddRect(boxMin, boxMax, ImGui::GetColorU32(outline), 3.0f);

    // Tick: two strokes, drawn progressively. The short stroke takes the first 35 % of the animation, the long one
    // the remainder, so the mark appears to be written rather than faded in.
    if (checkT > 0.0f)
    {
        const ImVec2 p0(boxMin.x + boxSize * 0.24f, boxMin.y + boxSize * 0.54f);
        const ImVec2 p1(boxMin.x + boxSize * 0.44f, boxMin.y + boxSize * 0.74f);
        const ImVec2 p2(boxMin.x + boxSize * 0.78f, boxMin.y + boxSize * 0.30f);
        const gp::Float32 shortT = ImSaturate(checkT / 0.35f);
        const gp::Float32 longT = ImSaturate((checkT - 0.35f) / 0.65f);
        const ImU32 tickColor = ImGui::GetColorU32(ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
        const ImVec2 mid = ImLerp(p0, p1, shortT);
        drawList->PathLineTo(p0);
        drawList->PathLineTo(mid);
        if (longT > 0.0f)
        {
            drawList->PathLineTo(ImLerp(p1, p2, longT));
        }
        drawList->PathStroke(tickColor, ImMax(1.5f, boxSize * 0.13f));
    }

    if (hasText)
    {
        gp::imgui::pushThemeFont(gp::imgui::FontRole::Body);
        drawList->AddText(
            ImVec2(rectMin.x + boxSize + style.ItemInnerSpacing.x, rectMin.y + style.FramePadding.y),
            ImGui::GetColorU32(ImGuiCol_Text),
            label,
            labelEnd
        );
        gp::imgui::popThemeFont();
    }
    gp::imgui::drawFocusRing(3.0f);
    return isChanged;
}

bool ToggleSwitch(const char* const label, bool* const value) noexcept
{
    const ImGuiStyle& style = ImGui::GetStyle();
    const gp::Float32 rowHeight = ImGui::GetFrameHeight();
    const gp::Float32 trackHeight = ImFloor(rowHeight * 0.72f);
    const gp::Float32 trackWidth = ImFloor(trackHeight * 1.85f);
    const char* const labelEnd = ImGui::FindRenderedTextEnd(label);
    const bool hasText = labelEnd != label;
    const gp::Float32 textWidth = hasText ? ImGui::CalcTextSize(label, labelEnd).x + style.ItemInnerSpacing.x : 0.0f;

    const gp::imgui::ControlState state = gp::imgui::beginControl(label, ImVec2(trackWidth + textWidth, rowHeight));
    bool isChanged = false;
    if (state.isPressed)
    {
        *value = !*value;
        isChanged = true;
    }
    const gp::Float32 onT =
        gp::imgui::animateTowards(ImGui::GetItemID() ^ 0x53574954u, *value ? 1.0f : 0.0f, gp::imgui::motion::kToggle);

    const ImVec2 rectMin = ImGui::GetItemRectMin();
    const ImVec2 trackMin(rectMin.x, rectMin.y + ImFloor((rowHeight - trackHeight) * 0.5f));
    const ImVec2 trackMax(trackMin.x + trackWidth, trackMin.y + trackHeight);
    const gp::Float32 radius = trackHeight * 0.5f;
    ImDrawList* const drawList = ImGui::GetWindowDrawList();

    const ImVec4 accent = ImGui::GetStyleColorVec4(ImGuiCol_CheckMark);
    const ImVec4 offTrack = gp::imgui::mix(
        ImGui::GetStyleColorVec4(ImGuiCol_Button), ImGui::GetStyleColorVec4(ImGuiCol_ButtonHovered), state.hover
    );
    drawList->AddRectFilled(trackMin, trackMax, ImGui::GetColorU32(gp::imgui::mix(offTrack, accent, onT)), radius);

    // The thumb grows slightly while pressed (the iOS/Material "stretch" cue) and slides edge to edge.
    const gp::Float32 thumbRadius = radius - 2.5f + state.press * 1.0f;
    const gp::Float32 travel = trackWidth - radius * 2.0f;
    const ImVec2 thumbCenter(trackMin.x + radius + travel * onT, trackMin.y + radius);
    drawList->AddCircleFilled(thumbCenter, thumbRadius, ImGui::GetColorU32(ImVec4(0.96f, 0.96f, 0.96f, 1.0f)), 24);

    if (hasText)
    {
        gp::imgui::pushThemeFont(gp::imgui::FontRole::Body);
        drawList->AddText(
            ImVec2(rectMin.x + trackWidth + style.ItemInnerSpacing.x, rectMin.y + style.FramePadding.y),
            ImGui::GetColorU32(ImGuiCol_Text),
            label,
            labelEnd
        );
        gp::imgui::popThemeFont();
    }
    gp::imgui::drawFocusRing(radius);
    return isChanged;
}

bool SearchBox(const char* const label, char* const buffer, const gp::USize bufferSize, const char* const hint) noexcept
{
    const ImGuiStyle& style = ImGui::GetStyle();
    const gp::Float32 fontSize = ImGui::GetFontSize();
    // Deconstructive note: frame padding is symmetric, so widening it by one glyph reserves the magnifier slot on the
    // left *and* the clear-button slot on the right in one push, and typed text can never run under either.
    const gp::Float32 glyphSlot = style.FramePadding.x + fontSize;

    ImGui::PushID(label);
    ImGui::BeginGroup();

    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(glyphSlot, style.FramePadding.y));
    ImGui::SetNextItemAllowOverlap();   // The clear button is submitted on top of the field.
    bool isChanged = ImGui::InputTextWithHint("##query", hint, buffer, bufferSize);
    ImGui::PopStyleVar();

    const gp::Float32 focusT = gp::imgui::animateTowards(
        ImGui::GetItemID() ^ 0x53524348u, ImGui::IsItemActive() ? 1.0f : 0.0f, gp::imgui::motion::kFocus
    );
    const ImVec2 rectMin = ImGui::GetItemRectMin();
    const ImVec2 rectMax = ImGui::GetItemRectMax();
    const gp::Float32 centerY = ImFloor((rectMin.y + rectMax.y) * 0.5f);
    ImDrawList* const drawList = ImGui::GetWindowDrawList();

    // Accent outline fades in while typing: the standard "this field has focus" cue without a layout shift.
    if (focusT > 0.0f)
    {
        ImVec4 ring = ImGui::GetStyleColorVec4(ImGuiCol_CheckMark);
        ring.w *= focusT;
        drawList->AddRect(rectMin, rectMax, ImGui::GetColorU32(ring), style.FrameRounding, 1.5f);
    }

    // Magnifier: a ring and a 45-degree handle, sized from the font so it scales with the UI.
    const gp::Float32 radius = ImFloor(fontSize * 0.26f) + 0.5f;
    const ImVec2 lensCenter(ImFloor(rectMin.x + style.FramePadding.x + fontSize * 0.40f) + 0.5f, centerY - 0.5f);
    const ImU32 glyphColor = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    drawList->AddCircle(lensCenter, radius, glyphColor, 0, 1.5f);
    drawList->AddLine(
        ImVec2(lensCenter.x + radius * 0.70f, lensCenter.y + radius * 0.70f),
        ImVec2(lensCenter.x + radius * 1.65f, lensCenter.y + radius * 1.65f),
        glyphColor,
        1.5f
    );

    if (buffer[0] != '\0')
    {
        ImGui::SetCursorScreenPos(ImVec2(rectMax.x - glyphSlot, rectMin.y));
        if (ImGui::InvisibleButton("##clear", ImVec2(glyphSlot, rectMax.y - rectMin.y)))
        {
            buffer[0] = '\0';
            isChanged = true;
        }
        ImGui::SetItemTooltip("Clear");

        const ImU32 crossColor = ImGui::GetColorU32(ImGui::IsItemHovered() ? ImGuiCol_Text : ImGuiCol_TextDisabled);
        const ImVec2 crossCenter(ImFloor(rectMax.x - glyphSlot * 0.5f) + 0.5f, centerY + 0.5f);
        const gp::Float32 arm = ImFloor(fontSize * 0.22f);
        drawList->AddLine(
            ImVec2(crossCenter.x - arm, crossCenter.y - arm),
            ImVec2(crossCenter.x + arm, crossCenter.y + arm),
            crossColor,
            1.5f
        );
        drawList->AddLine(
            ImVec2(crossCenter.x + arm, crossCenter.y - arm),
            ImVec2(crossCenter.x - arm, crossCenter.y + arm),
            crossColor,
            1.5f
        );
    }

    ImGui::EndGroup();
    ImGui::PopID();
    return isChanged;
}

void StatusBadge(const char* const text, const ImVec4& color) noexcept
{
    gp::imgui::pushThemeFont(gp::imgui::FontRole::Heading);
    const ImVec2 textSize = ImGui::CalcTextSize(text);
    const ImVec2 padding(ImFloor(ImGui::GetFontSize() * 0.40f), 1.0f);
    const ImVec2 size(textSize.x + padding.x * 2.0f, textSize.y + padding.y * 2.0f);
    const gp::Float32 lineHeight = ImMax(ImGui::GetFrameHeight(), size.y);

    const ImVec2 position = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(size.x, lineHeight));

    const gp::Float32 top = position.y + ImFloor((lineHeight - size.y) * 0.5f);
    const ImVec2 badgeMin(position.x, top);
    const ImVec2 badgeMax(position.x + size.x, top + size.y);
    ImDrawList* const drawList = ImGui::GetWindowDrawList();
    drawList->AddRectFilled(badgeMin, badgeMax, ImGui::GetColorU32(color), ImGui::GetStyle().FrameRounding);

    // Rec. 709 luma decides between dark and light text, so any caller color stays legible.
    const gp::Float32 luma = 0.2126f * color.x + 0.7152f * color.y + 0.0722f * color.z;
    const ImVec4 textColor = luma > 0.5f ? ImVec4(0.06f, 0.06f, 0.06f, 1.0f) : ImVec4(1.0f, 1.0f, 1.0f, 1.0f);
    drawList->AddText(ImVec2(badgeMin.x + padding.x, badgeMin.y + padding.y), ImGui::GetColorU32(textColor), text);
    gp::imgui::popThemeFont();
}

}   // namespace ImGui
