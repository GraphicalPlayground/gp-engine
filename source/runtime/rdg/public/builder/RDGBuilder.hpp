// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "builder/RDGBlackboard.hpp"
#include "builder/RDGPass.hpp"
#include "builder/RDGPassBuilder.hpp"
#include "commands/CommandForward.hpp"
#include "concepts/Construction.hpp"
#include "concepts/Functional.hpp"
#include "concepts/Memory.hpp"
#include "containers/strings/Name.hpp"
#include "core/RDGHandle.hpp"
#include "core/ResourceForward.hpp"
#include "CoreMinimal.hpp"
#include "debug/RDGEventScope.hpp"
#include "memory/allocators/IAllocator.hpp"
#include "RDGBase.hpp"
#include "RDGForward.hpp"   // IWYU pragma: export
#include "resources/BufferDesc.hpp"
#include "resources/RDGResources.hpp"
#include "resources/TextureDesc.hpp"
#include "sync/SyncEnums.hpp"
#include "views/ViewDesc.hpp"
#include <new>   // IWYU pragma: keep
#include <type_traits>
#include <utility>

namespace gp::rdg
{

struct RDGStageBInput;   // Private compile Stage B input (`private/RDGBarrierSolver.hpp`).

/// @brief Callback run once each pass's setup finished, so debug tools can follow the graph as it is built.
/// @param[in,out] builder Builder that recorded the pass; the callback may add passes (they are not observed).
/// @param[in] pass Handle of the pass just recorded.
/// @param[in] userData Pointer given to `RDGBuilder::setPassObserver()`.
using RDGPassObserverFn = void (*)(RDGBuilder& builder, RDGPassHandle pass, void* userData) noexcept;

/// @brief Per-frame Render Dependency Graph builder (Phase 1: setup-phase resource registration).
/// @details Every node table and the blackboard live exclusively in the caller-provided frame arena, so registration
///          performs zero heap allocations. `endGraph()` runs the few non-trivial node destructors; the arena itself is
///          reclaimed by the caller with a single reset. Each `beginGraph()` advances a 12-bit graph epoch embedded in
///          every returned handle, so a handle carried over from a previous frame is rejected in O(1) by `GP_CHECKF`
///          instead of silently aliasing a different node.
/// @note Not thread-safe. Populated on the render thread during the single-threaded setup phase.
class GP_RDG_API RDGBuilder final
{
public:
    /// @brief Constructs an inactive builder; `beginGraph()` must be called before registering resources.
    RDGBuilder() noexcept = default;

    /// @brief Ends any active graph (destroying its nodes) before the builder is released.
    ~RDGBuilder() noexcept;

    RDGBuilder(const RDGBuilder&) = delete;
    RDGBuilder& operator=(const RDGBuilder&) = delete;
    RDGBuilder(RDGBuilder&&) = delete;
    RDGBuilder& operator=(RDGBuilder&&) = delete;

public:
    /// @brief Starts a new frame graph bound to `frameArena`, invalidating every handle from the previous graph.
    /// @note Asserts if the previous graph was not ended; it is then ended here, which touches its (still live) arena.
    /// @param[in,out] frameArena Per-frame linear or paged-linear arena backing all node tables and the blackboard.
    /// @param[in] frameIndex Monotonically increasing frame counter (forwarded to pooling in later phases).
    void beginGraph(gp::memory::IAllocator& frameArena, gp::UInt64 frameIndex) noexcept;

    /// @brief Destroys every node of the active graph and unbinds the frame arena.
    /// @note Must run before the caller resets or destroys the frame arena. No-op when no graph is active.
    void endGraph() noexcept;

    /// @section Resource Registration

    /// @brief Declares a transient texture whose physical memory is leased at compile time.
    /// @note With `r.RDG.ClobberResources` (validation builds), a UAV-capable texture created outside a setup callback
    ///       is immediately followed by clear passes filling it with garbage (see `validation/RDGClobber.hpp`).
    /// @param[in] name Interned diagnostic name.
    /// @param[in] desc Texture layout descriptor.
    /// @return Valid handle, or invalid if no graph is active or the frame arena is exhausted.
    [[nodiscard]] RDGTextureHandle createTexture(gp::Name name, const rhi::resource::TextureDesc& desc) noexcept;

