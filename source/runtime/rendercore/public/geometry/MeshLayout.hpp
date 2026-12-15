// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "geometry/VertexPacking.hpp"
#include "geometry/VertexStreams.hpp"
#include "maths/geometry/primitives/Aabb.hpp"
#include "maths/geometry/primitives/Sphere.hpp"
#include "maths/vector/Vector3.hpp"
#include <cstddef>
#include <type_traits>

namespace gp::rendercore
{

/// @brief Sentinel stream offset marking a stream the mesh does not have.
inline constexpr UInt32 kInvalidStreamOffset = 0xFFFFFFFFu;

/// @brief Object-space bounds of a mesh: a box and a sphere sharing one center (32 bytes, two `float4`).
/// @details The sphere is centered on the box center and its radius is the farthest vertex from it, which is never
///          larger than the box half-diagonal. Culling tests the cheap sphere first and the box only when the sphere
///          straddles a plane.
struct MeshBounds
{
public:
    math::Vector3<Float32> center{ 0.0f };   //<! Box center, also the sphere center.
    Float32 sphereRadius{ 0.0f };            //<! Bounding sphere radius around `center`.
    math::Vector3<Float32> extent{ 0.0f };   //<! Box half-size along each axis.
    UInt32 reserved{ 0u };                   //<! Padding to a `float4`; always 0.

public:
    /// @brief Builds bounds from a box and the radius of the sphere around its center.
    /// @param[in] box Non-empty bounding box.
    /// @param[in] radius Farthest vertex distance from the box center.
    /// @return The packed bounds.
    [[nodiscard]] static constexpr MeshBounds fromAabb(const math::Aabb& box, const Float32 radius) noexcept
    {
        return MeshBounds{ box.getCenter(), radius, box.getExtent(), 0u };
    }

    /// @brief Expands the bounds back to a box.
    /// @return The bounding box.
    [[nodiscard]] constexpr math::Aabb toAabb() const noexcept
    {
        return math::Aabb::fromCenterExtent(center, extent);
    }

