// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "core/RDGEnums.hpp"
#include "core/RDGTypes.hpp"
#include "CoreMinimal.hpp"
#include "memory/allocators/IAllocator.hpp"
#include "RDGBase.hpp"
#include "RDGForward.hpp"   // IWYU pragma: export
#include "sync/SyncEnums.hpp"
#include "sync/TransitionDesc.hpp"

namespace gp::rdg
{

/// @brief Subresource grid dimensions (`mipCount x arraySize x planeCount`) for a tracked RDG resource.
struct SubresourceLayout
{
    /// @brief Number of mip levels (`>= 1`).
    gp::UInt16 mipCount{ 1u };

    /// @brief Number of array slices (`>= 1`; `6 * cubeCount` for cubemaps).
    gp::UInt16 arraySize{ 1u };

    /// @brief Number of planes (`1` for color textures/buffers/BVHs, `2` for depth-stencil textures).
    gp::UInt16 planeCount{ 1u };

public:
    /// @brief Creates the canonical single-subresource layout for buffers and acceleration structures.
    /// @return `SubresourceLayout{ 1, 1, 1 }`.
    [[nodiscard]] static constexpr SubresourceLayout forBuffer() noexcept
    {
        return SubresourceLayout{ 1u, 1u, 1u };
    }

    /// @brief Creates a texture subresource layout clamping zero extents to `1`.
    /// @param[in] inMipCount Mip level count.
    /// @param[in] inArraySize Array slice count.
    /// @param[in] inPlaneCount Plane slice count (`1` for color, `2` for depth-stencil).
    /// @return Validated `SubresourceLayout`.
    [[nodiscard]] static constexpr SubresourceLayout forTexture(
        const gp::UInt16 inMipCount, const gp::UInt16 inArraySize = 1u, const gp::UInt16 inPlaneCount = 1u
    ) noexcept
    {
        return SubresourceLayout{ static_cast<gp::UInt16>(inMipCount > 0u ? inMipCount : 1u),
                                  static_cast<gp::UInt16>(inArraySize > 0u ? inArraySize : 1u),
                                  static_cast<gp::UInt16>(inPlaneCount > 0u ? inPlaneCount : 1u) };
    }

    /// @brief Returns total number of individually addressable subresources.
    /// @return `mipCount * arraySize * planeCount`.
    [[nodiscard]] constexpr gp::UInt32 getTotalSubresourceCount() const noexcept
    {
        return static_cast<gp::UInt32>(mipCount) * static_cast<gp::UInt32>(arraySize) *
               static_cast<gp::UInt32>(planeCount);
    }

    /// @brief Checks whether this resource consists of only a single subresource (never requires splitting).
    /// @return True if `getTotalSubresourceCount() == 1u`, false otherwise.
    [[nodiscard]] constexpr bool isSingleSubresource() const noexcept
    {
        return mipCount == 1u && arraySize == 1u && planeCount == 1u;
    }

    /// @brief Computes the flat linear index for `(mipIndex, arraySlice, planeSlice)`.
    /// @param[in] mipIndex Zero-based mip level in `[0, mipCount)`.
    /// @param[in] arraySlice Zero-based array slice in `[0, arraySize)`.
    /// @param[in] planeSlice Zero-based plane slice in `[0, planeCount)`.
    /// @return Flat index in `[0, getTotalSubresourceCount())`.
    [[nodiscard]] constexpr gp::UInt32 getSubresourceIndex(
        const gp::UInt16 mipIndex, const gp::UInt16 arraySlice, const gp::UInt16 planeSlice
    ) const noexcept
    {
        return ((static_cast<gp::UInt32>(planeSlice) * static_cast<gp::UInt32>(arraySize)) +
                static_cast<gp::UInt32>(arraySlice)) *
                   static_cast<gp::UInt32>(mipCount) +
               static_cast<gp::UInt32>(mipIndex);
    }

