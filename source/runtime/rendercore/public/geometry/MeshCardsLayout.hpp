// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "memory/Memory.hpp"
#include <type_traits>

namespace gp::rendercore
{

/// @brief Maximum number of axis-aligned surface cards cooked per mesh (`+X, -X, +Y, -Y, +Z, -Z`).
inline constexpr UInt32 kMeshCardsMaxPerMesh = 6u;

/// @brief Current wire version of `ChunkType::SurfaceCards`.
inline constexpr UInt32 kMeshCardsFormatVersion = 1u;

/// @brief Cardinal outward-facing direction of an axis-aligned mesh surface card.
enum class MeshCardAxis : UInt8
{
    PosX = 0u,
    NegX = 1u,
    PosY = 2u,
    NegY = 3u,
    PosZ = 4u,
    NegZ = 5u,
    Count = 6u
};

/// @brief One cooked axis-aligned surface card in mesh local space (32 bytes).
struct MeshCardDesc
{
    /// @brief Card oriented-box center in mesh local space.
    Float32 localCenter[3]{};

    /// @brief Outward cardinal direction (`MeshCardAxis` in `[0, 5]`).
    UInt32 axisDirection{ 0u };

    /// @brief Card half-extents `(halfWidth, halfHeight, halfDepth)` in card-local `(right, up, normal)` basis.
    Float32 localExtent[3]{};

    /// @brief Projected surface area weight facing this card direction (`> 0`).
    Float32 surfaceAreaWeight{ 0.0f };
};

static_assert(sizeof(MeshCardDesc) == 32u, "MeshCardDesc must be 32 bytes.");
static_assert(std::is_trivially_copyable_v<MeshCardDesc>, "MeshCardDesc is serialized raw.");

/// @brief Root header of a cooked `ChunkType::SurfaceCards` chunk (48 bytes).
/// @details Chunk byte layout: `MeshCardsHeader` (48 B) followed by `MeshCardDesc[cardCount]` (`32 * cardCount` B).
struct MeshCardsHeader
{
    /// @brief Local-space AABB minimum of the mesh.
    Float32 localBoundsMin[3]{};

    /// @brief Number of cooked cards (`[1, kMeshCardsMaxPerMesh]`).
    UInt32 cardCount{ 0u };

    /// @brief Local-space AABB maximum of the mesh.
    Float32 localBoundsMax[3]{};

    /// @brief Format version (`kMeshCardsFormatVersion`).
    UInt32 version{ kMeshCardsFormatVersion };

    /// @brief 6-bit mask of which `MeshCardAxis` directions are present (`1u << axis`).
    UInt32 cardAxisMask{ 0u };

    /// @brief Reserved flags; `0`.
    UInt32 flags{ 0u };

