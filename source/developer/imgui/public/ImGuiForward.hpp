// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"   // IWYU pragma: keep

// Dear ImGui opaque types. `ImGuiKey` has a fixed underlying type in `imgui.h` (`enum ImGuiKey : int`), so it can be
// forward-declared here without pulling the full 4000-line ImGui header into every engine translation unit.
struct ImGuiContext;
struct ImDrawData;
struct ImTextureData;
struct ImGuiStyle;
struct ImVec2;
struct ImVec4;
struct ImFont;
struct ImFontAtlas;
enum ImGuiKey : int;
typedef int ImGuiSliderFlags;      // Identical redeclaration of the `imgui.h` typedef (legal C++).
typedef int ImGuiColorEditFlags;   // Same.
typedef unsigned int ImGuiID;      // Same.

namespace gp::imgui
{

struct ImGuiRendererDesc;
struct ImGuiPlatformDesc;
struct ImGuiLayerDesc;
struct ImGuiRendererStats;

class ImGuiRHIRenderer;
class ImGuiHALPlatform;
class ImGuiLayer;

}   // namespace gp::imgui
