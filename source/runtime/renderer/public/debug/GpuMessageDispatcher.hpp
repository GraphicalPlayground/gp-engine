// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "debug/GpuMessageProtocol.hpp"
#include "Renderer.hpp"

namespace gp::renderer
{

/// @brief Callback receiving one GPU message.
/// @param[in] message Message as the GPU wrote it.
/// @param[in] userData Pointer given to `GpuMessageDispatcher::registerHandler()`.
using GpuMessageHandlerFn = void (*)(const GpuMessage& message, void* userData) noexcept;

/// @brief What one `GpuMessageDispatcher::dispatch()` did with a frame's messages.
struct GpuMessageDispatchStats
{
    /// @brief Messages handed to a handler.
    gp::UInt32 delivered{ 0u };

    /// @brief Messages whose id has no handler (or is unknown).
    gp::UInt32 unhandled{ 0u };

    /// @brief Messages the GPU sent past the buffer capacity, lost before readback.
    gp::UInt32 dropped{ 0u };
};

/// @brief Decodes a frame's GPU message buffer and calls the handler registered for each message id.
/// @details Pure CPU: it never touches the GPU, so the decoding is testable from hand-built words. One handler per id,
///          held in a fixed table indexed by id; messages are delivered in the order the GPU stored them.
/// @note Render thread only.
class GP_RENDERER_API GpuMessageDispatcher final
{
public:
    /// @brief Registers the handler of `id`.
    /// @param[in] id Message id; must be below `GpuMessageId::Count`.
    /// @param[in] handler Callback; must not be null.
    /// @param[in] userData Pointer handed back to `handler`.
    /// @return True if registered; false if `id` is out of range, `handler` is null or `id` already has a handler.
    bool registerHandler(GpuMessageId id, GpuMessageHandlerFn handler, void* userData) noexcept;

    /// @brief Removes the handler of `id`, if any.
    /// @param[in] id Message id.
    void unregisterHandler(GpuMessageId id) noexcept;

    /// @brief Returns whether `id` has a handler.
    /// @param[in] id Message id.
    /// @return True when a handler is registered.
    [[nodiscard]] bool hasHandler(GpuMessageId id) const noexcept;

    /// @brief Delivers every message stored in `words` to its handler.
    /// @param[in] words A frame's buffer (`kGpuMessageBufferWords` words, or fewer: only whole messages present are
    ///            read).
    /// @return Delivered, unhandled and dropped counts; all zero when `words` is shorter than the header.
    GpuMessageDispatchStats dispatch(gp::ConstVectorView<gp::UInt32> words) const noexcept;

private:
    /// @brief One handler slot.
    struct Handler
    {
        GpuMessageHandlerFn function{ nullptr };
        void* userData{ nullptr };
    };

    Handler m_handlers[kGpuMessageIdCount]{};
};

}   // namespace gp::renderer
