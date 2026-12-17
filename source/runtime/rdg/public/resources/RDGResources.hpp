// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "concepts/Memory.hpp"
#include "containers/strings/Name.hpp"
#include "core/RDGEnums.hpp"
#include "core/RDGHandle.hpp"
#include "core/ResourceForward.hpp"
#include "CoreMinimal.hpp"
#include "RDGForward.hpp"   // IWYU pragma: export
#include "resources/BufferDesc.hpp"
#include "resources/TextureDesc.hpp"
#include "sync/SyncEnums.hpp"
#include "views/ViewDesc.hpp"
#include "views/ViewForward.hpp"

namespace gp::rdg
{

/// @brief Frame-arena-allocated virtual texture node registered during the RDG setup phase.
/// @details A node describes *what* a pass graph needs, not *where* it lives: transient nodes carry only a descriptor
///          until the compile phase leases physical memory from `RDGRenderTargetPool`, while external nodes point at
///          an already-resident RHI texture.
/// @note Not trivially destructible (`TextureDesc::aliasableFormats`); `RDGBuilder::endGraph()` runs its destructor.
struct RDGTextureNode
{
    /// @brief Interned diagnostic name supplied at registration.
    gp::Name name{};

    /// @brief Texture layout descriptor (copied from the physical texture for imported nodes).
    /// @note Stores `TextureDesc` rather than `TextureCreateDesc` so the node never retains the caller's transient
    ///       `debugName` view; the compiler rebuilds a create desc from `name`.
    rhi::resource::TextureDesc desc{};

    /// @brief Frame-local handle addressing this node.
    RDGTextureHandle handle{};

    /// @brief Ownership classification (`Transient`, `External`, or `Extracted`).
    RDGResourceLifetime lifetime{ RDGResourceLifetime::Transient };

    /// @brief Physical RHI texture (set at import for external nodes; `nullptr` until compile for transient nodes).
    rhi::resource::Texture* physicalTexture{ nullptr };

    /// @brief GPU access state the resource is in when the graph starts executing.
    rhi::sync::ResourceAccess initialAccess{ rhi::sync::ResourceAccess::Unknown };

    /// @brief GPU access state the resource must be left in after the graph (`Unknown` keeps the last used state).
    rhi::sync::ResourceAccess finalAccess{ rhi::sync::ResourceAccess::Unknown };

    /// @brief Caller-owned destination receiving the persistent pooled handle when `lifetime == Extracted`.
    RDGPooledTextureHandle* extractionTarget{ nullptr };

    /// @brief Pool lease backing `physicalTexture` for transient/extracted nodes (invalid for external nodes).
    RDGPooledTextureHandle pooledHandle{};

    /// @brief `RDGTransientAllocator` entry backing `physicalTexture` when the node is aliased on a shared heap
    ///        (`0xFFFFFFFF` otherwise; such a node has no `pooledHandle`).
    gp::UInt32 transientEntry{ 0xFFFFFFFFu };
};

/// @brief Deferred commit-size callback of `RDGBuilder::queueCommitReservedBuffer()`, evaluated at `execute()`.
/// @param[in] userData Opaque pointer given with the callback.
/// @return Byte size the reserved buffer must have committed (physically backed) when the graph starts.
using RDGReservedCommitSizeFn = gp::UInt64 (*)(void* userData) noexcept;

/// @brief Frame-arena-allocated virtual buffer node registered during the RDG setup phase.
/// @details Buffer counterpart of `RDGTextureNode`; transient nodes are backed by `RDGBufferPool` at compile time.
struct RDGBufferNode
{
    /// @brief Interned diagnostic name supplied at registration.
    gp::Name name{};

    /// @brief Buffer layout descriptor (copied from the physical buffer for imported nodes).
    rhi::resource::BufferDesc desc{};

    /// @brief Frame-local handle addressing this node.
    RDGBufferHandle handle{};

    /// @brief Ownership classification (`Transient`, `External`, or `Extracted`).
    RDGResourceLifetime lifetime{ RDGResourceLifetime::Transient };

    /// @brief Physical RHI buffer (set at import for external nodes; `nullptr` until compile for transient nodes).
    rhi::resource::Buffer* physicalBuffer{ nullptr };

    /// @brief GPU access state the resource is in when the graph starts executing.
    rhi::sync::ResourceAccess initialAccess{ rhi::sync::ResourceAccess::Unknown };