    /// @brief Declares a transient buffer whose physical memory is leased at compile time.
    /// @note With `r.RDG.ClobberResources` (validation builds), a UAV-capable buffer created outside a setup callback
    ///       is immediately followed by a clear pass filling it with `0xDEADBEEF`.
    /// @param[in] name Interned diagnostic name.
    /// @param[in] desc Buffer layout descriptor.
    /// @return Valid handle, or invalid if no graph is active or the frame arena is exhausted.
    [[nodiscard]] RDGBufferHandle createBuffer(gp::Name name, const rhi::resource::BufferDesc& desc) noexcept;

    /// @brief Imports an already-resident RHI texture (swapchain backbuffer, history target, asset texture).
    /// @param[in] name Interned diagnostic name.
    /// @param[in] texture Non-null physical texture; must outlive graph execution.
    /// @param[in] initialAccess GPU access state the texture is in before the graph runs.
    /// @param[in] finalAccess GPU access state to leave the texture in (`Unknown` keeps the last used state).
    /// @return Valid handle, or invalid if `texture` is null, no graph is active, or the arena is exhausted.
    [[nodiscard]] RDGTextureHandle importExternalTexture(
        gp::Name name,
        rhi::resource::Texture* texture,
        rhi::sync::ResourceAccess initialAccess,
        rhi::sync::ResourceAccess finalAccess = rhi::sync::ResourceAccess::Unknown
    ) noexcept;

    /// @brief Imports an already-resident RHI buffer.
    /// @param[in] name Interned diagnostic name.
    /// @param[in] buffer Non-null physical buffer; must outlive graph execution.
    /// @param[in] initialAccess GPU access state the buffer is in before the graph runs.
    /// @param[in] finalAccess GPU access state to leave the buffer in (`Unknown` keeps the last used state).
    /// @return Valid handle, or invalid if `buffer` is null, no graph is active, or the arena is exhausted.
    [[nodiscard]] RDGBufferHandle importExternalBuffer(
        gp::Name name,
        rhi::resource::Buffer* buffer,
        rhi::sync::ResourceAccess initialAccess,
        rhi::sync::ResourceAccess finalAccess = rhi::sync::ResourceAccess::Unknown
    ) noexcept;

    /// @brief Imports an already-built ray-tracing acceleration structure (BLAS or TLAS).
    /// @param[in] name Interned diagnostic name.
    /// @param[in] accelStruct Non-null physical acceleration structure; must outlive graph execution.
    /// @param[in] initialAccess GPU access state the structure is in before the graph runs.
    /// @param[in] finalAccess GPU access state to leave the structure in (`Unknown` keeps the last used state).
    /// @return Valid handle, or invalid if `accelStruct` is null, no graph is active, or the arena is exhausted.
    [[nodiscard]] RDGAccelStructHandle importExternalAccelStruct(
        gp::Name name,
        rhi::resource::RayTracingAccelerationStructure* accelStruct,
        rhi::sync::ResourceAccess initialAccess,
        rhi::sync::ResourceAccess finalAccess = rhi::sync::ResourceAccess::Unknown
    ) noexcept;

    /// @brief Promotes a transient texture to `Extracted` so it survives the frame as a pooled resource.
    /// @details `*outPooledHandle` is written during execution once the physical texture is known. Re-queuing the
    ///          same texture overwrites the previous target and final access.
    /// @note Rejected (with `GP_CHECKF`) for external textures, which are already persistent.
    /// @param[in] texture Transient texture handle from the active graph.
    /// @param[out] outPooledHandle Caller-owned destination; must remain valid until graph execution finishes.
    /// @param[in] finalAccess GPU access state the extracted texture is left in.
    void queueTextureExtraction(
        RDGTextureHandle texture,
        RDGPooledTextureHandle* outPooledHandle,
        rhi::sync::ResourceAccess finalAccess = rhi::sync::ResourceAccess::SRVGraphics
    ) noexcept;

    /// @brief Promotes a transient buffer to `Extracted` so it survives the frame as a pooled resource.
    /// @note Rejected (with `GP_CHECKF`) for external buffers, which are already persistent.
    /// @param[in] buffer Transient buffer handle from the active graph.
    /// @param[out] outPooledHandle Caller-owned destination; must remain valid until graph execution finishes.
    /// @param[in] finalAccess GPU access state the extracted buffer is left in.
    void queueBufferExtraction(
        RDGBufferHandle buffer,
        RDGPooledBufferHandle* outPooledHandle,
        rhi::sync::ResourceAccess finalAccess = rhi::sync::ResourceAccess::SRVGraphics
    ) noexcept;

