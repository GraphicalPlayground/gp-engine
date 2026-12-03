// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"   // IWYU pragma: keep
#include "logging/LogMacros.hpp"

namespace gp::editor
{

/// @brief General editor lifecycle and rendering diagnostics.
GP_DEFINE_LOG_CATEGORY_INLINE(LogEditor, gp::log::LogLevel::Info, gp::log::LogLevel::Trace);

/// @brief Display enumeration diagnostics.
GP_DEFINE_LOG_CATEGORY_INLINE(LogDisplay, gp::log::LogLevel::Info, gp::log::LogLevel::Trace);

/// @brief Keyboard, mouse and gamepad polling diagnostics (gated by `editor.LogInput`).
GP_DEFINE_LOG_CATEGORY_INLINE(LogInput, gp::log::LogLevel::Info, gp::log::LogLevel::Trace);

/// @brief Native message box and file dialog results.
GP_DEFINE_LOG_CATEGORY_INLINE(LogDialog, gp::log::LogLevel::Info, gp::log::LogLevel::Trace);

/// @brief Clipboard round-trip diagnostics.
GP_DEFINE_LOG_CATEGORY_INLINE(LogClipboard, gp::log::LogLevel::Info, gp::log::LogLevel::Trace);

}   // namespace gp::editor
