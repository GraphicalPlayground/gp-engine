// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "commands/CommandEnums.hpp"
#include "containers/strings/Name.hpp"
#include "core/ExclusiveDepthStencil.hpp"
#include "core/RDGEnums.hpp"
#include "core/RDGHandle.hpp"
#include "CoreMinimal.hpp"
#include "RDGBase.hpp"
#include "RDGForward.hpp"   // IWYU pragma: export
#include "resources/BufferDesc.hpp"
#include "resources/TextureDesc.hpp"
#include "shaders/RDGShaderParameterTable.hpp"
#include "sync/SyncEnums.hpp"
#include "sync/TransitionDesc.hpp"
#include "views/ViewDesc.hpp"

namespace gp::rdg
{

/// @brief Scoped declaration interface handed to a pass's setup callback by `RDGBuilder::addPass()`.
/// @details Every method records a declarative `RDGResourceAccessEdge` on the pass being set up; no GPU work and no
///          barrier is issued here. Declarations are validated eagerly so a misuse fails at the call site rather than
///          deep inside the compiler:
///          - Read edges must use read-only accesses; write edges must include a writable access.
///          - A read and a write (or two different writes) of overlapping subresources of the same resource in one pass
///            are rejected: a pass sees one state per subresource, and a hazard inside a pass cannot be barriered.
///          - Repeated reads of the same range merge their accesses; repeated identical writes collapse to one edge.
///          A rejected declaration fires `GP_CHECKF`, returns `false`, and flags the pass with `hasValidationError`.
/// @note Only valid inside the setup callback; the builder must not be stored or used after `addPass()` returns.
class GP_RDG_API RDGPassBuilder final
{
public:
    RDGPassBuilder(const RDGPassBuilder&) = delete;
    RDGPassBuilder& operator=(const RDGPassBuilder&) = delete;
    RDGPassBuilder(RDGPassBuilder&&) = delete;
    RDGPassBuilder& operator=(RDGPassBuilder&&) = delete;

public:
    /// @section Resource Creation (forwarded to `RDGBuilder`)

    /// @brief Declares a transient texture owned by the graph.
    /// @param[in] name Interned diagnostic name.
    /// @param[in] desc Texture layout descriptor.
    /// @return Valid handle, or invalid on arena exhaustion.
    [[nodiscard]] RDGTextureHandle createTexture(gp::Name name, const rhi::resource::TextureDesc& desc) noexcept;

    /// @brief Declares a transient buffer owned by the graph.
    /// @param[in] name Interned diagnostic name.
    /// @param[in] desc Buffer layout descriptor.
    /// @return Valid handle, or invalid on arena exhaustion.
    [[nodiscard]] RDGBufferHandle createBuffer(gp::Name name, const rhi::resource::BufferDesc& desc) noexcept;

    /// @brief Declares a deferred texture SRV.
    /// @param[in] texture Texture handle from the active graph.
    /// @param[in] desc View descriptor; must satisfy `isTexture() && isSRV()`.
    /// @return Valid SRV handle, or invalid on failure.
    [[nodiscard]] RDGSRVHandle createSRV(RDGTextureHandle texture, const rhi::view::ViewDesc& desc) noexcept;

    /// @brief Declares a deferred buffer SRV.
    /// @param[in] buffer Buffer handle from the active graph.
    /// @param[in] desc View descriptor; must satisfy `isBuffer() && isSRV()`.
    /// @return Valid SRV handle, or invalid on failure.
    [[nodiscard]] RDGSRVHandle createSRV(RDGBufferHandle buffer, const rhi::view::ViewDesc& desc) noexcept;

    /// @brief Declares a deferred texture UAV.
    /// @param[in] texture Texture handle from the active graph.
    /// @param[in] desc View descriptor; must satisfy `isTexture() && isUAV()`.
    /// @return Valid UAV handle, or invalid on failure.
    [[nodiscard]] RDGUAVHandle createUAV(RDGTextureHandle texture, const rhi::view::ViewDesc& desc) noexcept;

    /// @brief Declares a deferred buffer UAV.
    /// @param[in] buffer Buffer handle from the active graph.
    /// @param[in] desc View descriptor; must satisfy `isBuffer() && isUAV()`.
    /// @return Valid UAV handle, or invalid on failure.
    [[nodiscard]] RDGUAVHandle createUAV(RDGBufferHandle buffer, const rhi::view::ViewDesc& desc) noexcept;

    /// @section Texture Edges

    /// @brief Declares a read-only texture access (SRV sampling, copy source, depth read, ...).
    /// @param[in] texture Texture handle from the active graph.
    /// @param[in] access Read-only access state; must be a subset of `ResourceAccess::ReadOnlyMask`.
    /// @param[in] range Subresource range read by the pass (defaults to the whole resource).
    /// @return True if the edge was recorded or merged, false if rejected.
    bool readTexture(
        RDGTextureHandle texture,
        rhi::sync::ResourceAccess access = rhi::sync::ResourceAccess::SRVGraphicsPixel,
        rhi::sync::SubresourceRange range = {}
    ) noexcept;

