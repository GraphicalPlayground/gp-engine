// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"      // IWYU pragma: keep
#include "containers/strings/Name.hpp"
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "core/RDGEnums.hpp"
#include "core/RDGTypes.hpp"
#include "CoreMinimal.hpp"
#include "debug/RDGEventScope.hpp"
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

    /// @brief Position among all passes in the order they were added (`RDGPassHandle::getIndex()`).
    gp::UInt32 declarationIndex{ 0u };

    /// @brief Innermost event scope (`RDGGraphSnapshot::scopes` index), or `kInvalidEventScope`.
    gp::UInt32 eventScope{ kInvalidEventScope };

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

/// @brief One event scope of a snapshot, with the GPU time of its passes.
struct RDGSnapshotScope
{
    /// @brief Name, path, parent and depth, as recorded by the builder.
    RDGEventScope scope{};

    /// @brief GPU span of the scope in milliseconds (first begin to last end of its passes, nested scopes included),
    ///        or negative when none of its passes has a timing.
    /// @note A span, not a sum: work outside the scope that overlaps it (async compute) is included.
    gp::Float32 gpuMilliseconds{ -1.0f };

    /// @brief Start offset in milliseconds on the same clock as `RDGSnapshotPass::gpuBeginMilliseconds`, or negative.
    gp::Float32 gpuBeginMilliseconds{ -1.0f };

    /// @brief End offset in milliseconds on the same clock as `RDGSnapshotPass::gpuEndMilliseconds`, or negative.
    gp::Float32 gpuEndMilliseconds{ -1.0f };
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

    /// @brief Event scopes in the order they were opened, indexed by `RDGSnapshotPass::eventScope`.
    gp::Vector<RDGSnapshotScope> scopes{};
};

/// @brief GPU duration and timeline span of one pass of a finished frame.
struct RDGPassTiming
{
    gp::Name name{};
    gp::Float32 milliseconds{ 0.0f };
    gp::Float32 beginMilliseconds{ -1.0f };
    gp::Float32 endMilliseconds{ -1.0f };
};

/// @brief Copies an earlier frame's pass timings onto the live passes of the same name.
/// @details The `n`-th live pass called `name` takes the `n`-th timing called `name`: names repeat within a graph (blur
///          iterations, copies), and the graph may have changed since the timed frame. Passes without a timing keep
///          their current values.
/// @param[in,out] snapshot Snapshot whose live pass timings are written.
/// @param[in] timings Timings in execution order.
GP_RDG_API void
    applySnapshotPassTimings(RDGGraphSnapshot& snapshot, gp::ConstVectorView<RDGPassTiming> timings) noexcept;

/// @brief Recomputes every scope's GPU span from the timings of its passes.
/// @details A pass's span widens its scope and every ancestor scope; a scope with no timed pass is set to negative.
///          Run after pass timings change.
/// @param[in,out] snapshot Snapshot whose `scopes` timings are rewritten.
GP_RDG_API void resolveSnapshotScopeTimings(RDGGraphSnapshot& snapshot) noexcept;

/// @brief Returns which version of a texture a pass writes.
/// @details Version `k` is the texture's contents after the `k`-th pass (in the order passes were added, culled passes
///          included) that writes it, matching what the visualize-texture tool captures for `name@k`.
/// @param[in] snapshot Snapshot to search.
/// @param[in] passIndex Index of the writing pass in `snapshot.passes`.
/// @param[in] textureIndex Texture declaration index (`RDGSnapshotAccess::resourceIndex`).
/// @return Version `>= 1`, or `0` when the pass does not write that texture or `passIndex` is out of range.
[[nodiscard]] GP_RDG_API gp::UInt32 findSnapshotTextureVersion(
    const RDGGraphSnapshot& snapshot, gp::UInt32 passIndex, gp::UInt32 textureIndex
) noexcept;

}   // namespace gp::rdg
