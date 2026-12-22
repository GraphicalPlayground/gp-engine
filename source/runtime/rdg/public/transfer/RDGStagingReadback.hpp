// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/strings/Name.hpp"
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "core/RDGHandle.hpp"
#include "CoreMinimal.hpp"
#include "memory/pointers/RefCountedPtr.hpp"   // IWYU pragma: keep
#include "RDGBase.hpp"
#include "RDGForward.hpp"
#include "resources/StagingBuffer.hpp"   // IWYU pragma: keep
#include "sync/GPUFence.hpp"             // IWYU pragma: keep

namespace gp::rdg
{

/// @brief One GPU to CPU copy: a host-readable staging buffer and the fence telling when its content is ready.
/// @details The graph copies into the staging buffer and signals the fence behind the copy. Reading maps the staging
///          buffer directly, unlike a `ReadOnly` buffer lock, which copies on demand and drains the whole GPU.
/// @note Render thread only. Hold one per frame in flight, or `read()` waits for the frame still being processed.
class GP_RDG_API RDGStagingReadback final
{
public:
    /// @brief Creates the staging buffer and its fence.
    /// @param[in] name Diagnostic name of the fence and the copy pass.
    /// @return True on success; false when no RHI is active or creation failed.
    bool initialize(gp::Name name) noexcept;

    /// @brief Releases the staging buffer and the fence (deferred until the GPU is done with them).
    void release() noexcept;

    /// @brief Checks whether `initialize()` succeeded and `release()` has not run since.
    /// @return True when copies can be enqueued.
    [[nodiscard]] bool isValid() const noexcept;

    /// @brief Adds a pass copying `numBytes` of `source` into the staging buffer, replacing its previous content.
    /// @param[in,out] builder Graph builder with an active graph.
    /// @param[in] source Buffer holding the data to read back.
    /// @param[in] sourceOffset Byte offset of the data in `source`.
    /// @param[in] numBytes Bytes to copy.
    /// @return Handle of the copy pass, or invalid if the readback is released or the range is out of bounds.
    RDGPassHandle
        enqueue(RDGBuilder& builder, RDGBufferHandle source, gp::UInt64 sourceOffset, gp::UInt32 numBytes) noexcept;

    /// @brief Copies the staging content into `outBytes`, waiting for the GPU only if the copy has not finished.
    /// @param[out] outBytes Destination; at most the enqueued byte count.
    /// @return True if the bytes were read; false if the enqueued pass never executed or mapping failed.
    [[nodiscard]] bool read(gp::VectorView<gp::UInt8> outBytes) noexcept;

private:
    rhi::resource::StagingBufferRef m_stagingBuffer{};
    rhi::sync::GPUFenceRef m_fence{};
    gp::Name m_name{};
};

}   // namespace gp::rdg
