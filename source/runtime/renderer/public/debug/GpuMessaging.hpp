// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "core/RDGHandle.hpp"
#include "CoreMinimal.hpp"
#include "debug/GpuMessageDispatcher.hpp"
#include "debug/GpuMessageProtocol.hpp"
#include "RDGForward.hpp"
#include "Renderer.hpp"
#include "transfer/RDGReadbackRing.hpp"

namespace gp::renderer
{

/// @brief Carries GPU messages to CPU handlers: one message buffer per frame, read back a few frames later.
/// @details Per frame: `beginFrame()` creates and zeroes the buffer that shaders send into (`GpuMessaging.hlsli`),
///          `endFrame()` queues its copy into a CPU-readable ring slot, and `processCompletedFrames()` hands every
///          retired frame's messages to the dispatcher. Messages arrive `RDGReadbackBufferRing::kReadLatencyFrames`
///          frames after they were sent; the GPU never waits for the CPU.
/// @note Render thread only.
class GP_RENDERER_API GpuMessaging final
{
public:
    /// @brief Creates this frame's message buffer and adds the pass zeroing it.
    /// @param[in,out] builder Graph builder with an active graph.
    /// @return Buffer for shaders to bind as `RWStructuredBuffer<uint>` (`kGpuMessageBufferWords` words).
    [[nodiscard]] gp::rdg::RDGBufferHandle beginFrame(gp::rdg::RDGBuilder& builder) noexcept;

    /// @brief Queues the readback of this frame's message buffer, after every pass that sends into it.
    /// @details Creates the readback ring on first use.
    /// @param[in,out] builder Graph builder with an active graph.
    /// @param[in] messages Buffer returned by `beginFrame()` in the same graph.
    /// @return True if the readback was queued; false if the ring could not be created or the buffer is invalid.
    bool endFrame(gp::rdg::RDGBuilder& builder, gp::rdg::RDGBufferHandle messages) noexcept;

    /// @brief Dispatches the messages of every frame the GPU has finished since the last call.
    /// @param[in] currentFrameIndex Frame being recorded (same counter as `RDGBuilder::beginGraph()`).
    /// @return Counts summed over every frame read.
    GpuMessageDispatchStats processCompletedFrames(gp::UInt64 currentFrameIndex) noexcept;

    /// @brief Returns the dispatcher, to register handlers on.
    /// @return Dispatcher owned by this object.
    [[nodiscard]] GpuMessageDispatcher& getDispatcher() noexcept;

    /// @brief Releases the readback ring and forgets the frames in flight; handlers stay registered.
    void release() noexcept;

private:
    gp::rdg::RDGReadbackBufferRing m_readback{};
    GpuMessageDispatcher m_dispatcher{};
    gp::UInt32 m_words[kGpuMessageBufferWords]{};
};

}   // namespace gp::renderer
