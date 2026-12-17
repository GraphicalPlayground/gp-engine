// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include <cstddef>
#include <type_traits>

namespace gp::rendercore
{

/// @brief Optional per-instance data blocks stored in the GPU Scene instance payload buffer.
/// @details Each set flag owns a fixed run of `float4` elements inside the instance's payload slice. The slice order is
///          the flag order below (canonical offset advance): a reader adds the sizes of every lower set flag to the
///          slice base to find its block, so an instance only pays for the blocks it carries.
///          Mirrors the `GP_INSTANCE_PAYLOAD_FLAG_*` defines in `/Engine/RenderCore/scene/GpuSceneLayouts.hlsli`.
enum class InstancePayloadFlags : UInt32
{
    None = 0u,
    HasPrevTransform = 1u << 0u,    ///< 3 `float4`: last frame's `PackedTransform3x4` (moving instances only).
    HasLocalBounds = 1u << 1u,      ///< 2 `float4`: local box center `xyz` and extent `xyz` (animated bounds).
    HasSkinningOffset = 1u << 2u,   ///< 1 `float4`: `x` skinning header offset (bit pattern of a `UInt32`).
    HasCustomData = 1u << 3u,       ///< 1 `float4`: free per-instance user data.
    HasHierarchyOffset = 1u << 4u   ///< 1 `float4`: `x` parent hierarchy offset (bit pattern of a `UInt32`).
};

/// @brief Payload offset of an instance without a payload slice (or whose slice was clamped away).
inline constexpr UInt32 kInvalidInstancePayloadOffset = 0xFFFFFFFFu;

/// @brief `float4` elements of the `HasPrevTransform` block (one `PackedTransform3x4`).
inline constexpr UInt32 kInstancePayloadPrevTransformSize = 3u;

/// @brief `float4` elements of the `HasLocalBounds` block (center + extent).
inline constexpr UInt32 kInstancePayloadLocalBoundsSize = 2u;

/// @brief `float4` elements of each scalar block (`HasSkinningOffset`, `HasCustomData`, `HasHierarchyOffset`).
inline constexpr UInt32 kInstancePayloadScalarBlockSize = 1u;

/// @brief Per-instance payload header stored in `SceneInstanceData::payloadHeader` (16 bytes, std430).
/// @details Mirrors the `uint4 payloadHeader` member of `SceneInstanceData` in `GpuScene.hlsli`.
struct InstancePayloadHeader
{
public:
    UInt32 payloadOffset{ kInvalidInstancePayloadOffset };   ///< First `float4` of the slice in `InstancePayload`.
    UInt32 payloadFlags{ 0u };                               ///< `InstancePayloadFlags` bits.
    UInt32 lastUpdateFrame{ 0u };   ///< GPU Scene frame the `HasPrevTransform` block was written (0: never).
    UInt32 reserved{ 0u };          ///< Explicit 16-byte alignment padding.
};

/// @brief `float4` offset of every payload block of one instance (`kInvalidInstancePayloadOffset` when absent).
struct InstancePayloadOffsets
{
public:
    UInt32 prevTransform{ kInvalidInstancePayloadOffset };     ///< `HasPrevTransform` block.
    UInt32 localBounds{ kInvalidInstancePayloadOffset };       ///< `HasLocalBounds` block.
    UInt32 skinningOffset{ kInvalidInstancePayloadOffset };    ///< `HasSkinningOffset` block.
    UInt32 customData{ kInvalidInstancePayloadOffset };        ///< `HasCustomData` block.
    UInt32 hierarchyOffset{ kInvalidInstancePayloadOffset };   ///< `HasHierarchyOffset` block.
};

/// @brief Returns the `float4` size of the payload slice described by `flags`.
/// @param[in] flags `InstancePayloadFlags` bits; unknown bits are ignored.
/// @return Slice size in `float4` elements (0: no payload).
[[nodiscard]] constexpr UInt32 computeInstancePayloadSize(const UInt32 flags) noexcept
{
    UInt32 size = 0u;
    size += ((flags & static_cast<UInt32>(InstancePayloadFlags::HasPrevTransform)) != 0u)
                ? kInstancePayloadPrevTransformSize
                : 0u;
    size += ((flags & static_cast<UInt32>(InstancePayloadFlags::HasLocalBounds)) != 0u)
                ? kInstancePayloadLocalBoundsSize
                : 0u;
    size += ((flags & static_cast<UInt32>(InstancePayloadFlags::HasSkinningOffset)) != 0u)
                ? kInstancePayloadScalarBlockSize
                : 0u;
    size += ((flags & static_cast<UInt32>(InstancePayloadFlags::HasCustomData)) != 0u) ? kInstancePayloadScalarBlockSize
                                                                                       : 0u;
    size += ((flags & static_cast<UInt32>(InstancePayloadFlags::HasHierarchyOffset)) != 0u)
                ? kInstancePayloadScalarBlockSize
                : 0u;
    return size;
}

/// @brief Resolves the `float4` offset of every block of a payload slice (canonical flag-ordered advance).
/// @details Walks the flags in declaration order and bumps a cursor by each set block's size; the HLSL twin
///          `getInstancePayloadOffsets` walks the same order, so the CPU writer and the GPU readers agree.
/// @param[in] header Instance payload header.
/// @return Block offsets; every offset is invalid when the header has no slice.
[[nodiscard]] constexpr InstancePayloadOffsets getInstancePayloadOffsets(const InstancePayloadHeader& header) noexcept
{
    InstancePayloadOffsets offsets{};
    if (header.payloadOffset == kInvalidInstancePayloadOffset)
    {
        return offsets;
    }
    UInt32 cursor = header.payloadOffset;
    const UInt32 flags = header.payloadFlags;
    if ((flags & static_cast<UInt32>(InstancePayloadFlags::HasPrevTransform)) != 0u)
    {
        offsets.prevTransform = cursor;
        cursor += kInstancePayloadPrevTransformSize;
    }
    if ((flags & static_cast<UInt32>(InstancePayloadFlags::HasLocalBounds)) != 0u)
    {
        offsets.localBounds = cursor;
        cursor += kInstancePayloadLocalBoundsSize;
    }
    if ((flags & static_cast<UInt32>(InstancePayloadFlags::HasSkinningOffset)) != 0u)
    {
        offsets.skinningOffset = cursor;
        cursor += kInstancePayloadScalarBlockSize;
    }
    if ((flags & static_cast<UInt32>(InstancePayloadFlags::HasCustomData)) != 0u)
    {
        offsets.customData = cursor;
        cursor += kInstancePayloadScalarBlockSize;
    }
    if ((flags & static_cast<UInt32>(InstancePayloadFlags::HasHierarchyOffset)) != 0u)
    {
        offsets.hierarchyOffset = cursor;
    }
    return offsets;
}

/// @brief Drops a payload slice that would read past the end of the payload buffer.
/// @details The header crosses the CPU-to-GPU trust boundary in every upload record: a slice whose offset is invalid or
///          whose end exceeds `payloadCapacity` (an allocation that failed under memory pressure) loses every flag,
///          so the GPU readers fall back to their defaults (no motion, mesh bounds) instead of reading out of bounds.
/// @param[in] header Header to validate.
/// @param[in] payloadCapacity `float4` capacity of the payload buffer the header indexes.
/// @return `header` unchanged when its slice fits; otherwise a header with no slice (`lastUpdateFrame` kept).
[[nodiscard]] constexpr InstancePayloadHeader
    applyUploadHeaderClamping(const InstancePayloadHeader& header, const UInt32 payloadCapacity) noexcept
{
    const UInt32 size = computeInstancePayloadSize(header.payloadFlags);
    const bool fits = (size > 0u) && (header.payloadOffset != kInvalidInstancePayloadOffset) &&
                      (header.payloadOffset <= payloadCapacity) && (size <= payloadCapacity - header.payloadOffset);
    if (fits)
    {
        return header;
    }
    InstancePayloadHeader clamped = header;
    clamped.payloadOffset = kInvalidInstancePayloadOffset;
    clamped.payloadFlags = 0u;
    return clamped;
}

static_assert(sizeof(InstancePayloadHeader) == 16u, "InstancePayloadHeader must be 16 bytes.");
static_assert(offsetof(InstancePayloadHeader, payloadFlags) == 4u);
static_assert(offsetof(InstancePayloadHeader, lastUpdateFrame) == 8u);
static_assert(offsetof(InstancePayloadHeader, reserved) == 12u);
static_assert(std::is_trivially_copyable_v<InstancePayloadHeader>);

}   // namespace gp::rendercore
