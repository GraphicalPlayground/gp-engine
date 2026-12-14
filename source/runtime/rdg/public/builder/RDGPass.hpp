// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "commands/RenderPassInfo.hpp"
#include "containers/arrays/Array.hpp"
#include "containers/strings/Name.hpp"
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "core/RDGEnums.hpp"
#include "core/RDGHandle.hpp"
#include "core/RDGTypes.hpp"
#include "CoreMinimal.hpp"   // IWYU pragma: keep
#include "RDGForward.hpp"    // IWYU pragma: export
#include "RHIDefinitions.hpp"
#include "sync/SyncEnums.hpp"
#include "sync/SyncForward.hpp"
#include "sync/TransitionDesc.hpp"
#include <utility>

namespace gp::rdg
{

/// @brief Frame-arena-allocated pass record produced by `RDGBuilder::addPass()`.
/// @details The setup callback runs synchronously inside `addPass()`, so by the time the node is visible its edge
///          slices are frozen into exactly-sized arena arrays. Reads hold read-only accesses; writes hold every edge
///          whose access intersects `ResourceAccess::WritableMask` (including `DSVRead | DSVWrite` depth planes).
///          The pass payload (user `PassData` + execute callable) lives in the frame arena next to the node and is
///          reached through a stateless trampoline, so executing a pass costs one indirect call and no allocation.
/// @note `renderPassInfo` carries load/store actions, mips, slices, and depth-stencil access at setup time. Its
///       texture pointers stay `nullptr` until compile binds physical textures from the parallel handle arrays.
struct RDGPassNode
{
    /// @brief Trampoline invoking the arena payload's execute callable with its pass data.
    using ExecuteFn = void (*)(const RDGPassExecutionContext& execCtx, const void* payload) noexcept;

    /// @brief Destroys a non-trivially destructible arena payload in place.
    using DestroyFn = void (*)(void* payload) noexcept;

    /// @brief Interned diagnostic name supplied to `addPass()`.
    gp::Name name{};

    /// @brief Frame-local handle addressing this node.
    RDGPassHandle handle{};

    /// @brief Execution domain and scheduling flags.
    RDGPassFlags flags{ RDGPassFlags::None };

    /// @brief Set when any setup declaration was rejected; `compile()` reports `ValidationFailed` for such graphs.
    bool hasValidationError{ false };

    /// @brief Innermost event scope open when the pass was added (`RDGCompiledGraph::eventScopes` index), or
    ///        `kInvalidEventScope`.
    gp::UInt32 eventScope{ kInvalidEventScope };

    /// @brief Read-only resource edges declared during setup (contiguous frame-arena slice).
    gp::ConstVectorView<RDGResourceAccessEdge> reads{};

    /// @brief Writable resource edges declared during setup (contiguous frame-arena slice).
    gp::ConstVectorView<RDGResourceAccessEdge> writes{};

    /// @brief Hardware render pass descriptor for `Raster` passes (texture pointers bound at compile time).
    rhi::command::RenderPassInfo renderPassInfo{};

    /// @brief Virtual color attachment per render target slot (invalid when the slot is unbound).
    gp::Array<RDGTextureHandle, rhi::kMaxSimultaneousRenderTargets> colorTargets{};

    /// @brief Virtual MSAA resolve destination per render target slot (invalid when unused).
    gp::Array<RDGTextureHandle, rhi::kMaxSimultaneousRenderTargets> colorResolveTargets{};

    /// @brief Virtual depth-stencil attachment (invalid when unbound).
    RDGTextureHandle depthStencilTarget{};

    /// @brief Stateless trampoline invoking the payload's execute callable.
    ExecuteFn executeFn{ nullptr };

    /// @brief Destroys the payload in place; `nullptr` for trivially destructible payloads or once destroyed.
    DestroyFn destroyPayloadFn{ nullptr };

    /// @brief Arena-allocated payload (pass data + execute callable) passed to `executeFn` / `destroyPayloadFn`.
    void* payload{ nullptr };

