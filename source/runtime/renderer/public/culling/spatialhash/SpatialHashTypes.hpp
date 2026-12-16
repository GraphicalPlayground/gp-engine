// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "builder/RDGBlackboard.hpp"
#include "core/RDGHandle.hpp"
#include "CoreMinimal.hpp"
#include "culling/SpatialHashLayouts.hpp"
#include "maths/geometry/primitives/Aabb.hpp"
#include "maths/geometry/primitives/Frustum.hpp"
#include "maths/geometry/primitives/Sphere.hpp"
#include "maths/vector/Vector3.hpp"
#include "Renderer.hpp"   // IWYU pragma: keep

namespace gp::renderer
{

class SpatialHashGrid;

/// @brief Classification of a spatial-hash item chunk (static geometry vs. dynamic/moving geometry).
enum class SpatialHashChunkKind : UInt8
{
    Static = 0u,
    Dynamic = 1u
};

/// @brief Signed 3D coordinate and level of a single cell inside the hierarchical spatial hash.
struct SpatialHashCellLoc
{
public:
    Int64 x{ 0 };       ///< Signed cell X coordinate at `level`.
    Int64 y{ 0 };       ///< Signed cell Y coordinate at `level`.
    Int64 z{ 0 };       ///< Signed cell Z coordinate at `level`.
    Int32 level{ 0 };   ///< Power-of-two cell level (`cellSize = 2^level`).

    /// @brief Exact equality comparison.
    /// @param[in] other Cell location to compare against.
    /// @return True when coordinates and level match.
    [[nodiscard]] constexpr bool operator==(const SpatialHashCellLoc& other) const noexcept
    {
        return x == other.x && y == other.y && z == other.z && level == other.level;
    }
};

/// @brief Compact 16-byte hash key identifying one `8^3` block in the hierarchical spatial hash.
struct alignas(16) SpatialHashBlockLoc
{
public:
    Int32 x{ 0 };       ///< Signed block X coordinate (`cellX >> 3`).
    Int32 y{ 0 };       ///< Signed block Y coordinate (`cellY >> 3`).
    Int32 z{ 0 };       ///< Signed block Z coordinate (`cellZ >> 3`).
    Int32 level{ 0 };   ///< Cell level of cells contained in this block (`blockSize = 2^(level + 3)`).

    /// @brief Exact equality comparison.
    /// @param[in] other Block location to compare against.
    /// @return True when coordinates and level match.
    [[nodiscard]] constexpr bool operator==(const SpatialHashBlockLoc& other) const noexcept
    {
        return x == other.x && y == other.y && z == other.z && level == other.level;
    }

    /// @brief Computes a 64-bit hash of the block coordinate and level using large odd prime multipliers.
    /// @return Mixed 64-bit hash value suitable for `gp::CompactMap`.
    [[nodiscard]] constexpr UInt64 computeHash() const noexcept
    {
        const UInt64 hx = static_cast<UInt64>(static_cast<UInt32>(x)) * 1150168907ull;
        const UInt64 hy = static_cast<UInt64>(static_cast<UInt32>(y)) * 1235029793ull;
        const UInt64 hz = static_cast<UInt64>(static_cast<UInt32>(z)) * 1282581571ull;
        const UInt64 hl = static_cast<UInt64>(static_cast<UInt32>(level)) * 1264559321ull;
        UInt64 h = hx ^ (hy + 0x9E3779B97F4A7C15ull) ^ (hz << 7u) ^ (hl >> 3u);
        h ^= h >> 33u;
        h *= 0xFF51AFD7ED558CCDull;
        h ^= h >> 33u;
        return h;
    }
};

/// @brief Hash functor for `SpatialHashBlockLoc` used by `gp::CompactMap`.
struct SpatialHashBlockLocHash
{
public:
    /// @brief Computes the hash of `loc`.
    /// @param[in] loc Block location key.
    /// @return 64-bit hash value.
    [[nodiscard]] constexpr UInt64 operator()(const SpatialHashBlockLoc& loc) const noexcept
    {
        return loc.computeHash();
    }
};

/// @brief Inclusive integer cell or block footprint at a single spatial-hash level.
struct SpatialHashFootprint
{
public:
    Int64 minX{ 0 };    ///< Minimum inclusive X coordinate.
    Int64 minY{ 0 };    ///< Minimum inclusive Y coordinate.
    Int64 minZ{ 0 };    ///< Minimum inclusive Z coordinate.
    Int64 maxX{ 0 };    ///< Maximum inclusive X coordinate.
    Int64 maxY{ 0 };    ///< Maximum inclusive Y coordinate.
    Int64 maxZ{ 0 };    ///< Maximum inclusive Z coordinate.
    Int32 level{ 0 };   ///< Spatial-hash level (`cellSize = 2^level`).
};

/// @brief Culling volume for single- or multi-view spatial-hash queries.
/// @details Supports frustum + optional bounding sphere culling, or sphere-only culling. Volumes sharing a
///          `viewGroupId` are batched together during hierarchical block traversal (e.g., VSM clipmap pages or
///          point-light cube faces).
struct SpatialHashCullingVolume
{
public:
    math::Frustum frustum{};         ///< Six inward-pointing unit planes in world space.
    math::Sphere boundingSphere{};   ///< Optional world-space bounding sphere (`radius <= 0` disables sphere test).
    UInt32 viewGroupId{ 0u };        ///< Shared batch identifier for multi-view traversal.
    UInt32 viewIndex{ 0u };          ///< Target view index within the caller's view list.
    bool useSphereOnly{ false };     ///< When true, skips `frustum` and tests `boundingSphere` only.