    /// @brief Returns the bounding sphere.
    /// @return The bounding sphere.
    [[nodiscard]] constexpr math::Sphere toSphere() const noexcept
    {
        return math::Sphere{ center, sphereRadius };
    }
};

/// @brief One discrete level of detail: contiguous ranges of every mesh buffer (32 bytes).
/// @details All ranges are absolute within the mesh's own streams. Index values, and meshlet vertex remap values,
///          are relative to `firstVertex`, which is what lets 16-bit indices address a large mesh one LOD at a time.
///          The LOD-wide index range lets position-only passes draw a whole LOD in one call, ignoring materials.
struct MeshLod
{
public:
    UInt32 firstVertex{ 0u };         //<! First vertex of the LOD in every vertex stream.
    UInt32 vertexCount{ 0u };         //<! Vertex count of the LOD.
    UInt32 firstIndex{ 0u };          //<! First index of the LOD in the index stream.
    UInt32 indexCount{ 0u };          //<! Index count of the LOD (a multiple of 3).
    UInt32 firstMeshlet{ 0u };        //<! First meshlet of the LOD.
    UInt32 meshletCount{ 0u };        //<! Meshlet count of the LOD.
    UInt16 firstSection{ 0u };        //<! First section of the LOD in the section table.
    UInt16 sectionCount{ 0u };        //<! Section count of the LOD.
    Float32 geometricError{ 0.0f };   //<! Object-space simplification error versus LOD 0 (0 for LOD 0).
};

/// @brief Part of a LOD drawn with one material (64 bytes, one cache line).
/// @details Ranges are absolute within the mesh streams and nested inside the owning LOD's ranges. The UV scale/bias
///          pair decodes the section's `UNorm16` UVs (see `VertexPacking.hpp`); `uv1ScaleBias` is identity when the
///          mesh has no `UV1` stream.
struct MeshSection
{
public:
    UVScaleBias uv0ScaleBias{};   //<! Decode transform for the `UV0` stream.
    UVScaleBias uv1ScaleBias{};   //<! Decode transform for the `UV1` stream.
    UInt32 firstIndex{ 0u };      //<! First index of the section.
    UInt32 indexCount{ 0u };      //<! Index count of the section (a multiple of 3).
    UInt32 firstMeshlet{ 0u };    //<! First meshlet of the section (meshlets never span sections).
    UInt32 meshletCount{ 0u };    //<! Meshlet count of the section.
    UInt32 materialSlot{ 0u };    //<! Index into the mesh's material slot list.
    UInt32 reserved[3]{};         //<! Padding to 64 bytes; always 0.
};

/// @brief Where a mesh's buffers live inside the renderer's `GeometryPool` (48 bytes, three `float4`).
/// @details Not cooked: the renderer fills it once the mesh has been sub-allocated, and shaders read it to pull
///          vertices. Every offset is in elements of its buffer (not bytes), so a shader computes
///          `position[vertexOffsets[Position] + lod.firstVertex + index]` with no stride math. A stream the mesh does
///          not have is `kInvalidStreamOffset`.
struct MeshStreamTable
{
public:
    UInt32 vertexOffsets[kVertexStreamCount]{};       //<! First element per `VertexStream`, or `kInvalidStreamOffset`.
    UInt32 indexOffset{ 0u };                         //<! First index in the pool index buffer of `indexFormat`.
    UInt32 meshletOffset{ 0u };                       //<! First `Meshlet` (and `MeshletBounds`) in the pool.
    UInt32 meshletVertexOffset{ 0u };                 //<! First entry in the pool meshlet vertex remap buffer.
    UInt32 meshletTriangleOffset{ 0u };               //<! First byte in the pool meshlet triangle buffer.
    IndexFormat indexFormat{ IndexFormat::UInt16 };   //<! Index buffer the mesh's indices live in.
    UInt8 reserved[7]{};                              //<! Padding to 48 bytes; always 0.
};

/// @brief Root of a cooked mesh's `MeshLayout` chunk (64 bytes, one cache line).
/// @details The chunk is this header, then `lodCount` `MeshLod`, then `sectionCount` `MeshSection`, each array
///          tightly packed. The counts let the loader check every stream chunk's byte size before trusting it.
struct MeshLayoutHeader
{
public:
    MeshBounds bounds{};                     //<! Bounds of LOD 0.
    UInt32 vertexCount{ 0u };                //<! Elements in each present vertex stream (all LODs).
    UInt32 indexCount{ 0u };                 //<! Elements in the index stream (all LODs).
    UInt32 meshletCount{ 0u };               //<! `Meshlet` and `MeshletBounds` count (all LODs).
    UInt32 meshletVertexCount{ 0u };         //<! `UInt32` entries in the meshlet vertex remap buffer.
    UInt32 meshletTriangleByteCount{ 0u };   //<! Bytes in the meshlet triangle buffer, alignment padding included.
    UInt16 sectionCount{ 0u };               //<! `MeshSection` count (all LODs).
    UInt8 lodCount{ 0u };                    //<! `MeshLod` count; LOD 0 is the most detailed.
    IndexFormat indexFormat{ IndexFormat::UInt16 };           //<! Element type of the index stream.
    VertexStreamMask streams{ VertexStreamMask::Required };   //<! Vertex streams present.
    UInt8 rtFallbackLodIndex{ 0u };                           //<! Cooked ray-tracing fallback LOD index (`< lodCount`).
    UInt8 reserved[6]{};                                      //<! Padding to 64 bytes; always 0.
};

static_assert(sizeof(MeshBounds) == 32, "MeshBounds must be two float4.");
static_assert(sizeof(MeshLod) == 32, "MeshLod must be 32 bytes.");
static_assert(sizeof(MeshSection) == 64, "MeshSection must be one cache line.");
static_assert(sizeof(MeshStreamTable) == 48, "MeshStreamTable must be three float4.");
static_assert(sizeof(MeshLayoutHeader) == 64, "MeshLayoutHeader must be one cache line.");
static_assert(offsetof(MeshBounds, extent) == 16, "extent must start the second float4.");
static_assert(offsetof(MeshSection, firstIndex) == 32, "Section ranges must follow the two scale/bias float4.");
static_assert(offsetof(MeshStreamTable, indexFormat) == 40, "indexFormat must follow the ten offsets.");
static_assert(offsetof(MeshLayoutHeader, vertexCount) == 32, "Counts must follow the bounds.");
static_assert(offsetof(MeshLayoutHeader, sectionCount) == 52, "Small fields must follow the five counts.");
static_assert(offsetof(MeshLayoutHeader, rtFallbackLodIndex) == 57, "rtFallbackLodIndex sits in former reserved[0].");
static_assert(std::is_trivially_copyable_v<MeshBounds>);
static_assert(std::is_trivially_copyable_v<MeshLod>);
static_assert(std::is_trivially_copyable_v<MeshSection>);
static_assert(std::is_trivially_copyable_v<MeshStreamTable>);
static_assert(std::is_trivially_copyable_v<MeshLayoutHeader>);

}   // namespace gp::rendercore
