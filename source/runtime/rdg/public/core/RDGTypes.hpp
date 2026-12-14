// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "commands/CommandForward.hpp"
#include "core/RDGEnums.hpp"
#include "core/RDGHandle.hpp"
#include "CoreMinimal.hpp"
#include "RDGForward.hpp"         // IWYU pragma: export
#include "sync/SyncEnums.hpp"
#include "sync/SyncForward.hpp"   // IWYU pragma: keep
#include "sync/TransitionDesc.hpp"
#include "threading/jobs/JobSystemForward.hpp"

namespace gp::rdg
{

/// @brief Sentinel `RDGViewId` denoting frame-global (non-view-scoped) blackboard entries and passes.
inline constexpr RDGViewId kGlobalViewId = 0xFFFFFFFFu;

/// @brief Sentinel pass order marking a culled or not-yet-compiled pass, or a subresource no pass has touched yet.
inline constexpr gp::UInt32 kInvalidPassOrder = 0xFFFFFFFFu;

/// @brief Sentinel event scope index of a pass recorded outside any `GP_RDG_EVENT_SCOPE`, or of a root scope's parent.
inline constexpr gp::UInt32 kInvalidEventScope = 0xFFFFFFFFu;

/// @brief Declarative edge binding one RDG pass to a resource subresource range and required GPU access state.
struct RDGResourceAccessEdge
{
    /// @brief Frame-local resource node index matching `RDGHandle::getIndex()`.
    gp::UInt32 resourceIndex{ 0u };

    /// @brief Concrete resource category addressed by `resourceIndex`.
    RDGResourceKind resourceKind{ RDGResourceKind::Texture };

    /// @brief Optional per-edge modifiers (discard, UAV overlap, indirect args, RT/DS binding).
    RDGEdgeFlags flags{ RDGEdgeFlags::None };

    /// @brief Subresource mip/array/plane range accessed by the pass (defaults to whole resource).
    rhi::sync::SubresourceRange subresource{};

    /// @brief Required RHI resource access state for this edge.
    rhi::sync::ResourceAccess access{ rhi::sync::ResourceAccess::Unknown };
};

/// @brief Execution context passed into each compiled RDG pass callback during Phase 4 (Execute).
struct RDGPassExecutionContext
{
    /// @brief Worker-local or immediate RHI command list recording GPU commands for this pass.
    rhi::command::CommandList& cmdList;

    /// @brief Read-only resolver mapping frame-local `RDG*Handle` values to physical RHI resources and views.
    const RDGResourceResolver& resources;

    /// @brief Active job-system worker slot and fiber context for intra-pass parallel fan-out or scratch allocation.
    const gp::thread::JobContext& jobContext;

    /// @brief Active view index for multi-view graphs (`0` for single-view passes).
    gp::UInt32 viewIndex{ 0u };
};

/// @brief Split barrier begun after its producer pass and ended before its consumer pass.
/// @details Emitted by compile Stage B when the consumer runs at least two passes after the last user of the old
///          state, so the GPU can resolve the transition while the passes in between execute. Every queue crossing
///          is also a split: the begin half signals on the producer's queue right after its last use (fork) and the
///          end half waits on the consumer's queue right before it (join).
struct RDGSplitTransition
{
    /// @brief Batched transition (owned by the graph until execution ends it).
    rhi::sync::Transition* transition{ nullptr };

    /// @brief Exact `accessBefore -> accessAfter` entries batched into `transition`.
    gp::ConstVectorView<rhi::sync::TransitionInfo> infos{};

    /// @brief Compiled order of the pass after which the transition begins (`kInvalidPassOrder`: before the first
    ///        pass, for a resource whose first use is on another queue than its initial one).
    gp::UInt32 beginAfterOrder{ 0u };

    /// @brief Compiled order of the pass before which the transition ends (`livePassCount`: before the epilogue).
    gp::UInt32 endBeforeOrder{ 0u };

    /// @brief Queue recording the begin half.
    rhi::sync::PipelineStage srcPipeline{ rhi::sync::PipelineStage::Graphics };

    /// @brief Queue recording the end half.
    rhi::sync::PipelineStage dstPipeline{ rhi::sync::PipelineStage::Graphics };
};

/// @brief Frame-arena tables produced by compile Stage A (dependency synthesis, culling, scheduling).
/// @details `passOrder[i]` is the declaration index of the `i`-th live pass in execution order. `dependents` is the
///          CSR dependent array: live pass `p` owns `dependents[p.csrEdgeOffset .. p.csrEdgeOffset + p.csrEdgeCount)`,
///          each entry being the declaration index of a live pass that must run after `p`.
struct RDGCompiledGraph
{
    /// @brief Live pass declaration indices in deterministic topological order (`livePassCount` entries).
    const gp::UInt32* passOrder{ nullptr };