    /// @brief Compares two subresource layouts for equality.
    /// @param[in] rhs Right-hand layout.
    /// @return True if all three dimensions match.
    [[nodiscard]] constexpr bool operator==(const SubresourceLayout& rhs) const noexcept = default;
};

/// @brief Synchronization state tracked per subresource (or uniformly across a whole resource).
struct SubresourceState
{
    /// @brief Current RHI resource access state (never `ResourceAccess::Unknown` on RDG-managed resources).
    rhi::sync::ResourceAccess access{ rhi::sync::ResourceAccess::Discard };

    /// @brief Hardware queue/pipeline currently owning this subresource state.
    rhi::sync::PipelineStage pipeline{ rhi::sync::PipelineStage::Graphics };

    /// @brief Compiled pass order of the most recent pass that wrote to this subresource (`kInvalidPassOrder` if none).
    gp::UInt32 lastWriterPass{ kInvalidPassOrder };

    /// @brief Compiled pass order of the most recent pass that read or wrote this subresource.
    gp::UInt32 lastAccessPass{ kInvalidPassOrder };

    /// @brief Checks whether `access` and `pipeline` match `rhs` (ignoring pass-order metadata).
    /// @param[in] rhs Other subresource state.
    /// @return True if both access mask and owning pipeline match.
    [[nodiscard]] constexpr bool matchesSyncState(const SubresourceState& rhs) const noexcept
    {
        return access == rhs.access && pipeline == rhs.pipeline;
    }

    /// @brief Exact equality comparison across all fields.
    /// @param[in] rhs Other subresource state.
    /// @return True if all fields match.
    [[nodiscard]] constexpr bool operator==(const SubresourceState& rhs) const noexcept = default;
};

/// @brief Single barrier diff produced by `SubresourceStateTracker::transition()`.
/// @details Captures exact `accessBefore -> accessAfter`, `pipelineBefore -> pipelineAfter`, subresource range, and
///          producer pass order (for split-barrier scheduling) and converts directly to `rhi::sync::TransitionInfo`.
struct SubresourceTransitionDiff
{
    /// @brief Subresource range covered by this barrier (whole resource, plane/slice range, or single subresource).
    rhi::sync::SubresourceRange subresource{};

    /// @brief Explicit state before the barrier.
    rhi::sync::ResourceAccess accessBefore{ rhi::sync::ResourceAccess::Unknown };

    /// @brief Explicit state after the barrier.
    rhi::sync::ResourceAccess accessAfter{ rhi::sync::ResourceAccess::Unknown };

    /// @brief Owning pipeline before the barrier.
    rhi::sync::PipelineStage pipelineBefore{ rhi::sync::PipelineStage::Graphics };

    /// @brief Target pipeline after the barrier.
    rhi::sync::PipelineStage pipelineAfter{ rhi::sync::PipelineStage::Graphics };

    /// @brief Compiled pass order of the producer that established `accessBefore` (`kInvalidPassOrder` if initial).
    gp::UInt32 producerPass{ kInvalidPassOrder };

    /// @brief Compiled pass order of the last pass that used the subresource in `accessBefore` (`kInvalidPassOrder` if
    ///        initial); the earliest point a split barrier may begin.
    gp::UInt32 lastAccessPass{ kInvalidPassOrder };

    /// @brief True when this diff represents a same-state UAV-to-UAV execution/memory barrier.
    bool isUAVBarrier{ false };

    /// @brief True when prior subresource contents were explicitly discarded (`RDGEdgeFlags::DiscardBefore`).
    bool isDiscardBefore{ false };

public:
    /// @brief Checks whether this transition crosses between distinct hardware execution pipelines.
    /// @return True if `pipelineBefore != pipelineAfter`, false otherwise.
    [[nodiscard]] constexpr bool isCrossPipeline() const noexcept
    {
        return pipelineBefore != pipelineAfter;
    }

    /// @brief Converts this diff into a concrete texture `rhi::sync::TransitionInfo`.
    /// @param[in] texture Physical RHI texture pointer.
    /// @param[in] flags Optional per-resource transition flags.
    /// @return Populated `TransitionInfo` with explicit `accessBefore`, `accessAfter`, and subresource coordinates.
    [[nodiscard]] constexpr rhi::sync::TransitionInfo toTextureTransitionInfo(
        rhi::resource::Texture* const texture,
        const rhi::sync::ResourceTransitionFlags flags = rhi::sync::ResourceTransitionFlags::None
    ) const noexcept
    {
        return rhi::sync::TransitionInfo(
            texture,
            accessBefore,
            accessAfter,
            flags,
            subresource.mipIndex,
            subresource.arraySlice,
            subresource.planeSlice
        );
    }