    /// @brief Requests that a reserved (sparse) buffer has `commitSizeInBytes` physically committed when the graph
    /// runs.
    /// @details The commit is a graph-level operation recorded at the start of `execute()`, before any pass and any
    ///          barrier, so it survives pass culling: a buffer whose producers were all culled is still committed.
    ///          Shrinking decommits trailing 64 KiB pages; the backend drains in-flight work before unbinding them.
    ///          Re-queuing on the same handle overwrites the previous request.
    /// @note Only external buffers created with `BufferUsageFlags::ReservedResource` are accepted (`GP_CHECKF`).
    /// @param[in] buffer Imported reserved buffer.
    /// @param[in] commitSizeInBytes Bytes to keep committed; clamped to the buffer's reserved size.
    void queueCommitReservedBuffer(RDGBufferHandle buffer, gp::UInt64 commitSizeInBytes) noexcept;

    /// @brief Deferred-size overload: `sizeFn(userData)` is evaluated at `execute()`, after every setup callback ran.
    /// @details Lets passes recorded later in the frame (allocators, uploads) grow the requirement before it is read.
    /// @param[in] buffer Imported reserved buffer.
    /// @param[in] sizeFn Non-null callback returning the bytes to commit.
    /// @param[in] userData Opaque pointer passed to `sizeFn`; must stay valid until `execute()` returns.
    void queueCommitReservedBuffer(RDGBufferHandle buffer, RDGReservedCommitSizeFn sizeFn, void* userData) noexcept;

    /// @section Deferred View Registration

    /// @brief Declares a texture SRV created lazily once the texture is physically resolved.
    /// @param[in] texture Texture handle from the active graph.
    /// @param[in] desc View descriptor; must satisfy `isTexture() && isSRV()`.
    /// @return Valid SRV handle, or invalid on stale handle, mismatched descriptor, or arena exhaustion.
    [[nodiscard]] RDGSRVHandle createSRV(RDGTextureHandle texture, const rhi::view::ViewDesc& desc) noexcept;

    /// @brief Declares a buffer SRV created lazily once the buffer is physically resolved.
    /// @param[in] buffer Buffer handle from the active graph.
    /// @param[in] desc View descriptor; must satisfy `isBuffer() && isSRV()`.
    /// @return Valid SRV handle, or invalid on stale handle, mismatched descriptor, or arena exhaustion.
    [[nodiscard]] RDGSRVHandle createSRV(RDGBufferHandle buffer, const rhi::view::ViewDesc& desc) noexcept;

    /// @brief Declares a texture UAV created lazily once the texture is physically resolved.
    /// @param[in] texture Texture handle from the active graph.
    /// @param[in] desc View descriptor; must satisfy `isTexture() && isUAV()`.
    /// @return Valid UAV handle, or invalid on stale handle, mismatched descriptor, or arena exhaustion.
    [[nodiscard]] RDGUAVHandle createUAV(RDGTextureHandle texture, const rhi::view::ViewDesc& desc) noexcept;

    /// @brief Declares a buffer UAV created lazily once the buffer is physically resolved.
    /// @param[in] buffer Buffer handle from the active graph.
    /// @param[in] desc View descriptor; must satisfy `isBuffer() && isUAV()`.
    /// @return Valid UAV handle, or invalid on stale handle, mismatched descriptor, or arena exhaustion.
    [[nodiscard]] RDGUAVHandle createUAV(RDGBufferHandle buffer, const rhi::view::ViewDesc& desc) noexcept;

    /// @section Pass Registration

    /// @brief Registers a pass, runs its setup callback immediately, and stores its payload in the frame arena.
    /// @details `InPassData` is value-initialized in the frame arena next to a by-value copy of `executeFn`, then
    ///          `setupFn(passBuilder, passData)` declares the pass's resource edges and fills `passData`. The execute
    ///          callable is reached later through a stateless trampoline; a non-trivially destructible payload gets a
    ///          destroy trampoline run by execution or, at the latest, by `endGraph()`. Zero heap allocations.
    /// @note Not re-entrant: calling `addPass()` from inside a setup callback is rejected.
    /// @param[in] name Interned diagnostic name.
    /// @param[in] flags Execution domain and scheduling flags.
    /// @param[in] setupFn Callable invoked once as `setupFn(RDGPassBuilder&, InPassData&)`.
    /// @param[in] executeFn Const callable invoked as `executeFn(const RDGPassExecutionContext&, const InPassData&)`.
    /// @return Valid pass handle, or invalid if no graph is active, setup is re-entered, or the arena is exhausted.
    template <typename InPassData, typename InSetupFn, typename InExecuteFn>
    RDGPassHandle addPass(gp::Name name, RDGPassFlags flags, InSetupFn&& setupFn, InExecuteFn&& executeFn) noexcept;