    /// @brief CSR dependent pass indices between live passes (`edgeCount` entries).
    const gp::UInt32* dependents{ nullptr };

    /// @brief Number of passes that survived dead-pass culling.
    gp::UInt32 livePassCount{ 0u };

    /// @brief Number of deduplicated dependency edges between live passes.
    gp::UInt32 edgeCount{ 0u };

    /// @brief Number of distinct wave levels (`max(waveLevel) + 1`, or `0` for an empty graph).
    gp::UInt32 waveCount{ 0u };

    /// @brief Batched barrier run after the last pass: external/extracted final states and pooled-state
    ///        normalization (`nullptr` when nothing needs a final transition). Written by compile Stage B.
    rhi::sync::Transition* epilogueTransition{ nullptr };

    /// @brief Exact `accessBefore -> accessAfter` entries batched into `epilogueTransition`.
    gp::ConstVectorView<rhi::sync::TransitionInfo> epilogueTransitionInfos{};

    /// @brief Split barriers sorted by `endBeforeOrder` (`splitTransitionCount` entries). Written by compile Stage B.
    RDGSplitTransition* splitTransitions{ nullptr };

    /// @brief Indices into `splitTransitions` sorted by `beginAfterOrder` (`splitTransitionCount` entries).
    const gp::UInt32* splitBeginOrder{ nullptr };

    /// @brief Number of split barriers.
    gp::UInt32 splitTransitionCount{ 0u };

    /// @brief Number of raster passes merged into the render pass of their predecessor. Written by compile Stage B.
    gp::UInt32 mergedPassCount{ 0u };

    /// @brief Number of live passes scheduled on `PipelineStage::AsyncCompute`. Written by compile Stage B.
    gp::UInt32 asyncComputePassCount{ 0u };

    /// @brief Bytes the aliased transient textures would take with one allocation each. Written by compile Stage B.
    gp::UInt64 transientRequestedBytes{ 0u };

    /// @brief Bytes the aliased transient textures actually span (per-heap high-water marks). Written by Stage B.
    gp::UInt64 transientAliasedBytes{ 0u };

    /// @brief Timestamp queries `execute()` writes around each live pass: `2 * i` before and `2 * i + 1` after the
    ///        `i`-th pass in execution order (`2 * livePassCount` entries), or `nullptr` for no timing.
    rhi::sync::RenderQuery* const* passTimestampQueries{ nullptr };

    /// @brief Event scopes of the graph, indexed by `RDGPassNode::eventScope` (`eventScopeCount` entries). Bound by
    ///        `compile()`; the builder owns the storage until the next `beginGraph()`.
    const RDGEventScope* eventScopes{ nullptr };

    /// @brief Number of entries in `eventScopes`.
    gp::UInt32 eventScopeCount{ 0u };
};

/// @brief Diagnostic summary and status returned by `RDGBuilder::compile()`.
struct RDGCompileResult
{
    /// @brief Overall compilation status.
    RDGCompileStatus status{ RDGCompileStatus::EmptyGraph };

    /// @brief Total passes registered during the setup phase before culling.
    gp::UInt32 totalPassCount{ 0u };

    /// @brief Number of live passes scheduled for execution after dead-pass culling.
    gp::UInt32 livePassCount{ 0u };

    /// @brief Number of passes eliminated by dead-pass culling.
    gp::UInt32 culledPassCount{ 0u };

    /// @brief Number of topological wave levels computed for parallel batching.
    gp::UInt32 waveCount{ 0u };

    /// @brief Total number of compiled RHI transitions emitted across all live passes.
    gp::UInt32 transitionCount{ 0u };

    /// @brief Number of adjacent compatible raster passes merged into shared hardware render passes.
    gp::UInt32 mergedPassCount{ 0u };

    /// @brief Number of live passes running on the async compute queue (0 when async compute is disabled).
    gp::UInt32 asyncComputePassCount{ 0u };

    /// @brief Bytes the aliased transient textures would take unaliased (0 when `r.RDG.TransientAliasing` is off).
    gp::UInt64 transientRequestedBytes{ 0u };

    /// @brief Bytes the aliased transient textures span on their heaps; the saving is `requested - aliased`.
    gp::UInt64 transientAliasedBytes{ 0u };

    /// @brief Checks whether compilation succeeded cleanly (`Success` or `EmptyGraph`).
    /// @return True if no fatal compilation error occurred, false otherwise.
    [[nodiscard]] constexpr bool isSuccess() const noexcept
    {
        return status == RDGCompileStatus::Success || status == RDGCompileStatus::EmptyGraph;
    }
};

}   // namespace gp::rdg
