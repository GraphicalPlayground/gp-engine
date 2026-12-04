// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "AssetTypes.hpp"
#include <gtest/gtest.h>

namespace gp::asset::tests
{

TEST(AssetIdTest, GoldenHashesMatchReferenceXxHash64)
{
    // Reference values from an independent XXH64 implementation (seed 0): they lock the on-disk ids.
    EXPECT_EQ(makeAssetId("game://models/2.0/DamagedHelmet/glTF/DamagedHelmet.gltf"), 0xAB0C68BA02CFDA99ULL);
    EXPECT_EQ(makeAssetId("game://models/2.0/DamagedHelmet/glTF/DamagedHelmet.gltf#mesh_0"), 0x3F58004A61F224C7ULL);
}

TEST(AssetIdTest, EquivalentSpellingsShareOneId)
{
    const AssetId canonical = makeAssetId("game://models/helmet.gltf#mesh_0");
    ASSERT_NE(canonical, kInvalidAssetId);

    EXPECT_EQ(makeAssetId("GAME://models/helmet.gltf#mesh_0"), canonical);
    EXPECT_EQ(makeAssetId("game://models\\helmet.gltf#mesh_0"), canonical);
    EXPECT_EQ(makeAssetId("game://models/./textures/../helmet.gltf#mesh_0"), canonical);
    EXPECT_EQ(makeAssetId("game:///models/helmet.gltf#mesh_0"), canonical);
}

TEST(AssetIdTest, PathCaseFragmentAndSchemeDistinguishIds)
{
    const AssetId canonical = makeAssetId("game://models/helmet.gltf#mesh_0");

    EXPECT_NE(makeAssetId("game://models/Helmet.gltf#mesh_0"), canonical);
    EXPECT_NE(makeAssetId("game://models/helmet.gltf#mesh_1"), canonical);
    EXPECT_NE(makeAssetId("game://models/helmet.gltf"), canonical);
    EXPECT_NE(makeAssetId("engine://models/helmet.gltf#mesh_0"), canonical);
}

TEST(AssetIdTest, InvalidUrisYieldInvalidId)
{
    EXPECT_EQ(makeAssetId(""), kInvalidAssetId);
    EXPECT_EQ(makeAssetId("models/helmet.gltf"), kInvalidAssetId);
    EXPECT_EQ(makeAssetId("game://"), kInvalidAssetId);
    EXPECT_EQ(makeAssetId("game://../outside.gltf"), kInvalidAssetId);
    EXPECT_EQ(makeAssetId("game://C:/Windows/system.ini"), kInvalidAssetId);
}

TEST(AssetIdTest, NormalizeWritesCanonicalForm)
{
    gp::PathBuffer normalized{};
    ASSERT_TRUE(normalizeAssetUri("Game://models\\sub/../helmet.gltf#Mesh_0", normalized));
    EXPECT_EQ(normalized.view(), gp::StringView("game://models/helmet.gltf#Mesh_0"));
}

}   // namespace gp::asset::tests