    /// @brief Typed user pass data inside `payload`, exposed for diagnostics and tests.
    const void* passData{ nullptr };

    /// @section Compiled Graph Metadata (written by `RDGBuilder::compile()`)

    /// @brief Position in the compiled execution order (`kInvalidPassOrder` if culled or not compiled).
    gp::UInt32 compiledOrder{ kInvalidPassOrder };

    /// @brief Longest-path depth from a source pass; passes sharing a level have no mutual dependency.
    gp::UInt32 waveLevel{ 0u };

    /// @brief Live consumers of this pass's output, plus one for a culling root (`NeverCull`, `Readback`, or a write to
    ///        an external/extracted resource). Zero after compile means the pass was culled.
    gp::UInt32 refCount{ 0u };

    /// @brief Offset of this pass's dependent slice inside `RDGCompiledGraph::dependents`.
    gp::UInt32 csrEdgeOffset{ 0u };

    /// @brief Number of live passes that depend on this pass.
    gp::UInt32 csrEdgeCount{ 0u };

    /// @brief Number of live passes this pass depends on.
    gp::UInt32 prereqCount{ 0u };

    /// @brief Batched barrier executed immediately before this pass (`nullptr` when no state change is needed).
    /// @note Owned by the graph until execution begins and ends it; `RDGBuilder` retires it if never executed.
    rhi::sync::Transition* prologueTransition{ nullptr };

    /// @brief Exact per-subresource `accessBefore -> accessAfter` entries batched into `prologueTransition`.
    gp::ConstVectorView<rhi::sync::TransitionInfo> prologueTransitionInfos{};

    /// @brief True when this raster pass continues the hardware render pass opened by the previous pass in order.
    /// @details Set by compile Stage B; execution then skips the `endRenderPass()`/`beginRenderPass()` pair between
    /// them.
    bool isMergedWithPrevious{ false };

    /// @brief Queue the pass executes on, resolved by compile Stage B (`Graphics` unless scheduled on async compute).
    rhi::sync::PipelineStage pipeline{ rhi::sync::PipelineStage::Graphics };

    /// @brief Checks whether the last `compile()` scheduled this pass for execution.
    /// @return True if the pass survived dead-pass culling.
    [[nodiscard]] bool isLive() const noexcept
    {
        return compiledOrder != kInvalidPassOrder;
    }
};

namespace detail
{

/// @brief Arena-resident storage pairing a pass's user data with its execute callable.
/// @details Storing the callable by value (instead of a `std::function`) keeps capturing lambdas allocation-free:
///          their captures live in the frame arena alongside `passData` and die with it.
template <typename InPassData, typename InExecuteFn>
struct RDGPassPayload
{
    /// @brief User pass data, value-initialized before the setup callback fills it.
    InPassData passData{};

    /// @brief Execute callable invoked as `executeFn(execCtx, passData)`.
    InExecuteFn executeFn;

    /// @brief Constructs the payload by forwarding the execute callable.
    /// @param[in] inExecuteFn Execute callable (moved or copied into the arena).
    template <typename InExecuteFnArg>
    explicit RDGPassPayload(InExecuteFnArg&& inExecuteFn) noexcept
        : executeFn(std::forward<InExecuteFnArg>(inExecuteFn))
    {}

    /// @brief Trampoline matching `RDGPassNode::ExecuteFn`.
    /// @param[in] execCtx Execution context for the pass.
    /// @param[in] payload Type-erased pointer to this payload.
    static void execute(const RDGPassExecutionContext& execCtx, const void* payload) noexcept
    {
        const RDGPassPayload* const self = static_cast<const RDGPassPayload*>(payload);
        self->executeFn(execCtx, self->passData);
    }

    /// @brief Trampoline matching `RDGPassNode::DestroyFn`.
    /// @param[in,out] payload Type-erased pointer to this payload.
    static void destroy(void* payload) noexcept
    {
        static_cast<RDGPassPayload*>(payload)->~RDGPassPayload();
    }
};

}   // namespace detail

}   // namespace gp::rdg