    /// @brief Constructs a frustum culling volume from a Reverse-Z view-projection matrix.
    /// @param[in] viewProjection Row-major world-to-clip matrix.
    /// @param[in] inViewGroupId Multi-view batch group identifier.
    /// @param[in] inViewIndex Caller view index.
    /// @return Populated `SpatialHashCullingVolume`.
    [[nodiscard]] static SpatialHashCullingVolume fromViewProjection(
        const math::Matrix4x4F& viewProjection, const UInt32 inViewGroupId = 0u, const UInt32 inViewIndex = 0u
    ) noexcept
    {
        SpatialHashCullingVolume vol{};
        // Same storage convention as `packFrustumPlanes` (InstanceCull): the planes must match the ones the
        // instance test uses, or the hash rejects instances InstanceCull would keep.
        vol.frustum = math::Frustum::fromViewProjection(viewProjection.transposed().toSimd());
        vol.boundingSphere = math::Sphere{
            math::Vector3F{ 0.0f, 0.0f, 0.0f },
            -1.0f
        };
        vol.viewGroupId = inViewGroupId;
        vol.viewIndex = inViewIndex;
        vol.useSphereOnly = false;
        return vol;
    }

    /// @brief Constructs a sphere-only culling volume.
    /// @param[in] center World-space sphere center.
    /// @param[in] radius World-space sphere radius (must be > 0).
    /// @param[in] inViewGroupId Multi-view batch group identifier.
    /// @param[in] inViewIndex Caller view index.
    /// @return Populated sphere-only `SpatialHashCullingVolume`.
    [[nodiscard]] static SpatialHashCullingVolume fromSphere(
        const math::Vector3F& center,
        const Float32 radius,
        const UInt32 inViewGroupId = 0u,
        const UInt32 inViewIndex = 0u
    ) noexcept
    {
        SpatialHashCullingVolume vol{};
        vol.boundingSphere = math::Sphere{ center, radius };
        vol.viewGroupId = inViewGroupId;
        vol.viewIndex = inViewIndex;
        vol.useSphereOnly = true;
        return vol;
    }

    /// @brief Tests whether `box` intersects this culling volume (conservative, zero false negatives).
    /// @param[in] box Axis-aligned bounding box in world space.
    /// @return True when `box` may be visible inside the volume.
    [[nodiscard]] bool intersectsBox(const math::Aabb& box) const noexcept
    {
        if (boundingSphere.radius > 0.0f)
        {
            const Float32 cx = gp::math::clamp(boundingSphere.center.x, box.min.x, box.max.x);
            const Float32 cy = gp::math::clamp(boundingSphere.center.y, box.min.y, box.max.y);
            const Float32 cz = gp::math::clamp(boundingSphere.center.z, box.min.z, box.max.z);
            const Float32 dx = cx - boundingSphere.center.x;
            const Float32 dy = cy - boundingSphere.center.y;
            const Float32 dz = cz - boundingSphere.center.z;
            if ((dx * dx + dy * dy + dz * dz) > (boundingSphere.radius * boundingSphere.radius))
            {
                return false;
            }
        }
        if (useSphereOnly)
        {
            return true;
        }
        return frustum.intersects(box);
    }

