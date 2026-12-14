// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"   // IWYU pragma: keep
#include "debug/virtualgeometry/VirtualGeometryInspect.hpp"
#include "scene/RenderView.hpp"

namespace gp::editor
{

/// @brief Editor "Virtual Geometry" visualization & inspection panel (P3.9).
/// @details Displays the GPU-picked pixel's cluster, triangle, DAG group, streaming page, physical pool slot, instance,
///          raster bin, shading bin, and LOD level, provides quick buttons for Virtual Geometry visualization modes
///          (including Raster Bin and Shading Bin views), and plots the full-frame hierarchy/LOD-depth histogram.
/// @note Main thread only. Kept in its own TU (not appended to `EditorUI.cpp`).
class VirtualGeometryPanel
{
public:
    /// @brief Draws the Virtual Geometry inspection window.
    /// @param[in] inspectData Latest GPU readback payload (picked pixel + LOD histogram).
    /// @param[in,out] isOpen Window visibility; cleared by the window's close button.
    /// @param[in,out] ioVisualization Active viewport buffer visualization mode.
    /// @param[in,out] ioEnableShaderPrint Optional toggle for the ShaderPrint crosshair/HUD overlay.
    /// @return True if the panel's contents were visible this frame (open and not a hidden tab).
    bool draw(
        const gp::renderer::VirtualGeometryInspectData& inspectData,
        bool& isOpen,
        gp::renderer::BufferVisualization& ioVisualization,
        bool* ioEnableShaderPrint = nullptr
    ) noexcept;

    /// @brief Returns true when the picker follows the hovered viewport pixel automatically.
    /// @return True in live hover-pick mode; false when locked to the last clicked pixel.
    [[nodiscard]] bool isFollowCursorEnabled() const noexcept
    {
        return m_followCursor;
    }

private:
    /// @brief When true, hovering the viewport updates the pick coordinate live; otherwise only clicks update it.
    bool m_followCursor{ true };
};

}   // namespace gp::editor
