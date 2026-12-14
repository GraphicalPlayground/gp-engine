// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/views/StringView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "RDGForward.hpp"                    // IWYU pragma: export
#include "templates/Enums.hpp"

namespace gp::rdg
{

/// @brief Execution domain and scheduling behavior flags for an RDG pass.
enum class RDGPassFlags : gp::UInt32
{
    /// @brief Default empty pass flag set.
    None = 0u,

    /// @brief Opens a hardware render pass (`RenderPassInfo`) around pass execution.
    Raster = 1u << 0u,

    /// @brief Executes compute dispatches on the primary Graphics queue.
    Compute = 1u << 1u,

    /// @brief Eligible for concurrent execution on `PipelineStage::AsyncCompute` when supported and enabled.
    AsyncCompute = 1u << 2u,

    /// @brief Pure copy, upload, clear, or resolve pass requiring no graphics or compute pipeline state.
    Copy = 1u << 3u,

    /// @brief Acceleration structure build/refit or ray dispatch workload.
    RayTracing = 1u << 4u,

    /// @brief Side-effect pass preserved from dead-pass culling regardless of downstream consumers.
    NeverCull = 1u << 5u,

    /// @brief Raster pass that manages `beginRenderPass` / `endRenderPass` manually inside its execute callback.
    SkipRenderPass = 1u << 6u,

    /// @brief Eligible for parallel command-list recording on worker threads.
    ParallelRecord = 1u << 7u,

    /// @brief Writes to a CPU-visible readback staging resource (implicitly treated as a culling root).
    Readback = 1u << 8u
};

/// @brief Ownership lifetime classification of an RDG virtual resource node.
enum class RDGResourceLifetime : gp::UInt8
{
    /// @brief Created and consumed within one frame; eligible for pooling and transient memory aliasing.
    Transient = 0u,

    /// @brief Imported from external storage (swapchain backbuffer, history target, asset buffer).
    External = 1u,

    /// @brief Transient resource promoted to a persistent pooled handle at the end of the frame.
    Extracted = 2u
};

/// @brief Discriminator identifying the concrete GPU resource category referenced by an `RDGResourceAccessEdge`.
enum class RDGResourceKind : gp::UInt16
{
    /// @brief Texture resource addressed by an `RDGTextureHandle`.
    Texture = 0u,

    /// @brief Buffer resource addressed by an `RDGBufferHandle`.
    Buffer = 1u,

    /// @brief Ray-tracing acceleration structure addressed by an `RDGAccelStructHandle`.
    AccelStruct = 2u
};

/// @brief Per-edge barrier and scheduling modifiers attached to an `RDGResourceAccessEdge`.
enum class RDGEdgeFlags : gp::UInt16
{
    /// @brief Default edge with standard hazard tracking and barrier emission.
    None = 0u,

    /// @brief Previous subresource contents may be discarded before this pass writes to it.
    DiscardBefore = 1u << 0u,

    /// @brief Permits overlapping unordered UAV writes without an intervening UAV barrier.
    NoUAVBarrier = 1u << 1u,

    /// @brief Edge represents an indirect draw or dispatch argument buffer consumption.
    IndirectArgs = 1u << 2u,

    /// @brief Edge binds the texture as a color render target attachment in `RenderPassInfo`.
    RenderTarget = 1u << 3u,

    /// @brief Edge binds the texture as the depth-stencil attachment in `RenderPassInfo`.
    DepthStencil = 1u << 4u,

    /// @brief The transition must land on exactly the requested access, even when a wider read state already covers it.
    /// @details Inside a graph a read that is a subset of the current read state needs no barrier. The graph epilogue
    ///          sets this flag because the next graph imports the resource at its declared final access and expects
    ///          that exact state.
    ExactState = 1u << 5u
};

/// @brief Result code produced by `RDGBuilder::compile()`.
enum class RDGCompileStatus : gp::UInt8
{
    /// @brief Graph compiled, culled, scheduled, and solved all barriers cleanly.
    Success = 0u,

    /// @brief Graph contained zero live passes after culling (no GPU work to submit).
    EmptyGraph = 1u,

    /// @brief Pass dependency edges formed a cycle; compilation aborted.
    CycleDetected = 2u,

    /// @brief A pass referenced an invalid or stale-epoch RDG handle.
    InvalidHandle = 3u,

    /// @brief Frame arena exhausted memory while allocating compiled graph tables.
    OutOfMemory = 4u,

    /// @brief Graph validation failed due to conflicting or malformed pass declarations.
    ValidationFailed = 5u,

    /// @brief The RHI failed to create a pooled physical resource, a deferred view, or a transition.
    ResourceCreationFailed = 6u
};

/// @brief Converts an `RDGResourceLifetime` enumerator into a diagnostic `gp::StringView`.
/// @param[in] lifetime Resource lifetime enumerator.
/// @return Static ASCII `StringView` naming `lifetime`.
[[nodiscard]] constexpr gp::StringView toStringView(const RDGResourceLifetime lifetime) noexcept
{
    switch (lifetime)
    {
    case RDGResourceLifetime::Transient:
        return "Transient";
    case RDGResourceLifetime::External:
        return "External";
    case RDGResourceLifetime::Extracted:
        return "Extracted";
    default:
        break;
    }
    return "Unknown";
}

/// @brief Converts an `RDGResourceKind` enumerator into a diagnostic `gp::StringView`.
/// @param[in] kind Resource kind enumerator.
/// @return Static ASCII `StringView` naming `kind`.
[[nodiscard]] constexpr gp::StringView toStringView(const RDGResourceKind kind) noexcept
{
    switch (kind)
    {
    case RDGResourceKind::Texture:
        return "Texture";
    case RDGResourceKind::Buffer:
        return "Buffer";
    case RDGResourceKind::AccelStruct:
        return "AccelStruct";
    default:
        break;
    }
    return "Unknown";
}

/// @brief Converts an `RDGCompileStatus` enumerator into a diagnostic `gp::StringView`.
/// @param[in] status Compile status enumerator.
/// @return Static ASCII `StringView` naming `status`.
[[nodiscard]] constexpr gp::StringView toStringView(const RDGCompileStatus status) noexcept
{
    switch (status)
    {
    case RDGCompileStatus::Success:
        return "Success";
    case RDGCompileStatus::EmptyGraph:
        return "EmptyGraph";
    case RDGCompileStatus::CycleDetected:
        return "CycleDetected";
    case RDGCompileStatus::InvalidHandle:
        return "InvalidHandle";
    case RDGCompileStatus::OutOfMemory:
        return "OutOfMemory";
    case RDGCompileStatus::ValidationFailed:
        return "ValidationFailed";
    case RDGCompileStatus::ResourceCreationFailed:
        return "ResourceCreationFailed";
    default:
        break;
    }
    return "Unknown";
}

}   // namespace gp::rdg

GP_ENABLE_ENUM_BITWISE_OPERATIONS(gp::rdg::RDGPassFlags);
GP_ENABLE_ENUM_BITWISE_OPERATIONS(gp::rdg::RDGEdgeFlags);