    /// @brief Packs this CPU culling volume into its 128-byte GPU layout mirror.
    /// @return Packed `SpatialHashCullingVolumeGpu`.
    [[nodiscard]] rendercore::SpatialHashCullingVolumeGpu toGpu() const noexcept
    {
        rendercore::SpatialHashCullingVolumeGpu gpu{};
        for (UInt32 p = 0u; p < math::Frustum::kPlaneCount; ++p)
        {
            gpu.frustumPlanes[p][0] = frustum.planes[p].normal.x;
            gpu.frustumPlanes[p][1] = frustum.planes[p].normal.y;
            gpu.frustumPlanes[p][2] = frustum.planes[p].normal.z;
            gpu.frustumPlanes[p][3] = frustum.planes[p].distance;
        }
        gpu.boundingSphere[0] = boundingSphere.center.x;
        gpu.boundingSphere[1] = boundingSphere.center.y;
        gpu.boundingSphere[2] = boundingSphere.center.z;
        gpu.boundingSphere[3] = boundingSphere.radius;
        gpu.viewGroupId = viewGroupId;
        gpu.viewIndex = viewIndex;
        gpu.flags = useSphereOnly ? rendercore::kSpatialHashVolumeFlagSphereOnly : 0u;
        gpu.reserved = 0u;
        return gpu;
    }
};

/// @brief Configuration descriptor for `SpatialHashGrid`.
struct SpatialHashGridDesc
{
public:
    Float32 minCellSize{ 4.0f };              ///< Minimum cell edge length (snapped up to power-of-two `2^minLevel`).
    Float32 maxCellSize{ 4096.0f };           ///< Maximum cell edge length (snapped up to power-of-two `2^maxLevel`).
    UInt32 initialStaticCapacity{ 16384u };   ///< Initial static instance-ID span capacity (auto-grows).
    UInt32 initialDynamicCapacity{ 4096u };   ///< Initial dynamic instance-ID span capacity (auto-grows).
};

/// @brief Telemetry counters exposed to EditorUI, CLI, and unit tests.
struct SpatialHashStats
{
public:
    bool isEnabled{ false };                 ///< True when `r.Culling.SpatialHash` is active this frame.
    UInt32 totalInstances{ 0u };             ///< Total tracked instances (hashed + unhashed).
    UInt32 hashedInstances{ 0u };            ///< Instances placed in spatial-hash cells.
    UInt32 unhashedInstances{ 0u };          ///< Huge or non-cullable instances in the unhashed fallback list.
    UInt32 activeBlockCount{ 0u };           ///< Number of occupied `8^3` blocks in `CompactMap`.
    UInt32 activeCellCount{ 0u };            ///< Number of non-empty cells across all blocks.
    UInt32 staticChunkCount{ 0u };           ///< Number of active static 64-instance chunks.
    UInt32 dynamicChunkCount{ 0u };          ///< Number of active dynamic 64-instance chunks.
    UInt32 lastIncrementalUpdates{ 0u };     ///< Dirty bounds records processed in the last `onSceneUpdate`.
    UInt32 lastFullRebuilds{ 0u };           ///< Cumulative full-rebuild count (first sync or scene reset).
    UInt32 lastQueryBlocksTested{ 0u };      ///< Blocks tested during the most recent query.
    UInt32 lastQueryBlocksCulled{ 0u };      ///< Blocks rejected before cell traversal in the most recent query.
    UInt32 lastQueryVsmPagesSkipped{ 0u };   ///< Dirty VSM pages skipped because zero blocks intersected them.
};

/// @brief Per-frame RDG blackboard contract published by `SceneCullingExtension::preRender`.
struct SpatialHashFrameData
{
    GP_RDG_BLACKBOARD_STRUCT(SpatialHashFrameData);

public:
    gp::rdg::RDGBufferHandle cellBlockBuffer{};          ///< `StructuredBuffer<SpatialHashCellBlock>`
    gp::rdg::RDGBufferHandle cellHeaderBuffer{};         ///< `StructuredBuffer<SpatialHashCellHeader>`
    gp::rdg::RDGBufferHandle cellItemChunkBuffer{};      ///< `StructuredBuffer<SpatialHashItemChunk>`
    gp::rdg::RDGBufferHandle instanceIdListBuffer{};     ///< `StructuredBuffer<uint>` (draw slots)
    gp::rdg::RDGBufferHandle unhashedInstanceBuffer{};   ///< `StructuredBuffer<uint>` (fallback draw slots)
    gp::rdg::RDGBufferHandle candidateInstances{};       ///< `RWStructuredBuffer<uint>` (surviving draw slots)
    gp::rdg::RDGBufferHandle candidateCount{};           ///< `RWStructuredBuffer<uint>` (`[0]` surviving count)
    gp::rdg::RDGBufferHandle candidateMask{};            ///< `RWStructuredBuffer<uint>` (bit per surviving draw slot)
    UInt32 blockCount{ 0u };                             ///< Active block count in `cellBlockBuffer`.
    UInt32 cellHeaderCount{ 0u };                        ///< Total cell headers in `cellHeaderBuffer`.
    UInt32 itemChunkCount{ 0u };                         ///< Total item chunks in `cellItemChunkBuffer`.
    UInt32 instanceIdCount{ 0u };                        ///< Total entries in `instanceIdListBuffer`.
    UInt32 unhashedInstanceCount{ 0u };                  ///< Total entries in `unhashedInstanceBuffer`.
    UInt32 candidateCapacity{ 0u };                      ///< Capacity of `candidateInstances`.
    UInt32 candidateMaskWordCount{ 0u };                 ///< 32-bit words in `candidateMask` (covers every draw slot).
    bool isEnabled{ false };                             ///< True when spatial-hash culling is active this frame.
    const SpatialHashGrid* grid{ nullptr };              ///< Read-only CPU grid for VSM/view-group queries.
};

}   // namespace gp::renderer