    /// @brief Declares a writable texture access (UAV, copy destination, ...).
    /// @param[in] texture Texture handle from the active graph.
    /// @param[in] access Access state intersecting `ResourceAccess::WritableMask`.
    /// @param[in] range Subresource range written by the pass (defaults to the whole resource).
    /// @return True if the edge was recorded or collapsed, false if rejected.
    bool writeTexture(
        RDGTextureHandle texture,
        rhi::sync::ResourceAccess access = rhi::sync::ResourceAccess::UAVCompute,
        rhi::sync::SubresourceRange range = {}
    ) noexcept;

    /// @brief Binds `texture` as color attachment `slotIndex` of the pass's hardware render pass.
    /// @details Records an `RTV` write edge (plus a `ResolveDst` write edge on `resolveTarget` when valid) and fills
    ///          `renderPassInfo.colorRenderTargets[slotIndex]` with the packed load/store actions, mip, and slice.
    /// @note Requires `RDGPassFlags::Raster`; each slot may be bound once per pass.
    /// @param[in] slotIndex Color attachment slot in `[0, rhi::kMaxSimultaneousRenderTargets)`.
    /// @param[in] texture Color texture handle from the active graph.
    /// @param[in] loadAction Pass-entry load policy.
    /// @param[in] storeAction Pass-exit store policy.
    /// @param[in] mipIndex Target mip level.
    /// @param[in] arraySlice Target array slice, or `0xFFFFFFFF` for all slices.
    /// @param[in] resolveTarget Optional MSAA resolve destination.
    /// @return True if the attachment was bound, false if rejected.
    bool writeRenderTarget(
        gp::UInt32 slotIndex,
        RDGTextureHandle texture,
        rhi::command::RenderTargetLoadAction loadAction,
        rhi::command::RenderTargetStoreAction storeAction,
        gp::UInt32 mipIndex = 0u,
        gp::UInt32 arraySlice = 0xFFFFFFFFu,
        RDGTextureHandle resolveTarget = {}
    ) noexcept;

    /// @brief Binds `depthTexture` as the depth-stencil attachment of the pass's hardware render pass.
    /// @details Emits per-plane edges derived from `access`: writable planes become `DSVRead | DSVWrite` write edges,
    ///          read-only planes become `DSVRead` read edges, and `Nop` planes emit nothing. The stencil plane is
    ///          skipped for formats without stencil.
    /// @note Requires `RDGPassFlags::Raster`; at most one depth-stencil attachment per pass.
    /// @param[in] depthTexture Depth(-stencil) texture handle from the active graph.
    /// @param[in] depthLoad Depth-plane load policy.
    /// @param[in] depthStore Depth-plane store policy.
    /// @param[in] stencilLoad Stencil-plane load policy.
    /// @param[in] stencilStore Stencil-plane store policy.
    /// @param[in] access Exclusive per-plane read/write mode; must use at least one plane.
    /// @return True if the attachment was bound, false if rejected.
    bool writeDepthStencil(
        RDGTextureHandle depthTexture,
        rhi::command::RenderTargetLoadAction depthLoad,
        rhi::command::RenderTargetStoreAction depthStore,
        rhi::command::RenderTargetLoadAction stencilLoad = rhi::command::RenderTargetLoadAction::NoAction,
        rhi::command::RenderTargetStoreAction stencilStore = rhi::command::RenderTargetStoreAction::NoAction,
        rhi::resource::ExclusiveDepthStencil access = rhi::resource::ExclusiveDepthStencil::kDepthWriteStencilWrite
    ) noexcept;

    /// @section Buffer & Acceleration Structure Edges

    /// @brief Declares a read-only buffer access.
    /// @param[in] buffer Buffer handle from the active graph.
    /// @param[in] access Read-only access state; must be a subset of `ResourceAccess::ReadOnlyMask`.
    /// @return True if the edge was recorded or merged, false if rejected.
    bool readBuffer(RDGBufferHandle buffer, rhi::sync::ResourceAccess access) noexcept;

    /// @brief Declares a writable buffer access.
    /// @param[in] buffer Buffer handle from the active graph.
    /// @param[in] access Access state intersecting `ResourceAccess::WritableMask`.
    /// @return True if the edge was recorded or collapsed, false if rejected.
    bool writeBuffer(RDGBufferHandle buffer, rhi::sync::ResourceAccess access) noexcept;

    /// @brief Declares `buffer` as the argument source of indirect draws or dispatches.
    /// @param[in] buffer Buffer handle from the active graph.
    /// @return True if the edge was recorded or merged, false if rejected.
    bool useIndirectArgsBuffer(RDGBufferHandle buffer) noexcept;

    /// @section View Edges

    /// @brief Declares a read-only access to the resource behind `srv`, limited to the subresources the view covers.
    /// @details A buffer SRV reads the whole buffer. A texture SRV reads one mip when it covers exactly one mip and one
    ///          array slice when it covers exactly one slice; any wider range declares every mip or slice of that axis.
    /// @param[in] srv SRV handle from the active graph.
    /// @param[in] access Read-only access state (`SRVCompute`, `SRVGraphics`, ...).
    /// @return True if the edge was recorded or merged, false if rejected.
    bool readSRV(RDGSRVHandle srv, rhi::sync::ResourceAccess access) noexcept;