    /// @brief Installs the callback run after each later `addPass()` of the active graph.
    /// @details One observer at a time; passes the observer adds itself are not reported to it, so it can insert a
    ///          pass right after the one it watches (a copy of a texture version, for example).
    /// @note `endGraph()` removes the observer, so a callback never outlives the frame that installed it.
    /// @param[in] observer Callback, or `nullptr` to remove the current one.
    /// @param[in] userData Pointer handed back to `observer`.
    void setPassObserver(RDGPassObserverFn observer, void* userData) noexcept;

    /// @section Event Scopes

    /// @brief Opens a GPU event scope: every pass added until the matching `popEventScope()` belongs to it.
    /// @details Prefer `GP_RDG_EVENT_SCOPE`, which closes the scope at the end of the C++ block.
    /// @param[in] name Scope name.
    void pushEventScope(gp::Name name) noexcept;

    /// @brief Closes the innermost open event scope.
    void popEventScope() noexcept;

    /// @brief Returns the event scopes of the active graph.
    /// @return Scope stack; its scopes stay readable until the next `beginGraph()`.
    [[nodiscard]] const RDGEventScopeStack& getEventScopes() const noexcept
    {
        return m_eventScopes;
    }

    /// @section Compilation

    /// @brief Compiles the recorded graph (Stage A): dependency synthesis, dead-pass culling, and scheduling.
    /// @details Synthesizes RAW/WAW/WAR edges per subresource into a CSR adjacency, culls passes whose output nothing
    ///          live consumes (roots: `NeverCull`, `Readback`, writes to external or extracted resources), then orders
    ///          the survivors with a deterministic Kahn sort and assigns wave levels. Results land in each pass node's
    ///          compiled metadata and in `getCompiledGraph()`. Recompiling the same graph overwrites both.
    /// @note All compiled tables are carved from the frame arena; zero heap allocations.
    /// @return Status plus pass, cull, and wave counts.
    [[nodiscard]] RDGCompileResult compile() noexcept;

    /// @brief Compiles the recorded graph fully: Stage A, then Stage B (physical resources and barriers).
    /// @details After Stage A, transient/extracted resources used by live passes lease physical memory from `pool`,
    ///          deferred views are created, raster attachments are bound into each `renderPassInfo`, and every live
    ///          pass receives one batched prologue `Transition` holding exact `accessBefore -> accessAfter` entries
    ///          (redundant read barriers coalesced). External and extracted resources reach their final state through
    ///          the graph epilogue (`getCompiledGraph().epilogueTransition`).
    /// @note Passes flagged `AsyncCompute` run on the async compute queue when the RHI supports it and
    ///       `r.RDG.AsyncCompute` is non-zero; cross-queue hand-offs become fork/join split transitions and every
    ///       resource rejoins the graphics queue in the epilogue. The pool records each pooled resource's end
    ///       state at compile time, so the compiled graph must then be executed. Transitions never executed are
    ///       retired by the next compile or by `endGraph()`.
    /// @param[in,out] pool Persistent pool backing transient and extracted resources.
    /// @param[in,out] cmdList Command list creating resources on pool misses and creating views.
    /// @return Status plus pass, cull, wave, and transition counts.
    [[nodiscard]] RDGCompileResult compile(RDGResourcePool& pool, rhi::command::CommandListBase& cmdList) noexcept;

    /// @section Execution