    /// @brief Converts this diff into a concrete buffer `rhi::sync::TransitionInfo`.
    /// @param[in] buffer Physical RHI buffer pointer.
    /// @param[in] flags Optional per-resource transition flags.
    /// @return Populated `TransitionInfo` with explicit `accessBefore` and `accessAfter`.
    [[nodiscard]] constexpr rhi::sync::TransitionInfo toBufferTransitionInfo(
        rhi::resource::Buffer* const buffer,
        const rhi::sync::ResourceTransitionFlags flags = rhi::sync::ResourceTransitionFlags::None
    ) const noexcept
    {
        return rhi::sync::TransitionInfo(buffer, accessBefore, accessAfter, flags);
    }

    /// @brief Converts this diff into a concrete acceleration structure `rhi::sync::TransitionInfo`.
    /// @param[in] bvh Physical RHI ray-tracing acceleration structure pointer.
    /// @param[in] flags Optional per-resource transition flags.
    /// @return Populated `TransitionInfo` with explicit `accessBefore` and `accessAfter`.
    [[nodiscard]] constexpr rhi::sync::TransitionInfo toBVHTransitionInfo(
        rhi::resource::RayTracingAccelerationStructure* const bvh,
        const rhi::sync::ResourceTransitionFlags flags = rhi::sync::ResourceTransitionFlags::None
    ) const noexcept
    {
        return rhi::sync::TransitionInfo(bvh, accessBefore, accessAfter, flags);
    }

    /// @brief Compares two transition diffs for exact equality.
    /// @param[in] rhs Right-hand diff.
    /// @return True if all fields match.
    [[nodiscard]] constexpr bool operator==(const SubresourceTransitionDiff& rhs) const noexcept = default;
};

/// @brief Per-mip, per-slice, per-plane GPU resource state tracker with O(1) whole-resource fast path.
/// @details Tracks `ResourceAccess`, `PipelineStage`, `lastWriterPass`, and `lastAccessPass` for a single virtual RDG
///          resource across compilation:
///          - **Whole-Resource Fast Path:** While every subresource shares the same `(access, pipeline)` state, the
///            tracker stores a single `m_uniformState` record with zero subresource array allocations.
///          - **Lazy Subresource Split:** Targeting a partial mip, array slice, or depth/stencil plane on a multi-
///            subresource resource lazily allocates `SubresourceState[mipCount * arraySize * planeCount]` from the
///            bound `IAllocator` (typically the per-frame `LinearAllocator` / `PagedLinearAllocator`).
///          - **Automatic Merge Back:** Whenever all subresources converge back to the same `(access, pipeline)`, the
///            tracker collapses back to `isUniform() == true` so subsequent whole-resource accesses resume O(1) cost.
///          - **Exact Hazard Diffs:** Suppresses redundant read-read no-ops (including read subset checks) and emits
///            explicit RAW, WAR, WAW, UAV, Discard, and cross-pipeline transition diffs without
///            `ResourceAccess::Unknown`.
/// @note Not thread-safe; driven exclusively during the single-threaded RDG Compile / Barrier-Solve phase.
class GP_RDG_API SubresourceStateTracker final
{
public:
    /// @brief Stateless callback signature invoked for each emitted `SubresourceTransitionDiff`.
    using DiffEmitFn = void (*)(const SubresourceTransitionDiff& diff, void* userData) noexcept;

public:
    /// @brief Default-constructs an uninitialized tracker with zero allocations.
    constexpr SubresourceStateTracker() noexcept = default;

    /// @brief Destructor releasing any lazily allocated per-subresource array back to `m_allocator`.
    ~SubresourceStateTracker() noexcept;

    SubresourceStateTracker(const SubresourceStateTracker&) = delete;
    SubresourceStateTracker& operator=(const SubresourceStateTracker&) = delete;

