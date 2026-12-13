// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "debug/GpuMessageProtocol.hpp"
#include "Renderer.hpp"

namespace gp::renderer
{

class GpuMessageDispatcher;

/// @brief Turns GPU overflow messages (fixed-capacity buffers that filled up) into one warning per kind.
/// @details A buffer that overflows usually overflows every frame, so the first message of each kind is logged and the
///          later ones are only counted. The counts stay readable for editor stats.
/// @note Render thread only; must outlive the dispatcher registration.
class GP_RENDERER_API GpuOverflowReporter final
{
public:
    /// @brief Registers this reporter as the handler of every overflow message id.
    /// @param[in,out] dispatcher Dispatcher to register on.
    /// @return True if every handler was registered (false if one of the ids already had a handler).
    bool registerHandlers(GpuMessageDispatcher& dispatcher) noexcept;

    /// @brief Returns how many messages of `id` arrived since construction.
    /// @param[in] id Overflow message id.
    /// @return Message count; `0` for ids the reporter does not handle.
    [[nodiscard]] gp::UInt32 getReportCount(GpuMessageId id) const noexcept;

    /// @brief Returns how many warnings were logged (at most one per kind).
    /// @return Logged warning count.
    [[nodiscard]] gp::UInt32 getLoggedCount() const noexcept;

    /// @brief Records one overflow message, logging it if it is the first of its kind.
    /// @param[in] message Overflow message.
    void report(const GpuMessage& message) noexcept;

private:
    gp::UInt32 m_reportCounts[kGpuMessageIdCount]{};
    gp::UInt32 m_loggedCount{ 0u };
};

}   // namespace gp::renderer
