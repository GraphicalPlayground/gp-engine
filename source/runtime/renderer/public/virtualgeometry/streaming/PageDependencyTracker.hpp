// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"      // IWYU pragma: keep
#include "containers/maps/Map.hpp"
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "geometry/ClusterPage.hpp"
#include "geometry/ClusterPageDependencies.hpp"
#include "Renderer.hpp"
#include "virtualgeometry/streaming/GeometryPagePool.hpp"

namespace gp::renderer
{

/// @brief Cooked dependency tables of one paged mesh, as views into its `ClusterPages` chunk.
/// @details All views are optional. Without `ranges`, pages have no dependencies (no install gate, no eviction pin);
///          without `fixups`, group loaded bits are not tracked (`isGroupLoaded` always returns false).
struct PageDependencyDesc
{
public:
    gp::ConstVectorView<rendercore::ClusterPageDependencyRange> ranges{};   ///< `[pageCount]` or empty.
    gp::ConstVectorView<UInt32> pages{};   ///< Flat local page indices referenced by `ranges`.
    gp::ConstVectorView<rendercore::ClusterPageFixupEntry> fixups{};   ///< Per-cluster `(pageIndex, groupIndex)`.
};

/// @brief CPU bookkeeping of page dependencies and per-group loaded bits for virtual geometry streaming.
/// @details Answers three questions for `PageStreamingManager`, all in virtual page IDs:
///          1. **Install gate:** which parent pages must be resident before a page may be installed
///             (`getParentDependencies`). Parent edges always point at strictly lower local page indices, so the gate
///             can never deadlock on a cycle; `registerMesh` rejects tables that break this rule.
///          2. **Group loaded bit:** a group split across pages is *loaded* only while every page holding one of its
///             parts is resident. The bit is set when the last part becomes resident (`onPageResident`) and cleared
///             as soon as any part is released (`onPageReleased`), so a partially resident group never draws.
///          3. **Priority propagation:** `addRequest` gives every parent page `priority + 1` (recursively) and every
///             sibling part page `priority`, so parents always stream before the children that need them.
/// @note Not thread-safe: owned and driven by the render thread together with `GeometryPagePool`.
class GP_RENDERER_API PageDependencyTracker final
{
public:
    /// @brief Sizes the virtual-page-to-mesh lookup.
    /// @param[in] maxVirtualPages Residency table capacity of the matching `GeometryPagePool`.
    explicit PageDependencyTracker(UInt32 maxVirtualPages) noexcept;

    /// @brief Copies and validates the dependency tables of a registered mesh.
    /// @param[in] range Virtual page range returned by `GeometryPagePool::registerMeshPages`.
    /// @param[in] desc Cooked dependency tables (local page indices).
    /// @return False, recording nothing, if `range` is invalid or the tables are malformed (out-of-range page,
    ///         parent not strictly coarser, self-dependency).
    [[nodiscard]] bool registerMesh(const VirtualPageRange& range, const PageDependencyDesc& desc) noexcept;

    /// @brief Drops all bookkeeping of a mesh.
    /// @param[in] range Range passed to `registerMesh`.
    void unregisterMesh(const VirtualPageRange& range) noexcept;

    /// @brief Returns the parent pages of `virtualPageId` (virtual IDs), empty if it has none or is unknown.
    /// @param[in] virtualPageId Page to query.
    /// @return View valid until the owning mesh is unregistered.
    [[nodiscard]] gp::ConstVectorView<UInt32> getParentDependencies(UInt32 virtualPageId) const noexcept;

    /// @brief Returns the sibling part pages of `virtualPageId` (virtual IDs), empty if it has none or is unknown.
    /// @param[in] virtualPageId Page to query.
    /// @return View valid until the owning mesh is unregistered.
    [[nodiscard]] gp::ConstVectorView<UInt32> getPartDependencies(UInt32 virtualPageId) const noexcept;

    /// @brief Records that `virtualPageId` became resident; sets the loaded bit of each group it completes.
    /// @param[in] virtualPageId Page whose upload retired. Repeated calls are ignored.
    void onPageResident(UInt32 virtualPageId) noexcept;

    /// @brief Records that `virtualPageId` left the pool; clears the loaded bit of every group it holds a part of.
    /// @param[in] virtualPageId Evicted or freed page. Ignored if it was not resident.
    void onPageReleased(UInt32 virtualPageId) noexcept;

    /// @brief Reports whether every part of a group is resident.
    /// @param[in] baseVirtualPageId Mesh's `VirtualPageRange::baseVirtualPageId`.
    /// @param[in] groupIndex Group index in the mesh's `ClusterDag`.
    /// @return True iff the group has at least one part and all its part pages are resident.
    [[nodiscard]] bool isGroupLoaded(UInt32 baseVirtualPageId, UInt32 groupIndex) const noexcept;

    /// @brief Adds one streaming request and propagates its priority to the pages it depends on.
    /// @details Each touched page keeps the maximum priority it was given. Parents get `priority + 1` recursively
    ///          (saturating), sibling parts get `priority` and then propagate to their own parents. Recursion depth is
    ///          bounded by the DAG depth because parent edges strictly decrease the local page index.
    /// @param[in] virtualPageId Requested page.
    /// @param[in] priority Request priority (higher streams first).
    /// @param[in,out] inOutPriorities Accumulated `virtualPageId -> priority` map for this frame.
    void addRequest(UInt32 virtualPageId, UInt32 priority, gp::Map<UInt32, UInt32>& inOutPriorities) const noexcept;

private:
    /// @brief Dependency tables and group state of one registered mesh (local page and group indices).
    struct MeshDependencies
    {
        UInt32 baseVirtualPageId{ rendercore::kInvalidVirtualPageId };
        UInt32 pageCount{ 0u };
        gp::Vector<rendercore::ClusterPageDependencyRange> ranges{};   ///< Empty when the mesh has no dependencies.
        gp::Vector<UInt32> dependencyVirtualPages{};   ///< `PageDependencyDesc::pages` rebased to virtual IDs.
        gp::Vector<UInt32> pageGroupOffsets{};         ///< `[pageCount + 1]` prefix offsets into `pageGroups`.
        gp::Vector<UInt32> pageGroups{};               ///< Groups holding at least one cluster in each page.
        gp::Vector<UInt32> groupPartCount{};           ///< Pages holding parts of each group.
        gp::Vector<UInt32> groupResidentParts{};       ///< Resident pages among `groupPartCount`.
        gp::Vector<UInt8> pageResident{};              ///< 1 while the page is resident.
    };

    /// @brief Finds the mesh owning `virtualPageId`.
    /// @param[in] virtualPageId Page to look up.
    /// @param[out] outLocalPage Receives the page index inside the mesh.
    /// @return Owning mesh, or nullptr if the page is not registered with this tracker.
    [[nodiscard]] const MeshDependencies* findMesh(UInt32 virtualPageId, UInt32& outLocalPage) const noexcept;

    /// @brief Mutable overload of `findMesh`.
    [[nodiscard]] MeshDependencies* findMesh(UInt32 virtualPageId, UInt32& outLocalPage) noexcept;

    /// @brief Raises `virtualPageId` to `priority`, then its parents to `priority + 1`, recursively.
    void raiseWithParents(
        UInt32 virtualPageId, UInt32 priority, gp::Map<UInt32, UInt32>& inOutPriorities
    ) const noexcept;

    gp::Map<UInt32, MeshDependencies> m_meshes{};   ///< Keyed by `baseVirtualPageId`.
    gp::Vector<UInt32> m_pageMeshBase{};            ///< Per virtual page: owning mesh base, or invalid.
};

}   // namespace gp::renderer