    /// @brief Records the fully compiled graph, serially into `cmdList` or in parallel batches on `jobSystem`.
    /// @details Walks live passes in compiled order. For each pass it records the prologue `Transition` (begin + end on
    ///          the single queue), opens a render pass around `Raster` passes using the bound `renderPassInfo`, invokes
    ///          the execute callback with an `RDGResourceResolver`, then destroys a non-trivial payload. Afterwards it
    ///          records the epilogue transition and hands extracted resources to the pool, writing each
    ///          `extractionTarget`. With a job system and `r.RDG.ParallelExecute`, contiguous batches of passes are
    ///          recorded concurrently into pooled deferred lists and submitted in compiled order, producing the same
    ///          command stream as serial recording.
    /// @note Requires a successful `compile(pool, cmdList)` since the last setup change; executes at most once per
    ///       compile. Recorded transitions are owned by the command list from then on.
    /// @param[in,out] cmdList Immediate command list receiving (or submitting) every pass's commands.
    /// @param[in] jobSystem Job system for parallel recording (`nullptr`: record serially on the calling thread).
    /// @return True if the graph was executed; false if it was not fully compiled or was already executed.
    [[nodiscard]] bool
        execute(rhi::command::CommandListImmediate& cmdList, gp::thread::JobSystem* jobSystem = nullptr) noexcept;

    /// @brief Makes `execute()` write a GPU timestamp just before and just after each live pass's commands.
    /// @details The timestamps sit inside the pass's render pass and on its queue, so a pass's duration excludes its
    ///          prologue barriers. The caller owns the queries and reads them once the GPU finished the frame.
    /// @note Call between `compile()` and `execute()`; `endGraph()` clears it.
    /// @param[in] queries `2 * getCompiledGraph().livePassCount` `AbsoluteTime` queries (see
    ///            `RDGCompiledGraph::passTimestampQueries`), or `nullptr` to record none.
    void setPassTimestampQueries(rhi::sync::RenderQuery* const* const queries) noexcept
    {
        m_compiledGraph.passTimestampQueries = queries;
    }

    /// @brief Returns the tables produced by the last successful `compile()` (empty otherwise).
    /// @return Compiled graph view; valid until `endGraph()`.
    [[nodiscard]] const RDGCompiledGraph& getCompiledGraph() const noexcept
    {
        return m_compiledGraph;
    }

    /// @brief Returns the live passes that must run after `pass`, as declaration indices.
    /// @param[in] pass Pass handle of the active graph.
    /// @return Dependent slice of the compiled CSR array (empty if culled, stale, or not compiled).
    [[nodiscard]] gp::ConstVectorView<gp::UInt32> getPassDependents(RDGPassHandle pass) const noexcept;

    /// @section Node Lookup

    /// @brief Resolves a pass handle of the active graph to its node.
    /// @param[in] pass Handle to resolve.
    /// @return Node pointer, or `nullptr` (with `GP_CHECKF` under validation) if stale or out of range.
    [[nodiscard]] const RDGPassNode* getPassNode(RDGPassHandle pass) const noexcept;

    /// @brief Resolves a texture handle of the active graph to its node.
    /// @param[in] texture Handle to resolve.
    /// @return Node pointer, or `nullptr` (with `GP_CHECKF` under validation) if stale or out of range.
    [[nodiscard]] const RDGTextureNode* getTextureNode(RDGTextureHandle texture) const noexcept;

    /// @brief Finds the most recently registered texture in the active graph matching `name`.
    /// @param[in] name Interned texture name to look up.
    /// @return Matching texture handle, or invalid if `name` is empty, no graph is active, or not found.
    [[nodiscard]] RDGTextureHandle findTextureByName(gp::Name name) const noexcept;

    /// @brief Resolves a buffer handle of the active graph to its node.
    /// @param[in] buffer Handle to resolve.
    /// @return Node pointer, or `nullptr` (with `GP_CHECKF` under validation) if stale or out of range.
    [[nodiscard]] const RDGBufferNode* getBufferNode(RDGBufferHandle buffer) const noexcept;

    /// @brief Resolves an acceleration structure handle of the active graph to its node.
    /// @param[in] accelStruct Handle to resolve.
    /// @return Node pointer, or `nullptr` (with `GP_CHECKF` under validation) if stale or out of range.
    [[nodiscard]] const RDGAccelStructNode* getAccelStructNode(RDGAccelStructHandle accelStruct) const noexcept;

    /// @brief Resolves an SRV handle of the active graph to its view node.
    /// @param[in] srv Handle to resolve.
    /// @return View node pointer, or `nullptr` if stale, out of range, or not an SRV.
    [[nodiscard]] const RDGViewNode* getViewNode(RDGSRVHandle srv) const noexcept;