    /// @brief Move constructor transferring subresource storage ownership in O(1) time.
    /// @param[in,out] other Source tracker left uninitialized.
    SubresourceStateTracker(SubresourceStateTracker&& other) noexcept;

    /// @brief Move assignment operator releasing owned storage and stealing from `other`.
    /// @param[in,out] other Source tracker left uninitialized.
    /// @return Reference to `*this`.
    SubresourceStateTracker& operator=(SubresourceStateTracker&& other) noexcept;

public:
    /// @brief Initializes the tracker in uniform whole-resource mode with `initialAccess` and `initialPipeline`.
    /// @param[in] layout Subresource dimensions (`mipCount x arraySize x planeCount`).
    /// @param[in] initialAccess Starting GPU resource access state (e.g., `Discard` for transients, explicit state for
    ///                          external imports).
    /// @param[in] initialPipeline Starting hardware queue owning the resource (defaults to `PipelineStage::Graphics`).
    /// @param[in] allocator Optional arena/allocator for lazy subresource splitting (`nullptr` uses default heap
    ///                      resource).
    void initialize(
        const SubresourceLayout& layout,
        rhi::sync::ResourceAccess initialAccess,
        rhi::sync::PipelineStage initialPipeline = rhi::sync::PipelineStage::Graphics,
        gp::memory::IAllocator* allocator = nullptr
    ) noexcept;

    /// @brief Releases any allocated per-subresource array and resets this tracker to uninitialized.
    void reset() noexcept;

    /// @brief Transitions `range` to `(requiredAccess, requiredPipeline)` and invokes `emitFn` for every needed diff.
    /// @details Evaluates read-read no-ops, read-subset preservation, RAW/WAR/WAW hazards, UAV barriers (suppressed
    ///          when `RDGEdgeFlags::NoUAVBarrier` is set), `DiscardBefore`, and cross-pipeline ownership transfers.
    ///          Lazily splits from uniform mode when targeting a sub-range and automatically merges back to uniform
    ///          mode when all subresources converge to the same `(access, pipeline)`.
    /// @param[in] range Target subresource range (whole resource, mip/slice/plane slice, or single subresource).
    /// @param[in] requiredAccess Target non-`Unknown` valid `rhi::sync::ResourceAccess` mask.
    /// @param[in] requiredPipeline Target single-bit `rhi::sync::PipelineStage` (`Graphics` or `AsyncCompute`).
    /// @param[in] passOrder Compiled order index of the requesting pass (`kInvalidPassOrder` for external final state).
    /// @param[in] edgeFlags Optional per-edge modifiers (`DiscardBefore`, `NoUAVBarrier`).
    /// @param[in] emitFn Optional callback receiving each emitted `SubresourceTransitionDiff` (`nullptr` to update
    ///                   state without emitting).
    /// @param[in] userData Opaque context pointer forwarded to `emitFn`.
    /// @return Number of `SubresourceTransitionDiff` entries emitted.
    gp::UInt32 transition(
        const rhi::sync::SubresourceRange& range,
        rhi::sync::ResourceAccess requiredAccess,
        rhi::sync::PipelineStage requiredPipeline,
        gp::UInt32 passOrder,
        RDGEdgeFlags edgeFlags,
        DiffEmitFn emitFn,
        void* userData
    ) noexcept;

    /// @brief Convenience overload appending emitted `SubresourceTransitionDiff` entries directly into `outDiffs`.
    /// @tparam InAllocator Engine allocator backing `outDiffs` (supports heap, scratch, inline, and polymorphic
    /// arenas).
    /// @param[in] range Target subresource range.
    /// @param[in] requiredAccess Target non-`Unknown` valid `rhi::sync::ResourceAccess` mask.
    /// @param[in] requiredPipeline Target single-bit `rhi::sync::PipelineStage`.
    /// @param[in] passOrder Compiled order index of the requesting pass.
    /// @param[in,out] outDiffs Output vector receiving emitted diffs.
    /// @param[in] edgeFlags Optional per-edge modifiers.
    /// @return Number of diffs appended to `outDiffs`.
    template <typename InAllocator>
    gp::UInt32 transition(
        const rhi::sync::SubresourceRange& range,
        const rhi::sync::ResourceAccess requiredAccess,
        const rhi::sync::PipelineStage requiredPipeline,
        const gp::UInt32 passOrder,
        gp::Vector<SubresourceTransitionDiff, InAllocator>& outDiffs,
        const RDGEdgeFlags edgeFlags = RDGEdgeFlags::None
    ) noexcept
    {
        const DiffEmitFn appendDiff = [](const SubresourceTransitionDiff& diff, void* const ctx) noexcept -> void
        {
            gp::Vector<SubresourceTransitionDiff, InAllocator>* const vec =
                static_cast<gp::Vector<SubresourceTransitionDiff, InAllocator>*>(ctx);
            vec->pushBack(diff);
        };
        return transition(range, requiredAccess, requiredPipeline, passOrder, edgeFlags, appendDiff, &outDiffs);
    }