    /// @brief Declares a writable access to the resource behind `uav`, limited to the subresources the view covers.
    /// @details A buffer UAV writes the whole buffer; a texture UAV writes its single mip (and its slice when it covers
    ///          exactly one array slice).
    /// @param[in] uav UAV handle from the active graph.
    /// @param[in] access Writable access state (`UAVCompute`, `UAVGraphics`).
    /// @return True if the edge was recorded or collapsed, false if rejected.
    bool writeUAV(RDGUAVHandle uav, rhi::sync::ResourceAccess access) noexcept;

    /// @section Shader Parameter Edges

    /// @brief Declares the edge of every resource member of a shader parameter struct.
    /// @details One declaration drives both the graph and the bindings: SRV and texture members become read edges, UAV
    ///          members write edges, with `SRVCompute` / `UAVCompute` in `Compute` / `AsyncCompute` passes and
    ///          `SRVGraphics` / `UAVGraphics` otherwise. Constants and samplers declare nothing.
    ///
    ///          With `shaderBindings`, a member whose name the shader does not expose is unused: it declares no edge
    ///          and may stay null, so the compiler's dead-binding stripping also trims the graph. Every member the
    ///          shader does use is required: a null handle or sampler, or an SRV/UAV over the wrong resource kind for
    ///          its `GP_*` macro, rejects the pass. `RDGNullParameterPolicy::Skip` relaxes the null rule for a pass
    ///          that keeps its place in the graph but records no dispatch this frame.
    /// @tparam InParams Struct declared with `GP_BEGIN_SHADER_PARAMS`.
    /// @param[in] params Struct instance whose handles were created in the active graph.
    /// @param[in] shaderBindings Binding table of the shader the pass dispatches, or `nullptr` to treat every member
    ///            as used.
    /// @param[in] nullPolicy Whether a null member the shader uses rejects the pass or is skipped.
    /// @return True if every edge was recorded; false if any member was rejected.
    template <IsShaderParameterStruct InParams>
    bool declareShaderParameters(
        const InParams& params,
        const RDGShaderBindingTable* const shaderBindings = nullptr,
        const RDGNullParameterPolicy nullPolicy = RDGNullParameterPolicy::Reject
    ) noexcept
    {
        return declareShaderParameterTable(InParams::getShaderParameterTable(), &params, shaderBindings, nullPolicy);
    }

    /// @section Pass Queries

    /// @brief Returns the flags the pass being set up was added with.
    /// @return Execution domain and scheduling flags.
    [[nodiscard]] RDGPassFlags getPassFlags() const noexcept;

    /// @brief Declares a `BVHRead` access (ray dispatch / inline ray query).
    /// @param[in] bvh Acceleration structure handle from the active graph.
    /// @return True if the edge was recorded or merged, false if rejected.
    bool readAccelerationStructure(RDGAccelStructHandle bvh) noexcept;

    /// @brief Declares a `BVHWrite` access (BLAS/TLAS build or refit).
    /// @param[in] bvh Acceleration structure handle from the active graph.
    /// @return True if the edge was recorded or collapsed, false if rejected.
    bool writeAccelerationStructure(RDGAccelStructHandle bvh) noexcept;

private:
    friend class RDGBuilder;

    /// @brief Binds the builder to the graph and the pass currently being set up.
    /// @param[in,out] builder Owning graph builder.
    /// @param[in,out] pass Pass node being set up; stays address-stable for the whole setup callback.
    RDGPassBuilder(RDGBuilder& builder, RDGPassNode& pass) noexcept
        : m_builder(builder)
        , m_pass(pass)
    {}

    /// @brief Validates and records one edge, merging duplicates and rejecting intra-pass hazards.
    /// @param[in] edge Fully populated edge.
    /// @param[in] isWrite True to record into the write list, false for the read list.
    /// @return True if recorded or merged, false if rejected.
    bool addEdge(const RDGResourceAccessEdge& edge, bool isWrite) noexcept;

    /// @brief Type-erased body of `declareShaderParameters()`.
    /// @param[in] table Member table of the struct.
    /// @param[in] params Pointer to the struct instance described by `table`.
    /// @param[in] shaderBindings Binding table of the dispatched shader, or `nullptr`.
    /// @param[in] nullPolicy Whether a null member the shader uses rejects the pass or is skipped.
    /// @return True if every edge was recorded.
    bool declareShaderParameterTable(
        RDGShaderParameterTable table,
        const void* params,
        const RDGShaderBindingTable* shaderBindings,
        RDGNullParameterPolicy nullPolicy
    ) noexcept;

    /// @brief Flags the pass as invalid and returns `false` (shared rejection path).
    /// @return Always false.
    bool reject() noexcept;

private:
    RDGBuilder& m_builder;
    RDGPassNode& m_pass;
};

}   // namespace gp::rdg