    /// @brief Resolves a UAV handle of the active graph to its view node.
    /// @param[in] uav Handle to resolve.
    /// @return View node pointer, or `nullptr` if stale, out of range, or not a UAV.
    [[nodiscard]] const RDGViewNode* getViewNode(RDGUAVHandle uav) const noexcept;

    /// @section Graph State

    /// @brief Returns the RTTI-free POD blackboard bound to the active frame arena.
    /// @return Mutable blackboard reference (unbound before the first `beginGraph()`).
    [[nodiscard]] RDGBlackboard& getBlackboard() noexcept
    {
        return m_blackboard;
    }

    /// @brief Checks whether `beginGraph()` has bound a frame arena.
    /// @return True while a graph is active.
    [[nodiscard]] bool isGraphActive() const noexcept
    {
        return m_frameArena != nullptr;
    }

    /// @brief Returns the epoch embedded in every handle issued by the active graph (`0` before the first graph).
    /// @return Active graph epoch.
    [[nodiscard]] gp::UInt16 getGraphEpoch() const noexcept
    {
        return m_graphEpoch;
    }

    /// @brief Returns the frame index passed to the most recent `beginGraph()`.
    /// @return Active frame index.
    [[nodiscard]] gp::UInt64 getFrameIndex() const noexcept
    {
        return m_frameIndex;
    }

    /// @brief Returns the number of registered texture nodes.
    /// @return Texture node count.
    [[nodiscard]] gp::UInt32 getTextureCount() const noexcept
    {
        return m_textures.count;
    }

    /// @brief Returns the number of registered buffer nodes.
    /// @return Buffer node count.
    [[nodiscard]] gp::UInt32 getBufferCount() const noexcept
    {
        return m_buffers.count;
    }

    /// @brief Returns the number of registered acceleration structure nodes.
    /// @return Acceleration structure node count.
    [[nodiscard]] gp::UInt32 getAccelStructCount() const noexcept
    {
        return m_accelStructs.count;
    }

    /// @brief Returns the number of registered passes.
    /// @return Pass node count.
    [[nodiscard]] gp::UInt32 getPassCount() const noexcept
    {
        return m_passes.count;
    }

    /// @brief Returns the number of registered SRV and UAV nodes.
    /// @return View node count.
    [[nodiscard]] gp::UInt32 getViewCount() const noexcept
    {
        return m_views.count;
    }

private:
    friend class RDGPassBuilder;

    /// @brief Geometrically growing node array whose storage is carved from the frame arena.
    /// @details Growth move-constructs into a fresh arena block, destroys the old elements, and abandons the old block
    ///          to be reclaimed on arena reset.
    template <typename InNodeType>
    struct NodeTable
    {
        InNodeType* data{ nullptr };
        gp::UInt32 count{ 0u };
        gp::UInt32 capacity{ 0u };
    };

    /// @brief Destroys every live node in `table` (no-op for trivially destructible nodes) and empties it.
    template <typename InNodeType>
    static void destroyNodes(NodeTable<InNodeType>& table) noexcept;

    /// @brief Appends a default-constructed node to `table`, growing it from the frame arena when full.
    template <typename InNodeType>
    [[nodiscard]] InNodeType* appendNode(NodeTable<InNodeType>& table) noexcept;

    /// @brief Validates `handle` against the active epoch and `count`, asserting under RDG validation.
    template <typename InTag>
    [[nodiscard]] bool isLiveHandle(RDGHandle<InTag> handle, gp::UInt32 count) const noexcept;

    /// @brief Shared implementation behind the four `createSRV` / `createUAV` overloads.
    [[nodiscard]] gp::UInt32 addView(
        RDGResourceKind parentKind, gp::UInt32 parentIndex, const rhi::view::ViewDesc& desc, bool expectUAV
    ) noexcept;

    /// @brief Builds the mutable node-table view consumed by compile Stage B and its release helpers.
    [[nodiscard]] RDGStageBInput makeStageBInput() noexcept;

    /// @brief Shared implementation behind both `getViewNode` overloads.
    [[nodiscard]] const RDGViewNode* findViewNode(gp::UInt32 index, bool expectUAV) const noexcept;