    /// @brief GPU access state the resource must be left in after the graph (`Unknown` keeps the last used state).
    rhi::sync::ResourceAccess finalAccess{ rhi::sync::ResourceAccess::Unknown };

    /// @brief Caller-owned destination receiving the persistent pooled handle when `lifetime == Extracted`.
    RDGPooledBufferHandle* extractionTarget{ nullptr };

    /// @brief Pool lease backing `physicalBuffer` for transient/extracted nodes (invalid for external nodes).
    RDGPooledBufferHandle pooledHandle{};

    /// @brief `RDGTransientAllocator` entry backing `physicalBuffer` when the node is aliased on a shared heap
    ///        (`0xFFFFFFFF` otherwise; such a node has no `pooledHandle`).
    gp::UInt32 transientEntry{ 0xFFFFFFFFu };

    /// @brief Commit size queued by `RDGBuilder::queueCommitReservedBuffer()` (used when `reservedCommitFn` is null).
    gp::UInt64 reservedCommitSize{ 0u };

    /// @brief Deferred commit-size callback; wins over `reservedCommitSize` when set.
    RDGReservedCommitSizeFn reservedCommitFn{ nullptr };

    /// @brief Opaque pointer passed to `reservedCommitFn`.
    void* reservedCommitUserData{ nullptr };

    /// @brief True once a commit was queued: it runs at the start of `execute()`, whether or not any pass survives.
    bool hasReservedCommit{ false };
};

/// @brief Frame-arena-allocated node wrapping an imported ray-tracing acceleration structure (BLAS or TLAS).
/// @note Acceleration structures are always `External` in Phase 1; build/refit passes write them in place.
struct RDGAccelStructNode
{
    /// @brief Interned diagnostic name supplied at registration.
    gp::Name name{};

    /// @brief Frame-local handle addressing this node.
    RDGAccelStructHandle handle{};

    /// @brief Ownership classification (always `External` in Phase 1).
    RDGResourceLifetime lifetime{ RDGResourceLifetime::External };

    /// @brief Physical RHI acceleration structure.
    rhi::resource::RayTracingAccelerationStructure* physicalAccelStruct{ nullptr };

    /// @brief GPU access state the structure is in when the graph starts executing.
    rhi::sync::ResourceAccess initialAccess{ rhi::sync::ResourceAccess::Unknown };

    /// @brief GPU access state the structure must be left in after the graph (`Unknown` keeps the last used state).
    rhi::sync::ResourceAccess finalAccess{ rhi::sync::ResourceAccess::Unknown };
};

/// @brief Frame-arena-allocated deferred SRV or UAV declared over an RDG texture or buffer node.
/// @details SRV and UAV handles index the same view table; `desc.isSRV()` / `desc.isUAV()` discriminates them. The
///          physical RHI view is created lazily at compile time once the parent resource is physically resolved.
struct RDGViewNode
{
    /// @brief Packed 16-byte RHI view descriptor (`ViewType` encodes SRV/UAV and buffer/texture).
    rhi::view::ViewDesc desc{};

    /// @brief Category of the parent resource node (`Texture` or `Buffer`).
    RDGResourceKind parentKind{ RDGResourceKind::Texture };

    /// @brief Frame-local index of the parent resource node inside its kind's node table.
    gp::UInt32 parentIndex{ 0u };

    /// @brief Physical SRV created at compile time; holds one reference released by `RDGBuilder::endGraph()`.
    /// @note A raw owning pointer (not a `RefCountedPtr`) keeps the node trivially destructible for arena reset.
    rhi::view::ShaderResourceView* physicalSRV{ nullptr };

    /// @brief Physical UAV created at compile time; holds one reference released by `RDGBuilder::endGraph()`.
    rhi::view::UnorderedAccessView* physicalUAV{ nullptr };
};

// Arena reset reclaims these tables without running destructors. `RDGTextureNode` is the exception: `TextureDesc`
// owns an `InlineVector` of aliasable formats, so `RDGBuilder::endGraph()` destroys texture nodes explicitly.
static_assert(gp::concepts::IsTriviallyDestructible<RDGBufferNode>, "RDGBufferNode must be arena-resettable.");
static_assert(
    gp::concepts::IsTriviallyDestructible<RDGAccelStructNode>, "RDGAccelStructNode must be arena-resettable."
);
static_assert(gp::concepts::IsTriviallyDestructible<RDGViewNode>, "RDGViewNode must be arena-resettable.");

}   // namespace gp::rdg