    /// @brief Explicit padding to 48 bytes; always `0`.
    UInt32 reserved[2]{};
};

static_assert(sizeof(MeshCardsHeader) == 48u, "MeshCardsHeader must be 48 bytes.");
static_assert(std::is_trivially_copyable_v<MeshCardsHeader>, "MeshCardsHeader is serialized raw.");

/// @brief Returns the right-handed orthonormal `(right, up, normal)` basis for a cardinal `MeshCardAxis`.
/// @details `outNormal` points outward from the mesh surface; the capture camera looks along `-outNormal` from
///          `center + normal * halfDepth` toward `center - normal * halfDepth`.
/// @param[in] axis Cardinal direction (`0..5`).
/// @param[out] outRight Unit right vector `(x, y, z)`.
/// @param[out] outUp Unit up vector `(x, y, z)`.
/// @param[out] outNormal Unit outward normal `(x, y, z)`.
constexpr void
    getMeshCardAxisBasis(const MeshCardAxis axis, Float32 outRight[3], Float32 outUp[3], Float32 outNormal[3]) noexcept
{
    switch (axis)
    {
    case MeshCardAxis::PosX:
        outRight[0] = 0.0f;
        outRight[1] = 0.0f;
        outRight[2] = -1.0f;
        outUp[0] = 0.0f;
        outUp[1] = 1.0f;
        outUp[2] = 0.0f;
        outNormal[0] = 1.0f;
        outNormal[1] = 0.0f;
        outNormal[2] = 0.0f;
        break;
    case MeshCardAxis::NegX:
        outRight[0] = 0.0f;
        outRight[1] = 0.0f;
        outRight[2] = 1.0f;
        outUp[0] = 0.0f;
        outUp[1] = 1.0f;
        outUp[2] = 0.0f;
        outNormal[0] = -1.0f;
        outNormal[1] = 0.0f;
        outNormal[2] = 0.0f;
        break;
    case MeshCardAxis::PosY:
        outRight[0] = 1.0f;
        outRight[1] = 0.0f;
        outRight[2] = 0.0f;
        outUp[0] = 0.0f;
        outUp[1] = 0.0f;
        outUp[2] = -1.0f;
        outNormal[0] = 0.0f;
        outNormal[1] = 1.0f;
        outNormal[2] = 0.0f;
        break;
    case MeshCardAxis::NegY:
        outRight[0] = 1.0f;
        outRight[1] = 0.0f;
        outRight[2] = 0.0f;
        outUp[0] = 0.0f;
        outUp[1] = 0.0f;
        outUp[2] = 1.0f;
        outNormal[0] = 0.0f;
        outNormal[1] = -1.0f;
        outNormal[2] = 0.0f;
        break;
    case MeshCardAxis::PosZ:
        outRight[0] = 1.0f;
        outRight[1] = 0.0f;
        outRight[2] = 0.0f;
        outUp[0] = 0.0f;
        outUp[1] = 1.0f;
        outUp[2] = 0.0f;
        outNormal[0] = 0.0f;
        outNormal[1] = 0.0f;
        outNormal[2] = 1.0f;
        break;
    case MeshCardAxis::NegZ:
    default:
        outRight[0] = -1.0f;
        outRight[1] = 0.0f;
        outRight[2] = 0.0f;
        outUp[0] = 0.0f;
        outUp[1] = 1.0f;
        outUp[2] = 0.0f;
        outNormal[0] = 0.0f;
        outNormal[1] = 0.0f;
        outNormal[2] = -1.0f;
        break;
    }
}

/// @brief Validates a raw `ChunkType::SurfaceCards` byte buffer (trust boundary).
/// @param[in] bytes Raw chunk bytes.
/// @return True when header, byte size, and every card descriptor are valid; false otherwise.
[[nodiscard]] inline bool isValidMeshCardsChunk(const gp::ConstVectorView<UInt8> bytes) noexcept
{
    if (bytes.size() < sizeof(MeshCardsHeader))
    {
        return false;
    }

    MeshCardsHeader header{};
    gp::memory::copyMemory(&header, bytes.data(), sizeof(header));

    if (header.version != kMeshCardsFormatVersion || header.cardCount == 0u || header.cardCount > kMeshCardsMaxPerMesh)
    {
        return false;
    }
    for (UInt32 axis = 0u; axis < 3u; ++axis)
    {
        if (header.localBoundsMax[axis] < header.localBoundsMin[axis])
        {
            return false;
        }
    }

    const UInt64 expectedSize = sizeof(MeshCardsHeader) + static_cast<UInt64>(header.cardCount) * sizeof(MeshCardDesc);
    if (static_cast<UInt64>(bytes.size()) != expectedSize)
    {
        return false;
    }

    const UInt8* const cardPtr = bytes.data() + sizeof(MeshCardsHeader);
    for (UInt32 i = 0u; i < header.cardCount; ++i)
    {
        MeshCardDesc card{};
        gp::memory::copyMemory(&card, cardPtr + static_cast<USize>(i) * sizeof(MeshCardDesc), sizeof(MeshCardDesc));
        if (card.axisDirection >= kMeshCardsMaxPerMesh)
        {
            return false;
        }
        if (card.localExtent[0] <= 0.0f || card.localExtent[1] <= 0.0f || card.localExtent[2] <= 0.0f)
        {
            return false;
        }
    }

    return true;
}

}   // namespace gp::rendercore
