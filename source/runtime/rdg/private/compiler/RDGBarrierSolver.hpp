// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "commands/CommandForward.hpp"
#include "core/RDGEnums.hpp"
#include "core/RDGTypes.hpp"
#include "CoreMinimal.hpp"
#include "memory/allocators/IAllocator.hpp"
#include "RDGBase.hpp"
#include "RDGForward.hpp"

namespace gp::rdg
{

/// @brief Mutable view over the setup-phase node tables consumed by compile Stage B.
struct RDGStageBInput
{
    /// @brief Pass nodes in declaration order (Stage A metadata already written).
    RDGPassNode* passes{ nullptr };

    /// @brief Number of entries in `passes`.
    gp::UInt32 passCount{ 0u };

    /// @brief Texture nodes; Stage B binds `physicalTexture`, `pooledHandle`, and `initialAccess` for pooled nodes.
    RDGTextureNode* textures{ nullptr };

    /// @brief Number of entries in `textures`.
    gp::UInt32 textureCount{ 0u };

    /// @brief Buffer nodes; Stage B binds `physicalBuffer`, `pooledHandle`, and `initialAccess` for pooled nodes.
    RDGBufferNode* buffers{ nullptr };

    /// @brief Number of entries in `buffers`.
    gp::UInt32 bufferCount{ 0u };

    /// @brief Acceleration structure nodes (always external).
    const RDGAccelStructNode* accelStructs{ nullptr };

    /// @brief Number of entries in `accelStructs`.
    gp::UInt32 accelStructCount{ 0u };

    /// @brief Deferred SRV/UAV nodes; Stage B creates their physical views.
    RDGViewNode* views{ nullptr };

    /// @brief Number of entries in `views`.
    gp::UInt32 viewCount{ 0u };
};

/// @brief Runs compile Stage B (single queue): physical resources, deferred views, and batched barriers.
/// @details Requires a successful Stage A (`graph.passOrder` holds the live passes). In order:
///          1. **Physical leasing:** every transient/extracted texture or buffer touched by a live pass leases a
///             descriptor-matched resource from `pool`; its pre-graph state is the pool's tracked last state, so the
///             first barrier synchronizes against the previous frame's use instead of guessing.
///          2. **Deferred views:** SRVs/UAVs whose parent is physically resolved are created through the active RHI.
///          3. **Render-pass binding:** `renderPassInfo` texture pointers of live passes are bound.
///          4. **Read coalescing:** a reverse walk merges every run of same-range reads not separated by a write into
///             one union access, so the first reader transitions once and later readers are subset no-ops.
///          5. **Barrier solve:** live passes are walked in `compiledOrder`; each edge drives its resource's
///             `SubresourceStateTracker`. A diff whose old state was last used two or more passes earlier becomes a
///             **split barrier** (`RDGSplitTransition`, one per producer/consumer pair) begun after that last user
///             and ended before the consumer; every other diff of a pass lands in one batched prologue.
///          6. **Epilogue:** external/extracted resources move to their `finalAccess`; pooled transients left in a
///             split per-subresource state are re-unified, and the pool records each pooled resource's end state.
///          Passes resolve their queue first (`resolvePassPipeline()`); a diff that changes queue is always a split
///          whose begin half runs on the old queue after its last user (fork) and whose end half runs on the new
///          queue before the consumer (join). The epilogue joins every resource back to `PipelineStage::Graphics`.
///          7. **Render-pass merging:** an adjacent raster pass with identical attachments, no clear, and no barrier
///             at the boundary continues its predecessor's hardware render pass (`isMergedWithPrevious`).
/// @note With async compute disabled every pass resolves to `PipelineStage::Graphics`. Re-running Stage B on
///       the same graph first retires the previous transitions and reuses already leased resources and views.
/// @param[in,out] input Setup-phase tables; physical bindings and pass prologues are written.
/// @param[in,out] graph Stage A tables; the epilogue fields are written.
/// @param[in,out] pool Persistent pool backing transient and extracted resources.
/// @param[in,out] cmdList Command list used to create resources on a pool miss and to create views.
/// @param[in,out] frameArena Arena backing transition infos and scratch state.
/// @param[out] outTransitionCount Receives the number of `TransitionInfo` entries emitted (prologues + epilogue).
/// @return `Success`, `ValidationFailed` for an imported resource without a known initial state, `OutOfMemory`,
///         or `ResourceCreationFailed`.
[[nodiscard]] GP_RDG_API RDGCompileStatus compileGraphStageB(
    const RDGStageBInput& input,
    RDGCompiledGraph& graph,
    RDGResourcePool& pool,
    rhi::command::CommandListBase& cmdList,
    gp::memory::IAllocator& frameArena,
    gp::UInt32& outTransitionCount
) noexcept;

/// @brief Retires every prologue/epilogue/split transition that execution never consumed and clears the pointers.
/// @details A `Transition` frees itself once both its begin and end are marked; marking both here releases one that
///          was compiled but never recorded into a command list.
/// @param[in,out] input Pass table whose `prologueTransition` pointers are retired.
/// @param[in,out] graph Compiled graph whose `epilogueTransition` is retired.
GP_RDG_API void releaseCompiledTransitions(const RDGStageBInput& input, RDGCompiledGraph& graph) noexcept;

/// @brief Drops the reference each view node holds on its physical SRV/UAV and clears the pointers.
/// @param[in,out] input View table whose physical views are released.
GP_RDG_API void releasePhysicalViews(const RDGStageBInput& input) noexcept;

}   // namespace gp::rdg
