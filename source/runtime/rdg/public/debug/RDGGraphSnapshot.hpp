// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "containers/strings/Name.hpp"
#include "core/RDGEnums.hpp"
#include "core/RDGTypes.hpp"
#include "CoreMinimal.hpp"
#include "sync/SyncEnums.hpp"

namespace gp::rdg
{

/// @brief One resource access of a snapshot pass.
struct RDGSnapshotAccess
{
    /// @brief Resource name (interned, so it outlives the frame the graph was built in).
    gp::Name resourceName{};

    /// @brief Frame-local declaration index; with `resourceKind`, identifies the resource within one snapshot.
    gp::UInt32 resourceIndex{ 0u };

    /// @brief Resource category.
    RDGResourceKind resourceKind{ RDGResourceKind::Texture };

    /// @brief Ownership class (transient, imported or extracted).
    RDGResourceLifetime lifetime{ RDGResourceLifetime::Transient };

    /// @brief GPU state the pass needs the resource in.
    rhi::sync::ResourceAccess access{ rhi::sync::ResourceAccess::Unknown };

    /// @brief True for a write edge, false for a read edge.
    bool isWrite{ false };
};

/// @brief One pass of a snapshot.
struct RDGSnapshotPass
{
    /// @brief Pass name.
    gp::Name name{};

    /// @brief Declared pass kind and options.
    RDGPassFlags flags{ RDGPassFlags::None };

    /// @brief Position in execution order, or `kInvalidPassOrder` when the pass was culled.
    gp::UInt32 compiledOrder{ kInvalidPassOrder };

    /// @brief Dependency wave (passes of one wave have no dependency on each other).
    gp::UInt32 waveLevel{ 0u };

    /// @brief Subresource transitions batched into the barrier run just before the pass.
    gp::UInt32 barrierCount{ 0u };

    /// @brief First entry of this pass in `RDGGraphSnapshot::accesses`.
    gp::UInt32 accessOffset{ 0u };

    /// @brief Number of entries of this pass in `RDGGraphSnapshot::accesses` (reads first, then writes).
    gp::UInt32 accessCount{ 0u };

    /// @brief GPU time of the pass's commands in milliseconds, from the latest frame the GPU finished (a few frames
    ///        behind the snapshot, matched by pass name), or a negative value when no timing is available.
    gp::Float32 gpuMilliseconds{ -1.0f };

    /// @brief GPU start offset in milliseconds relative to the earliest pass start in the resolved frame, or negative
    ///        when no timing is available.
    gp::Float32 gpuBeginMilliseconds{ -1.0f };

    /// @brief GPU end offset in milliseconds relative to the earliest pass start in the resolved frame, or negative
    ///        when no timing is available.
    gp::Float32 gpuEndMilliseconds{ -1.0f };

    /// @brief True when the pass ran on the async compute queue.
    bool isAsyncCompute{ false };

    /// @brief True when the pass continued the previous pass's hardware render pass.
    bool isMergedWithPrevious{ false };

    /// @brief Returns whether the pass survived dead-pass culling.
    /// @return True if the pass executed.
    [[nodiscard]] bool isLive() const noexcept
    {
        return compiledOrder != kInvalidPassOrder;
    }
};

/// @brief Copy of a compiled render graph that outlives the frame, for editor and debug views.
/// @details The live graph lives in a frame arena and is gone after `RDGBuilder::endGraph()`; this copy keeps the
///          passes (live ones in execution order, then culled ones in declaration order) and their accesses. Names
///          are interned `gp::Name`s and the vectors keep their capacity, so a steady-state capture never allocates.
struct RDGGraphSnapshot
{
    /// @brief Frame the graph was captured from.
    gp::UInt64 frameIndex{ 0ULL };

    /// @brief Number of live passes (the first `livePassCount` entries of `passes`).
    gp::UInt32 livePassCount{ 0u };

    /// @brief Number of dependency waves.
    gp::UInt32 waveCount{ 0u };

    /// @brief Wall-clock GPU span from earliest pass begin to latest pass end in milliseconds, or negative when
    ///        timestamps are unavailable.
    gp::Float32 gpuFrameSpanMilliseconds{ -1.0f };

    /// @brief Passes: live in execution order, then culled.
    gp::Vector<RDGSnapshotPass> passes{};

    /// @brief Resource accesses of every pass, sliced by `RDGSnapshotPass::accessOffset / accessCount`.
    gp::Vector<RDGSnapshotAccess> accesses{};
};

}   // namespace gp::rdg
