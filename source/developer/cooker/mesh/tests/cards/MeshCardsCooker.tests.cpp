// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "cards/MeshCardsCooker.hpp"
#include "AssetBlobWriter.hpp"
#include "AssetEnums.hpp"
#include "geometry/MeshCardsLayout.hpp"
#include <gtest/gtest.h>

namespace gp::cooker::tests
{

namespace
{

using Vec3 = math::Vector3<Float32>;

}   // namespace

TEST(MeshCardsCookerTest, UnitCubeEmitsAllSixAxisAlignedCards)
{
    const Vec3 corners[8] = {
        { -1.0f, -1.0f, -1.0f },
        {  1.0f, -1.0f, -1.0f },
        {  1.0f,  1.0f, -1.0f },
        { -1.0f,  1.0f, -1.0f },
        { -1.0f, -1.0f,  1.0f },
        {  1.0f, -1.0f,  1.0f },
        {  1.0f,  1.0f,  1.0f },
        { -1.0f,  1.0f,  1.0f },
    };
    const UInt32 tris[36] = {
        0u, 3u, 2u, 0u, 2u, 1u,   // -Z
        4u, 5u, 6u, 4u, 6u, 7u,   // +Z
        0u, 1u, 5u, 0u, 5u, 4u,   // -Y
        2u, 3u, 7u, 2u, 7u, 6u,   // +Y
        1u, 2u, 6u, 1u, 6u, 5u,   // +X
        0u, 4u, 7u, 0u, 7u, 3u,   // -X
    };

    MeshCardsData data{};
    ASSERT_TRUE(buildMeshCards(
        gp::ConstVectorView<Vec3>(corners, 8u), gp::ConstVectorView<UInt32>(tris, 36u), MeshCardsCookSettings{}, data
    ));

    EXPECT_EQ(data.header.cardCount, 6u);
    EXPECT_EQ(data.cards.size(), 6u);
    EXPECT_EQ(data.header.cardAxisMask, 0x3Fu);

    for (const rendercore::MeshCardDesc& card: data.cards)
    {
        EXPECT_FLOAT_EQ(card.localExtent[0], 1.0f);
        EXPECT_FLOAT_EQ(card.localExtent[1], 1.0f);
        EXPECT_GT(card.localExtent[2], 0.0f);
        EXPECT_FLOAT_EQ(card.surfaceAreaWeight, 4.0f);
    }

    gp::Vector<UInt8> chunk{};
    ASSERT_TRUE(serializeMeshCardsChunk(data, chunk));
    EXPECT_TRUE(rendercore::isValidMeshCardsChunk(gp::ConstVectorView<UInt8>(chunk.data(), chunk.size())));

    AssetBlobWriter writer(asset::AssetType::Mesh, asset::AssetId{ 1u }, 0ULL, 1u);
    EXPECT_TRUE(writeMeshCardsChunk(data, writer));
}

TEST(MeshCardsCookerTest, FlatFloorQuadPrunesUnusedDirectionsToOneCard)
{
    const Vec3 verts[4] = {
        { -2.0f, 0.0f, -3.0f },
        {  2.0f, 0.0f, -3.0f },
        {  2.0f, 0.0f,  3.0f },
        { -2.0f, 0.0f,  3.0f }
    };
    // Counter-clockwise in XZ looking from +Y -> normal = +Y (or -Y depending on winding; either way 1 card!).
    const UInt32 tris[6] = { 0u, 2u, 1u, 0u, 3u, 2u };

    MeshCardsData data{};
    ASSERT_TRUE(buildMeshCards(
        gp::ConstVectorView<Vec3>(verts, 4u), gp::ConstVectorView<UInt32>(tris, 6u), MeshCardsCookSettings{}, data
    ));

    EXPECT_EQ(data.header.cardCount, 1u);
    EXPECT_EQ(data.cards.size(), 1u);
    EXPECT_FLOAT_EQ(data.cards[0].localExtent[0], 2.0f);
    EXPECT_FLOAT_EQ(data.cards[0].localExtent[1], 3.0f);
    EXPECT_GT(data.cards[0].localExtent[2], 0.0f);
}

}   // namespace gp::cooker::tests
