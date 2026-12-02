// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "commands/CommandForward.hpp"
#include "CoreMinimal.hpp"
#include "RDGEnums.hpp"
#include "RDGForward.hpp"   // IWYU pragma: export
#include "RDGHandle.hpp"
#include "sync/SyncEnums.hpp"
#include "sync/TransitionDesc.hpp"
#include "threading/jobs/JobSystemForward.hpp"

namespace gp::rdg
{

/// @brief Sentinel `RDGViewId` denoting frame-global (non-view-scoped) blackboard entries and passes.
inline constexpr RDGViewId kGlobalViewId = 0xFFFFFFFFu;

/// @brief Sentinel pass order marking a culled or not-yet-compiled pass, or a subresource no pass has touched yet.
inline constexpr gp::UInt32 kInvalidPassOrder = 0xFFFFFFFFu;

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

    /// @brief Checks whether compilation succeeded cleanly (`Success` or `EmptyGraph`).
    /// @return True if no fatal compilation error occurred, false otherwise.
    [[nodiscard]] constexpr bool isSuccess() const noexcept
    {
        return status == RDGCompileStatus::Success || status == RDGCompileStatus::EmptyGraph;
    }
};

}   // namespace gp::rdg