    /// @brief Transitions the entire resource to a required final state (e.g., swapchain `Present` or history `SRV`).
    /// @tparam InAllocator Engine allocator backing `outDiffs`.
    /// @param[in] finalAccess Target external/extracted final `rhi::sync::ResourceAccess`.
    /// @param[in] finalPipeline Target final `rhi::sync::PipelineStage`.
    /// @param[in,out] outDiffs Output vector receiving emitted diffs.
    /// @return Number of diffs appended to `outDiffs`.
    template <typename InAllocator>
    gp::UInt32 transitionToFinalState(
        const rhi::sync::ResourceAccess finalAccess,
        const rhi::sync::PipelineStage finalPipeline,
        gp::Vector<SubresourceTransitionDiff, InAllocator>& outDiffs
    ) noexcept
    {
        return transition(
            rhi::sync::SubresourceRange{}, finalAccess, finalPipeline, kInvalidPassOrder, outDiffs, RDGEdgeFlags::None
        );
    }

public:
    /// @brief Queries whether `initialize()` has been called on this tracker.
    /// @return True if initialized, false otherwise.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr bool isInitialized() const noexcept
    {
        return m_isInitialized;
    }

    /// @brief Queries whether all subresources currently share one uniform state on the O(1) whole-resource fast path.
    /// @return True when uniform, false when split per subresource.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr bool isUniform() const noexcept
    {
        return m_isUniform;
    }

    /// @brief Returns the configured subresource grid dimensions.
    /// @return Const reference to `SubresourceLayout`.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr const SubresourceLayout& getLayout() const noexcept
    {
        return m_layout;
    }

    /// @brief Returns the uniform resource state (valid when `isUniform()` is true).
    /// @return Const reference to `m_uniformState`.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr const SubresourceState& getUniformState() const noexcept
    {
        return m_uniformState;
    }

    /// @brief Queries the current state of subresource `(mipIndex, arraySlice, planeSlice)`.
    /// @details Works transparently in both uniform fast-path mode and split per-subresource mode.
    /// @param[in] mipIndex Zero-based mip level in `[0, layout.mipCount)`.
    /// @param[in] arraySlice Zero-based array slice in `[0, layout.arraySize)`.
    /// @param[in] planeSlice Zero-based plane slice in `[0, layout.planeCount)`.
    /// @return Current `SubresourceState` for the requested subresource.
    [[nodiscard]] SubresourceState
        getSubresourceState(gp::UInt16 mipIndex, gp::UInt16 arraySlice = 0u, gp::UInt16 planeSlice = 0u) const noexcept;

private:
    /// @brief Allocates `m_subresourceStates` lazily from `m_allocator` and broadcasts `m_uniformState`.
    [[nodiscard]] bool ensureSplitStorage() noexcept;

    /// @brief Collapses split subresource storage back to `m_isUniform = true` if every entry shares `(access,
    /// pipeline)`.
    void tryMergeToUniform() noexcept;

private:
    gp::memory::IAllocator* m_allocator{ nullptr };
    SubresourceState* m_subresourceStates{ nullptr };
    gp::UInt32 m_subresourceCapacity{ 0u };
    SubresourceLayout m_layout{};
    SubresourceState m_uniformState{};
    bool m_isInitialized{ false };
    bool m_isUniform{ true };
};

}   // namespace gp::rdg
