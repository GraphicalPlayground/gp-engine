// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "cards/MeshCardsCooker.hpp"
#include "AssetEnums.hpp"
#include "maths/base/Arithmetic.hpp"
#include "memory/Memory.hpp"

namespace gp::cooker
{

namespace
{

using Vec3 = math::Vector3<Float32>;

/// @brief Per-direction triangle accumulation bucket during card baking.
struct AxisBucket
{
    Vec3 boundsMin{ gp::NumericLimits<Float32>::max() };
    Vec3 boundsMax{ -gp::NumericLimits<Float32>::max() };
    Float32 totalArea{ 0.0f };
    UInt32 triangleCount{ 0u };
};

/// @brief Returns the dominant cardinal `MeshCardAxis` matching `normal`.
[[nodiscard]] rendercore::MeshCardAxis classifyDominantAxis(const Vec3& normal) noexcept
{
    const Float32 ax = gp::math::abs(normal.x);
    const Float32 ay = gp::math::abs(normal.y);
    const Float32 az = gp::math::abs(normal.z);
    if (ax >= ay && ax >= az)
    {
        return (normal.x >= 0.0f) ? rendercore::MeshCardAxis::PosX : rendercore::MeshCardAxis::NegX;
    }
    if (ay >= ax && ay >= az)
    {
        return (normal.y >= 0.0f) ? rendercore::MeshCardAxis::PosY : rendercore::MeshCardAxis::NegY;
    }
    return (normal.z >= 0.0f) ? rendercore::MeshCardAxis::PosZ : rendercore::MeshCardAxis::NegZ;
}

/// @brief Expands `[bMin, bMax]` to include `p`.
void expandBounds(Vec3& bMin, Vec3& bMax, const Vec3& p) noexcept
{
    bMin.x = gp::math::min(bMin.x, p.x);
    bMin.y = gp::math::min(bMin.y, p.y);
    bMin.z = gp::math::min(bMin.z, p.z);
    bMax.x = gp::math::max(bMax.x, p.x);
    bMax.y = gp::math::max(bMax.y, p.y);
    bMax.z = gp::math::max(bMax.z, p.z);
}

}   // namespace

bool buildMeshCards(
    const gp::ConstVectorView<math::Vector3<Float32>> positions,
    const gp::ConstVectorView<UInt32> indices,
    const MeshCardsCookSettings& settings,
    MeshCardsData& outCards
) noexcept
{
    if (positions.isEmpty() || indices.isEmpty() || (indices.size() % 3u) != 0u)
    {
        return false;
    }

    outCards = MeshCardsData{};

    Vec3 meshMin{ gp::NumericLimits<Float32>::max() };
    Vec3 meshMax{ -gp::NumericLimits<Float32>::max() };
    AxisBucket buckets[rendercore::kMeshCardsMaxPerMesh]{};
    Float32 totalMeshArea = 0.0f;

    const USize triCount = indices.size() / 3u;
    for (USize t = 0u; t < triCount; ++t)
    {
        const UInt32 i0 = indices[t * 3u + 0u];
        const UInt32 i1 = indices[t * 3u + 1u];
        const UInt32 i2 = indices[t * 3u + 2u];
        if (i0 >= positions.size() || i1 >= positions.size() || i2 >= positions.size())
        {
            return false;
        }

        const Vec3 a = positions[i0];
        const Vec3 b = positions[i1];
        const Vec3 c = positions[i2];
        expandBounds(meshMin, meshMax, a);
        expandBounds(meshMin, meshMax, b);
        expandBounds(meshMin, meshMax, c);

        const Vec3 crossN = (b - a).cross(c - a);
        const Float32 area2 = crossN.length();
        if (area2 <= 1e-10f)
        {
            continue;
        }
        const Float32 area = 0.5f * area2;
        const Vec3 normal = crossN / area2;
        const UInt32 axisIdx = static_cast<UInt32>(classifyDominantAxis(normal));

        AxisBucket& bucket = buckets[axisIdx];
        expandBounds(bucket.boundsMin, bucket.boundsMax, a);
        expandBounds(bucket.boundsMin, bucket.boundsMax, b);
        expandBounds(bucket.boundsMin, bucket.boundsMax, c);
        bucket.totalArea += area;
        ++bucket.triangleCount;
        totalMeshArea += area;
    }

    if (totalMeshArea <= 1e-10f)
    {
        return false;
    }

    const Vec3 meshExtent = meshMax - meshMin;
    const Float32 maxAxis = gp::math::max(gp::math::max(meshExtent.x, meshExtent.y, meshExtent.z), 1e-3f);
    const Float32 minHalfExtent = gp::math::max(settings.minDepthFraction * maxAxis, 1e-3f);
    const Float32 minArea = gp::math::max(settings.minDirectionAreaFraction, 0.0f) * totalMeshArea;
    const UInt32 maxCardCount = gp::math::clamp(settings.maxCards, 1u, rendercore::kMeshCardsMaxPerMesh);

    gp::Vector<rendercore::MeshCardDesc> candidates{};
    candidates.reserve(rendercore::kMeshCardsMaxPerMesh);

    UInt32 bestAxis = 0u;
    Float32 bestArea = -1.0f;

    for (UInt32 axis = 0u; axis < rendercore::kMeshCardsMaxPerMesh; ++axis)
    {
        const AxisBucket& bucket = buckets[axis];
        if (bucket.triangleCount == 0u)
        {
            continue;
        }
        if (bucket.totalArea > bestArea)
        {
            bestArea = bucket.totalArea;
            bestAxis = axis;
        }
        if (bucket.totalArea < minArea)
        {
            continue;
        }

        const Vec3 center = (bucket.boundsMin + bucket.boundsMax) * 0.5f;
        const Vec3 halfExt = (bucket.boundsMax - bucket.boundsMin) * 0.5f;

        Float32 r[3]{};
        Float32 u[3]{};
        Float32 n[3]{};
        rendercore::getMeshCardAxisBasis(static_cast<rendercore::MeshCardAxis>(axis), r, u, n);

        // Project world-axis half-extents onto card-local orthonormal `(right, up, normal)` axes.
        const Float32 halfW =
            gp::math::abs(r[0]) * halfExt.x + gp::math::abs(r[1]) * halfExt.y + gp::math::abs(r[2]) * halfExt.z;
        const Float32 halfH =
            gp::math::abs(u[0]) * halfExt.x + gp::math::abs(u[1]) * halfExt.y + gp::math::abs(u[2]) * halfExt.z;
        const Float32 halfD =
            gp::math::abs(n[0]) * halfExt.x + gp::math::abs(n[1]) * halfExt.y + gp::math::abs(n[2]) * halfExt.z;

        rendercore::MeshCardDesc card{};
        card.localCenter[0] = center.x;
        card.localCenter[1] = center.y;
        card.localCenter[2] = center.z;
        card.axisDirection = axis;
        card.localExtent[0] = gp::math::max(halfW, minHalfExtent);
        card.localExtent[1] = gp::math::max(halfH, minHalfExtent);
        card.localExtent[2] = gp::math::max(halfD, minHalfExtent);
        card.surfaceAreaWeight = bucket.totalArea;
        candidates.pushBack(card);
    }

    // Guarantee at least 1 card if `minDirectionAreaFraction` pruned everything.
    if (candidates.isEmpty() && bestArea > 0.0f)
    {
        const AxisBucket& bucket = buckets[bestAxis];
        const Vec3 center = (bucket.boundsMin + bucket.boundsMax) * 0.5f;
        const Vec3 halfExt = (bucket.boundsMax - bucket.boundsMin) * 0.5f;
        Float32 r[3]{};
        Float32 u[3]{};
        Float32 n[3]{};
        rendercore::getMeshCardAxisBasis(static_cast<rendercore::MeshCardAxis>(bestAxis), r, u, n);

        rendercore::MeshCardDesc card{};
        card.localCenter[0] = center.x;
        card.localCenter[1] = center.y;
        card.localCenter[2] = center.z;
        card.axisDirection = bestAxis;
        card.localExtent[0] = gp::math::max(
            gp::math::abs(r[0]) * halfExt.x + gp::math::abs(r[1]) * halfExt.y + gp::math::abs(r[2]) * halfExt.z,
            minHalfExtent
        );
        card.localExtent[1] = gp::math::max(
            gp::math::abs(u[0]) * halfExt.x + gp::math::abs(u[1]) * halfExt.y + gp::math::abs(u[2]) * halfExt.z,
            minHalfExtent
        );
        card.localExtent[2] = gp::math::max(
            gp::math::abs(n[0]) * halfExt.x + gp::math::abs(n[1]) * halfExt.y + gp::math::abs(n[2]) * halfExt.z,
            minHalfExtent
        );
        card.surfaceAreaWeight = bucket.totalArea;
        candidates.pushBack(card);
    }

    candidates.sort(
        [](const rendercore::MeshCardDesc& lhs, const rendercore::MeshCardDesc& rhs) noexcept -> bool
    {
        if (lhs.surfaceAreaWeight != rhs.surfaceAreaWeight)
        {
            return lhs.surfaceAreaWeight > rhs.surfaceAreaWeight;
        }
        return lhs.axisDirection < rhs.axisDirection;
    }
    );

    const UInt32 emitCount = gp::math::min(static_cast<UInt32>(candidates.size()), maxCardCount);
    outCards.cards.reserve(emitCount);
    UInt32 axisMask = 0u;
    for (UInt32 i = 0u; i < emitCount; ++i)
    {
        outCards.cards.pushBack(candidates[i]);
        axisMask |= (1u << candidates[i].axisDirection);
    }

    outCards.header.localBoundsMin[0] = meshMin.x;
    outCards.header.localBoundsMin[1] = meshMin.y;
    outCards.header.localBoundsMin[2] = meshMin.z;
    outCards.header.cardCount = emitCount;
    outCards.header.localBoundsMax[0] = meshMax.x;
    outCards.header.localBoundsMax[1] = meshMax.y;
    outCards.header.localBoundsMax[2] = meshMax.z;
    outCards.header.version = rendercore::kMeshCardsFormatVersion;
    outCards.header.cardAxisMask = axisMask;
    return true;
}

bool serializeMeshCardsChunk(const MeshCardsData& cards, gp::Vector<UInt8>& outBytes) noexcept
{
    if (cards.cards.isEmpty() || cards.header.cardCount != cards.cards.size())
    {
        return false;
    }

    const USize headerBytes = sizeof(rendercore::MeshCardsHeader);
    const USize cardBytes = cards.cards.size() * sizeof(rendercore::MeshCardDesc);

    outBytes.clear();
    outBytes.resize(headerBytes + cardBytes, 0u);
    gp::memory::copyMemory(outBytes.data(), &cards.header, headerBytes);
    gp::memory::copyMemory(outBytes.data() + headerBytes, cards.cards.data(), cardBytes);
    return rendercore::isValidMeshCardsChunk(gp::ConstVectorView<UInt8>(outBytes.data(), outBytes.size()));
}

bool writeMeshCardsChunk(const MeshCardsData& cards, AssetBlobWriter& writer) noexcept
{
    gp::Vector<UInt8> bytes{};
    if (!serializeMeshCardsChunk(cards, bytes))
    {
        return false;
    }
    writer.addChunk(asset::ChunkType::SurfaceCards, gp::ConstVectorView<UInt8>(bytes.data(), bytes.size()));
    return true;
}

}   // namespace gp::cooker