    /// @brief Appends a pass node with `payloadSize` bytes of uninitialized payload storage and opens its setup scope.
    /// @return Pass node with `payload` pointing at the storage, or `nullptr` on failure.
    [[nodiscard]] RDGPassNode*
        beginPass(gp::Name name, RDGPassFlags flags, gp::USize payloadSize, gp::USize payloadAlignment) noexcept;

    /// @brief Freezes the pending edges of `pass` into exactly-sized arena slices and closes its setup scope.
    /// @return Handle of `pass`.
    RDGPassHandle endPass(RDGPassNode& pass) noexcept;

    /// @brief Appends an uninitialized edge to the pending read or write list of the pass being set up.
    /// @return Edge pointer, or `nullptr` on arena exhaustion.
    [[nodiscard]] RDGResourceAccessEdge* appendPendingEdge(bool isWrite) noexcept;

    /// @brief Validates `buffer` for a reserved commit and returns its node.
    /// @param[in] buffer Handle passed to `queueCommitReservedBuffer()`.
    /// @return Node to update, or `nullptr` when the handle is stale or the buffer is not an imported reserved buffer.
    [[nodiscard]] RDGBufferNode* findReservedBufferNode(RDGBufferHandle buffer) noexcept;

    /// @brief Records every queued reserved-buffer commit as a commit transition, ahead of the first pass.
    /// @param[in,out] cmdList Immediate command list the graph executes on.
    void commitReservedBuffers(rhi::command::CommandListImmediate& cmdList) noexcept;

private:
    gp::memory::IAllocator* m_frameArena{ nullptr };
    gp::UInt64 m_frameIndex{ 0ULL };
    gp::UInt16 m_graphEpoch{ 0u };
    NodeTable<RDGTextureNode> m_textures{};
    NodeTable<RDGBufferNode> m_buffers{};
    NodeTable<RDGAccelStructNode> m_accelStructs{};
    NodeTable<RDGViewNode> m_views{};
    NodeTable<RDGPassNode> m_passes{};
    NodeTable<RDGResourceAccessEdge> m_pendingReads{};
    NodeTable<RDGResourceAccessEdge> m_pendingWrites{};
    RDGPassNode* m_recordingPass{ nullptr };
    RDGCompiledGraph m_compiledGraph{};
    /// @brief Pool bound by the last successful Stage B; `nullptr` when the graph is not executable.
    RDGResourcePool* m_executablePool{ nullptr };
    RDGBlackboard m_blackboard{};
    RDGEventScopeStack m_eventScopes{};
    RDGPassObserverFn m_passObserver{ nullptr };
    void* m_passObserverUserData{ nullptr };
    bool m_isNotifyingPassObserver{ false };
};

template <typename InPassData, typename InSetupFn, typename InExecuteFn>
RDGPassHandle RDGBuilder::addPass(
    const gp::Name name, const RDGPassFlags flags, InSetupFn&& setupFn, InExecuteFn&& executeFn
) noexcept
{
    using ExecuteFnType = std::remove_cvref_t<InExecuteFn>;
    using PayloadType = detail::RDGPassPayload<InPassData, ExecuteFnType>;
    static_assert(gp::concepts::IsDefaultConstructible<InPassData>, "RDG pass data must be default-constructible.");
    static_assert(
        gp::concepts::IsInvocable<InSetupFn&, RDGPassBuilder&, InPassData&>,
        "RDG setup callback must be invocable as setupFn(RDGPassBuilder&, PassData&)."
    );
    static_assert(
        gp::concepts::IsInvocable<const ExecuteFnType&, const RDGPassExecutionContext&, const InPassData&>,
        "RDG execute callback must be const-invocable as executeFn(const RDGPassExecutionContext&, const PassData&)."
    );

    RDGPassNode* const pass = beginPass(name, flags, sizeof(PayloadType), alignof(PayloadType));
    if (pass == nullptr)
    {
        return RDGPassHandle::invalid();
    }

    PayloadType* const payload = ::new (pass->payload) PayloadType(std::forward<InExecuteFn>(executeFn));
    pass->passData = &payload->passData;
    pass->executeFn = &PayloadType::execute;
    if constexpr (!gp::concepts::IsTriviallyDestructible<PayloadType>)
    {
        pass->destroyPayloadFn = &PayloadType::destroy;
    }

    RDGPassBuilder passBuilder(*this, *pass);
    setupFn(passBuilder, payload->passData);
    return endPass(*pass);
}

}   // namespace gp::rdg
