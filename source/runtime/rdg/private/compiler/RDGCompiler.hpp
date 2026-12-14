// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "compiler/SubresourceStateTracker.hpp"
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "core/RDGEnums.hpp"
#include "core/RDGTypes.hpp"
#include "CoreMinimal.hpp"
#include "memory/allocators/IAllocator.hpp"
#include "memory/MemoryBase.hpp"
#include "RDGBase.hpp"
#include "RDGForward.hpp"

namespace gp::rdg
{

/// @brief Ordering constraint between two passes, addressed by declaration index.
struct RDGDependencyEdge
{
    /// @brief Pass that must execute first.
    gp::UInt32 producerPass{ 0u };

    /// @brief Pass that must execute after `producerPass`.
    gp::UInt32 consumerPass{ 0u };

    /// @brief True for RAW/WAW edges (the consumer observes the producer's output, so a live consumer keeps the
    ///        producer alive); false for WAR edges and discarding writes, which only constrain ordering.
    bool isDataEdge{ false };
};

/// @brief Read-only view over the setup-phase node tables consumed by compile Stage A.
struct RDGCompileInput
{
    /// @brief Pass nodes in declaration order; Stage A writes their compiled metadata.
    RDGPassNode* passes{ nullptr };

    /// @brief Number of entries in `passes`.
    gp::UInt32 passCount{ 0u };

    /// @brief Texture nodes addressed by texture edges.
    const RDGTextureNode* textures{ nullptr };

    /// @brief Number of entries in `textures`.
    gp::UInt32 textureCount{ 0u };

    /// @brief Buffer nodes addressed by buffer edges.
    const RDGBufferNode* buffers{ nullptr };

    /// @brief Number of entries in `buffers`.
    gp::UInt32 bufferCount{ 0u };

    /// @brief Number of acceleration structure nodes (always external, so only the count matters here).
    gp::UInt32 accelStructCount{ 0u };
};

/// @brief Allocates an uninitialized array of `count` trivially destructible elements from `arena`.
/// @param[in,out] arena Frame arena.
/// @param[in] count Element count (zero yields `nullptr` and succeeds).
/// @param[out] outData Receives the array.
/// @return False only when a non-empty allocation fails.
template <typename InElementType>
[[nodiscard]] inline bool
    allocateArray(gp::memory::IAllocator& arena, const gp::UInt32 count, InElementType*& outData) noexcept
{
    outData = nullptr;
    if (count == 0u)
    {
        return true;
    }

    const gp::UInt32 alignment = static_cast<gp::UInt32>(
        alignof(InElementType) > gp::memory::kMinimumAlignment ? alignof(InElementType) : gp::memory::kMinimumAlignment
    );
    outData =
        static_cast<InElementType*>(arena.allocate(static_cast<gp::USize>(count) * sizeof(InElementType), alignment));
    return outData != nullptr;
}

/// @brief Computes the subresource grid of a texture node (cube faces fold into array slices).
/// @param[in] node Texture node.
/// @return Mip x slice x plane layout (two planes for depth-stencil formats).
[[nodiscard]] SubresourceLayout getTextureLayout(const RDGTextureNode& node) noexcept;

/// @brief Runs compile Stage A end to end: validation, dependency synthesis, culling, and scheduling.
/// @details Rejects graphs holding passes flagged `hasValidationError`, seeds each pass's `refCount` with its culling
///          root bias, then chains `synthesizeDependencyEdges()` and `scheduleGraph()`.
/// @note Every table is carved from `frameArena`; nothing is freed individually.
/// @param[in,out] input Setup-phase tables; pass compiled metadata is overwritten.
/// @param[in,out] frameArena Arena backing every compiled table.
/// @param[out] outGraph Receives the compiled tables (reset on failure).
/// @return `Success`, `EmptyGraph` when nothing survives culling, or the first error encountered.
[[nodiscard]] GP_RDG_API RDGCompileStatus compileGraphStageA(
    const RDGCompileInput& input, gp::memory::IAllocator& frameArena, RDGCompiledGraph& outGraph
) noexcept;

/// @brief Synthesizes deduplicated pass dependency edges from per-subresource access history.
/// @details Walks passes in declaration order while tracking, for every subresource, its last writer and the readers
///          since that write:
///          - **RAW:** `lastWriter -> reader` (data edge).
///          - **WAW:** `lastWriter -> writer` (data edge, unless the write carries `RDGEdgeFlags::DiscardBefore`).
///          - **WAR:** `every reader since lastWriter -> writer` (ordering edge), then the reader set is cleared.
///          Parallel edges produced by different resources or subresources between the same pass pair collapse into
///          one edge whose `isDataEdge` is the OR of the merged edges.
/// @param[in] input Setup-phase tables.
/// @param[in,out] frameArena Arena backing the tracking state and the returned edge array.
/// @param[out] outEdges Receives the synthesized edges, grouped by ascending consumer pass.
/// @return `Success`, `InvalidHandle` for an out-of-range resource index, `ValidationFailed` for an out-of-range
///         subresource, or `OutOfMemory`.
[[nodiscard]] GP_RDG_API RDGCompileStatus synthesizeDependencyEdges(
    const RDGCompileInput& input, gp::memory::IAllocator& frameArena, gp::ConstVectorView<RDGDependencyEdge>& outEdges
) noexcept;

/// @brief Culls dead passes, then topologically sorts the survivors into a CSR graph with wave levels.
/// @details
///          1. **Refcount culling:** each pass's `refCount` (pre-seeded with `1` for roots) gains one per data-edge
///             consumer. Passes reaching zero are popped from a stack, marked dead, and release one reference on each
///             data producer, cascading through whole dead branches in `O(V + E)`.
///          2. **CSR:** surviving edges are counting-sorted by producer into one flat dependent array, so fan-out is
///             bounded only by arena capacity.
///          3. **Kahn + min-heap:** ready passes are popped by smallest declaration index, making the order
///             deterministic frame to frame. `waveLevel[d] = max(waveLevel[p] + 1)` is relaxed along each edge.
///          4. **Cycle detection:** fewer scheduled passes than live passes means the remainder lie on a cycle.
/// @param[in,out] passes Pass nodes in declaration order; `refCount` holds the root bias on input.
/// @param[in] passCount Number of entries in `passes`.
/// @param[in] edges Dependency edges between pass declaration indices.
/// @param[in,out] frameArena Arena backing the compiled tables and scratch arrays.
/// @param[out] outGraph Receives the compiled tables.
/// @return `Success`, `EmptyGraph`, `CycleDetected`, `InvalidHandle` for an out-of-range edge, or `OutOfMemory`.
[[nodiscard]] GP_RDG_API RDGCompileStatus scheduleGraph(
    RDGPassNode* passes,
    gp::UInt32 passCount,
    gp::ConstVectorView<RDGDependencyEdge> edges,
    gp::memory::IAllocator& frameArena,
    RDGCompiledGraph& outGraph
) noexcept;

}   // namespace gp::rdg
