// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "maths/vector/Vector3.hpp"
#include "templates/Enums.hpp"
#include "templates/NumericLimits.hpp"
#include <cmath>
#include <cstddef>
#include <type_traits>

namespace gp::rendercore
{

/// @brief Recommended maximum clusters per partitioned DAG group (`CK-1001` / `CK-1003` target fan-in 4..8, upper cap
/// 32).
inline constexpr UInt32 kMaxClustersPerGroup = 32u;

/// @brief Recommended BVH branching factor for `ClusterHierarchyNode` traversal (`RND-1004`).
inline constexpr UInt32 kClusterHierarchyBranchingFactor = 4u;

/// @brief Sentinel geometric error assigned to root cluster groups so `projectedParentError > threshold` always holds.
inline constexpr Float32 kClusterDagInfiniteError = gp::NumericLimits<Float32>::max();

/// @brief Bit widths and masks for 32-bit cluster-local quantized positions (`11-11-10` bits: X[0..10], Y[11..21],
/// Z[22..31]).
inline constexpr UInt32 kClusterPosBitsX = 11u;
inline constexpr UInt32 kClusterPosBitsY = 11u;
inline constexpr UInt32 kClusterPosBitsZ = 10u;
inline constexpr UInt32 kClusterPosShiftY = kClusterPosBitsX;
inline constexpr UInt32 kClusterPosShiftZ = kClusterPosBitsX + kClusterPosBitsY;
inline constexpr UInt32 kClusterPosMaxX = (1u << kClusterPosBitsX) - 1u;   ///< 2047u.
inline constexpr UInt32 kClusterPosMaxY = (1u << kClusterPosBitsY) - 1u;   ///< 2047u.
inline constexpr UInt32 kClusterPosMaxZ = (1u << kClusterPosBitsZ) - 1u;   ///< 1023u.

/// @brief Bitmask flags for `ClusterHierarchyNode::flags` (`GP_CLUSTER_NODE_FLAG_*` in `RenderCoreLayouts.hlsli`).
enum class ClusterHierarchyNodeFlags : UInt16
{
    None = 0u,         ///< Internal BVH node whose `childOffset`/`childCount` index `ClusterHierarchyNode`s.
    Leaf = 1u << 0u,   ///< Leaf BVH node whose `childOffset`/`childCount` index `ClusterGroup`s.
};

/// @brief One partitioned group of sibling clusters sharing a single LOD cut boundary (48 bytes, three `float4` loads).
/// @details Every cluster inside a `ClusterGroup` is simplified jointly during `CK-1003` while locking the group's
/// outer
///          border vertices. Storing the parent group's conservative bounding sphere (`parentBoundsCenter`,
///          `parentBoundsRadius`) and monotonic `parentError` directly on the group ensures every child evaluates the
///          exact same binary LOD cut predicate (`projectedClusterError <= threshold && projectedParentError >
///          threshold`), mathematically guaranteeing zero cracks across LOD boundaries.
struct ClusterGroup
{
public:
    math::Vector3<Float32> boundsCenter{ 0.0f };         ///< Conservative bounding sphere center of this group.
    Float32 boundsRadius{ 0.0f };                        ///< Conservative bounding sphere radius of this group.
    math::Vector3<Float32> parentBoundsCenter{ 0.0f };   ///< Conservative bounding sphere center of the parent group.
    Float32 parentBoundsRadius{ 0.0f };                  ///< Conservative bounding sphere radius of the parent group.
    Float32 clusterError{ 0.0f };                        ///< Monotonic geometric error of this group (0 for leaves).
    Float32 parentError{ kClusterDagInfiniteError };     ///< Monotonic parent geometric error (`FLT_MAX` for root).
    UInt32 firstCluster{ 0u };                           ///< First cluster index in the DAG's flat `Meshlet` array.
    UInt16 clusterCount{ 0u };                           ///< Number of contiguous clusters in this group.
    UInt16 lodLevel{ 0u };                               ///< DAG level (0 = finest leaf level, increases toward root).
};

/// @brief BVH node for GPU Cluster DAG traversal (32 bytes, two `float4` loads, 2 per 64-byte cache line).
/// @details `boundsCenter`/`boundsRadius` conservatively enclose all descendant clusters for frustum and Two-Pass Hi-Z
///          culling. `maxParentError` is the conservative maximum `parentError` across the subtree (prunes subtrees
///          already superseded by a coarser LOD), and `minClusterError` is the conservative minimum `clusterError`
///          across the subtree. Internal nodes (`Leaf` clear) index contiguous child `ClusterHierarchyNode`s; leaf
///          nodes
///          (`Leaf` set) index contiguous `ClusterGroup`s.
struct ClusterHierarchyNode
{
public:
    math::Vector3<Float32> boundsCenter{ 0.0f };          ///< Conservative subtree bounding sphere center.
    Float32 boundsRadius{ 0.0f };                         ///< Conservative subtree bounding sphere radius.
    Float32 maxParentError{ kClusterDagInfiniteError };   ///< Upper bound of `parentError` in this subtree.
    Float32 minClusterError{ 0.0f };                      ///< Lower bound of `clusterError` in this subtree.
    UInt32 childOffset{ 0u };                             ///< First child node index, or first `ClusterGroup` index.
    UInt16 childCount{ 0u };                              ///< Number of contiguous children (nodes or groups).
    ClusterHierarchyNodeFlags flags{ ClusterHierarchyNodeFlags::None };   ///< Internal vs leaf node indicator.
};

/// @brief Header of a serialized `ClusterDag` chunk (32 bytes, trivially copyable, CPU/GPU-compatible).
struct ClusterDagHeader
{
public:
    UInt32 nodeCount{ 0u };        ///< Total `ClusterHierarchyNode` entries.
    UInt32 groupCount{ 0u };       ///< Total `ClusterGroup` entries.
    UInt32 clusterCount{ 0u };     ///< Total `Meshlet` entries across all DAG levels.
    UInt32 maxLodLevel{ 0u };      ///< Highest `ClusterGroup::lodLevel` (root level).
    UInt32 rootNodeIndex{ 0u };    ///< Index of the root `ClusterHierarchyNode` (typically 0).
    UInt32 rootGroupIndex{ 0u };   ///< Index of the root `ClusterGroup`.
    UInt32 flags{ 0u };            ///< Reserved format flags (0).
    UInt32 reserved{ 0u };         ///< Reserved padding (0).
};

/// @brief Uniform quantization frame for cluster-local vertex positions (16 bytes, one `float4` load).
/// @details Reconstructed local position is `origin + float3(qx, qy, qz) * stepSize`. Using a uniform `stepSize`
///          (typically a power-of-two global mesh quantum) with `origin` snapped to integer multiples of `stepSize`
///          guarantees bit-identical border vertex reconstruction across adjacent clusters.
struct ClusterPositionQuantization
{
public:
    math::Vector3<Float32> origin{ 0.0f };   ///< Quantized local-space origin (AABB min, snapped to grid if shared).
    Float32 stepSize{ 0.0f };   ///< Uniform quantization step size in mesh-local units (0 for degenerate point).
};

/// @brief One cluster-local quantized vertex position packed into 32 bits (`11-11-10`, 4 bytes = 3x smaller than
/// `Float32x3`).
struct QuantizedClusterPosition
{
public:
    UInt32 packed{ 0u };   ///< Bits [0..10]: X (0..2047), [11..21]: Y (0..2047), [22..31]: Z (0..1023).
};

/// @brief Computes a conservative monotonic parent geometric error: `max(simplificationError, maxChildError)`.
/// @param[in] simplificationError Measured geometric error introduced when simplifying the group.
/// @param[in] maxChildError Maximum `clusterError` across all child clusters merged into this parent.
/// @return Non-negative error guaranteed `>= max(simplificationError, maxChildError)`.
[[nodiscard]] constexpr Float32
    makeMonotonicParentError(const Float32 simplificationError, const Float32 maxChildError) noexcept
{
    const Float32 clampedSimp = (simplificationError > 0.0f) ? simplificationError : 0.0f;
    const Float32 clampedChild = (maxChildError > 0.0f) ? maxChildError : 0.0f;
    return (clampedSimp >= clampedChild) ? clampedSimp : clampedChild;
}

/// @brief Reports whether a `ClusterGroup` satisfies the conservative monotonic error invariant.
/// @param[in] group Group to validate.
/// @return True iff `group.clusterError >= 0.0f` and `group.parentError >= group.clusterError`.
[[nodiscard]] constexpr bool isClusterErrorMonotonic(const ClusterGroup& group) noexcept
{
    return (group.clusterError >= 0.0f) && (group.parentError >= group.clusterError);
}

/// @brief Projects a mesh-space geometric error onto screen pixels for LOD cut evaluation.
/// @details Mirrors `computeProjectedClusterError` in `RenderCoreLayouts.hlsli`. `projScale` is typically
///          `0.5f * viewportHeight / tan(0.5f * fovY)` (i.e. `0.5f * viewportHeight * projection[1][1]`).
///          When `distance <= 0.0f` (camera inside or on the bounding sphere), returns `kClusterDagInfiniteError`
///          when `error > 0.0f` so the finest LOD is selected conservatively.
/// @param[in] error Mesh-space geometric error (`clusterError` or `parentError`).
/// @param[in] distance Distance from camera to the closest point on the bounding sphere (`max(dist - radius, 0)`).
/// @param[in] projScale Perspective pixel projection scale (`0.5 * H * P[1][1]`).
/// @return Projected screen-space error in pixels.
[[nodiscard]] constexpr Float32
    computeProjectedClusterError(const Float32 error, const Float32 distance, const Float32 projScale) noexcept
{
    if (error <= 0.0f)
    {
        return 0.0f;
    }
    if (error >= kClusterDagInfiniteError || distance <= 1e-6f)
    {
        return kClusterDagInfiniteError;
    }
    return (error * projScale) / distance;
}

/// @brief Computes a uniform `ClusterPositionQuantization` covering `[aabbMin, aabbMax]` within `11-11-10` bit range.
/// @param[in] aabbMin Minimum corner of the cluster's local-space AABB.
/// @param[in] aabbMax Maximum corner of the cluster's local-space AABB.
/// @return Quantization origin and uniform step size covering all three axes without overflow.
[[nodiscard]] inline ClusterPositionQuantization computeClusterPositionQuantization(
    const math::Vector3<Float32>& aabbMin, const math::Vector3<Float32>& aabbMax
) noexcept
{
    ClusterPositionQuantization quant{};
    quant.origin = aabbMin;

    const Float32 extX = (aabbMax.x > aabbMin.x) ? (aabbMax.x - aabbMin.x) : 0.0f;
    const Float32 extY = (aabbMax.y > aabbMin.y) ? (aabbMax.y - aabbMin.y) : 0.0f;
    const Float32 extZ = (aabbMax.z > aabbMin.z) ? (aabbMax.z - aabbMin.z) : 0.0f;

    const Float32 stepX = extX / static_cast<Float32>(kClusterPosMaxX);
    const Float32 stepY = extY / static_cast<Float32>(kClusterPosMaxY);
    const Float32 stepZ = extZ / static_cast<Float32>(kClusterPosMaxZ);

    Float32 step = (stepX > stepY) ? stepX : stepY;
    step = (stepZ > step) ? stepZ : step;
    quant.stepSize = step;
    return quant;
}

/// @brief Packs a local-space position into a 32-bit `QuantizedClusterPosition` (`11-11-10` bits).
/// @param[in] position Mesh-local position inside the cluster's quantization frame.
/// @param[in] quant Uniform quantization frame (`origin`, `stepSize`).
/// @return Packed 32-bit quantized position (clamped to `[0..2047]`, `[0..2047]`, `[0..1023]`).
[[nodiscard]] inline QuantizedClusterPosition
    packClusterPosition(const math::Vector3<Float32>& position, const ClusterPositionQuantization& quant) noexcept
{
    if (quant.stepSize <= 0.0f)
    {
        return QuantizedClusterPosition{ 0u };
    }

    const Float32 invStep = 1.0f / quant.stepSize;
    const auto quantizeAxis = [](const Float32 delta, const Float32 invS, const UInt32 maxCode) noexcept -> UInt32
    {
        const Float32 scaled = delta * invS;
        if (!(scaled > 0.0f))
        {
            return 0u;
        }
        const Float32 maxF = static_cast<Float32>(maxCode);
        if (scaled >= maxF)
        {
            return maxCode;
        }
        return static_cast<UInt32>(std::lround(scaled));
    };

    const UInt32 qx = quantizeAxis(position.x - quant.origin.x, invStep, kClusterPosMaxX);
    const UInt32 qy = quantizeAxis(position.y - quant.origin.y, invStep, kClusterPosMaxY);
    const UInt32 qz = quantizeAxis(position.z - quant.origin.z, invStep, kClusterPosMaxZ);

    return QuantizedClusterPosition{ (qx & kClusterPosMaxX) | ((qy & kClusterPosMaxY) << kClusterPosShiftY) |
                                     ((qz & kClusterPosMaxZ) << kClusterPosShiftZ) };
}

/// @brief Unpacks a 32-bit `QuantizedClusterPosition` back to mesh-local `Float32x3`.
/// @details Mirrors `decodeQuantizedClusterPosition` in `RenderCoreLayouts.hlsli` bit-for-bit.
/// @param[in] position Packed 32-bit quantized position.
/// @param[in] quant Uniform quantization frame (`origin`, `stepSize`).
/// @return Reconstructed mesh-local position.
[[nodiscard]] constexpr math::Vector3<Float32>
    unpackClusterPosition(const QuantizedClusterPosition position, const ClusterPositionQuantization& quant) noexcept
{
    const UInt32 qx = position.packed & kClusterPosMaxX;
    const UInt32 qy = (position.packed >> kClusterPosShiftY) & kClusterPosMaxY;
    const UInt32 qz = (position.packed >> kClusterPosShiftZ) & kClusterPosMaxZ;
    return math::Vector3<Float32>{
        quant.origin.x + static_cast<Float32>(qx) * quant.stepSize,
        quant.origin.y + static_cast<Float32>(qy) * quant.stepSize,
        quant.origin.z + static_cast<Float32>(qz) * quant.stepSize,
    };
}

static_assert(sizeof(ClusterGroup) == 48u, "ClusterGroup must stay 48 bytes (three float4 loads).");
static_assert(offsetof(ClusterGroup, boundsRadius) == 12u);
static_assert(offsetof(ClusterGroup, parentBoundsCenter) == 16u);
static_assert(offsetof(ClusterGroup, parentBoundsRadius) == 28u);
static_assert(offsetof(ClusterGroup, clusterError) == 32u);
static_assert(offsetof(ClusterGroup, parentError) == 36u);
static_assert(offsetof(ClusterGroup, firstCluster) == 40u);
static_assert(offsetof(ClusterGroup, clusterCount) == 44u);
static_assert(offsetof(ClusterGroup, lodLevel) == 46u);

static_assert(sizeof(ClusterHierarchyNode) == 32u, "ClusterHierarchyNode must stay 32 bytes (two float4 loads).");
static_assert(offsetof(ClusterHierarchyNode, boundsRadius) == 12u);
static_assert(offsetof(ClusterHierarchyNode, maxParentError) == 16u);
static_assert(offsetof(ClusterHierarchyNode, minClusterError) == 20u);
static_assert(offsetof(ClusterHierarchyNode, childOffset) == 24u);
static_assert(offsetof(ClusterHierarchyNode, childCount) == 28u);
static_assert(offsetof(ClusterHierarchyNode, flags) == 30u);

static_assert(sizeof(ClusterDagHeader) == 32u, "ClusterDagHeader must stay 32 bytes.");
static_assert(sizeof(ClusterPositionQuantization) == 16u, "ClusterPositionQuantization must stay 16 bytes.");
static_assert(offsetof(ClusterPositionQuantization, stepSize) == 12u);
static_assert(sizeof(QuantizedClusterPosition) == 4u, "QuantizedClusterPosition must stay 4 bytes.");

static_assert(std::is_trivially_copyable_v<ClusterGroup>);
static_assert(std::is_trivially_copyable_v<ClusterHierarchyNode>);
static_assert(std::is_trivially_copyable_v<ClusterDagHeader>);
static_assert(std::is_trivially_copyable_v<ClusterPositionQuantization>);
static_assert(std::is_trivially_copyable_v<QuantizedClusterPosition>);

}   // namespace gp::rendercore

GP_ENABLE_ENUM_BITWISE_OPERATIONS(gp::rendercore::ClusterHierarchyNodeFlags);
