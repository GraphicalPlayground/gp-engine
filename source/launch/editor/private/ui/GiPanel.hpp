// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"   // IWYU pragma: keep

namespace gp::renderer
{

struct DeferredRendererSettings;
struct GiSceneStats;

}   // namespace gp::renderer

namespace gp::editor
{

/// @brief Draws the "Global Illumination" collapsible section inside the editor Scene panel.
/// @details Exposes live controls for `r.Gi.Method` (`None`, `SSGI`, `Dynamic`, `PathTraced`), hardware inline
///          ray-tracing fallback, diffuse/reflection intensity and roughness cutoff, stochastic many-lights toggle and
///          blend weight, and live `GiSceneExtension` telemetry.
/// @note Main thread only. Kept in its own translation unit (`GiPanel.cpp`) to keep `EditorUI.cpp` modular.
/// @param[in,out] rendererSettings Mutable deferred renderer settings (no-op when `nullptr`).
/// @param[in] giStats Latest GI scene extension telemetry snapshot (optional, may be `nullptr`).
void drawGiSection(
    gp::renderer::DeferredRendererSettings* rendererSettings, const gp::renderer::GiSceneStats* giStats
) noexcept;

}   // namespace gp::editor
