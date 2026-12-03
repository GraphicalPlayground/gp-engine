// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"   // IWYU pragma: keep
#include "imgui.h"
#include <gtest/gtest.h>

namespace gp::imgui::tests
{

/// @brief Headless fixture driving real ImGui frames, so widgets can be clicked and dragged without a window or GPU.
/// @details Each `runFrame()` lays the widget out at a fixed position in a borderless window, then records the
///          widget's bounding rectangle (every engine widget is a single group) for the next simulated input.
///          Trickle input is disabled so a press and a move queued between two frames both land in the next one.
class ImGuiWidgetTest : public ::testing::Test
{
protected:
    /// @brief Width given to the widget under test.
    static constexpr gp::Float32 kWidgetWidth = 300.0f;

    virtual void SetUp() override
    {
        m_context = ImGui::CreateContext();
        ImGui::SetCurrentContext(m_context);

        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.DisplaySize = ImVec2(800.0f, 600.0f);
        io.DeltaTime = 1.0f / 60.0f;
        io.ConfigInputTrickleEventQueue = false;
        // No renderer: claim the modern texture protocol so NewFrame() does not require a built atlas.
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    }

    virtual void TearDown() override
    {
        ImGui::DestroyContext(m_context);
        m_context = nullptr;
    }

    /// @brief Runs one full frame around @p draw.
    /// @tparam InDraw Callable `bool()` drawing exactly one widget.
    /// @param[in] draw Widget submission.
    /// @return What @p draw returned.
    template <typename InDraw>
    bool runFrame(const InDraw& draw)
    {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(400.0f, 300.0f));
        ImGui::Begin("WidgetTest", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
        ImGui::SetNextItemWidth(kWidgetWidth);
        const bool result = draw();
        m_widgetMin = ImGui::GetItemRectMin();
        m_widgetMax = ImGui::GetItemRectMax();
        ImGui::End();
        ImGui::EndFrame();
        return result;
    }

    /// @brief Clicks at @p position: move, press, release, one frame each.
    /// @tparam InDraw Callable `bool()` drawing exactly one widget.
    /// @param[in] position Screen position.
    /// @param[in] draw Widget submission.
    /// @return True if any frame reported a change.
    template <typename InDraw>
    bool click(const ImVec2& position, const InDraw& draw)
    {
        ImGuiIO& io = ImGui::GetIO();
        io.AddMousePosEvent(position.x, position.y);
        bool isChanged = runFrame(draw);
        io.AddMouseButtonEvent(0, true);
        isChanged |= runFrame(draw);
        io.AddMouseButtonEvent(0, false);
        isChanged |= runFrame(draw);
        return isChanged;
    }

    /// @brief Returns the vertical center of the widget's first row.
    /// @return Y coordinate in screen space.
    [[nodiscard]] gp::Float32 rowCenterY() const noexcept
    {
        return m_widgetMin.y + ImGui::GetFrameHeight() * 0.5f;
    }

    /// @brief Returns the center of the reset slot (the square gutter at the widget's right edge).
    /// @return Screen position.
    [[nodiscard]] ImVec2 resetSlotCenter() const noexcept
    {
        return ImVec2(m_widgetMax.x - ImGui::GetFrameHeight() * 0.5f, rowCenterY());
    }

protected:
    ImGuiContext* m_context{ nullptr };
    ImVec2 m_widgetMin{};
    ImVec2 m_widgetMax{};
};

}   // namespace gp::imgui::tests
