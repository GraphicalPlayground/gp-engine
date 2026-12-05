// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "AssetBlobWriter.hpp"
#include "CookContext.hpp"
#include "DerivedDataCache.hpp"
#include "format/AssetBlobValidation.hpp"
#include "manifest/AssetManifest.hpp"
#include "ManifestWriter.hpp"
#include "vfs/MemoryMountBackend.hpp"
#include "vfs/VirtualFileSystem.hpp"
#include <gtest/gtest.h>

namespace gp::cooker::tests
{

namespace
{

/// @brief Mounts an in-memory `cache://` so DDC tests never touch the disk.
class CookerBaseDdcTest : public ::testing::Test
{
protected:
    vfs::MemoryMountBackend m_memory{ "[memory:cooker_base_tests]" };

    void SetUp() override
    {
        vfs::VirtualFileSystem::shutdown();
        ASSERT_TRUE(
            vfs::VirtualFileSystem::mountBackend(
                "cache://", &m_memory, vfs::MountPriority::Base, vfs::MountAccess::ReadWrite
            )
                .hasValue()
        );
    }

    void TearDown() override
    {
        vfs::VirtualFileSystem::shutdown();
    }
};

/// @brief Builds a small mesh-typed blob with two chunks and one dependency.
gp::Vector<UInt8> makeBlob(const asset::AssetId id, const UInt64 sourceHash, const UInt32 cookerVersion)
{
    const UInt32 layout[3]{ 1u, 2u, 3u };
    const UInt8 indices[5]{ 9u, 8u, 7u, 6u, 5u };

    AssetBlobWriter writer(asset::AssetType::Mesh, id, sourceHash, cookerVersion);
    writer.addDependency(77u);
    writer.addDependency(77u);
    writer.addDependency(asset::kInvalidAssetId);
    writer.addChunkOf(asset::ChunkType::MeshLayout, gp::ConstVectorView<UInt32>(layout));
    writer.addChunk(asset::ChunkType::IndexBuffer, gp::ConstVectorView<UInt8>(indices));
    return writer.finish();
}

}   // namespace

TEST(CookerBaseTest, BlobWriterRoundTripsThroughAssetValidator)
{
    const gp::Vector<UInt8> blob = makeBlob(42u, 0xBEEFu, 3u);

    asset::AssetBlobView view{};
    ASSERT_EQ(asset::validateAssetBlob(blob, asset::AssetType::Mesh, view), asset::AssetBlobError::None);
    EXPECT_EQ(view.getHeader().assetId, 42u);
    EXPECT_EQ(view.getHeader().sourceHash, 0xBEEFu);
    EXPECT_EQ(view.getHeader().cookerVersion, 3u);
    ASSERT_EQ(view.getDependencies().size(), 1u);
    EXPECT_EQ(view.getDependencies()[0], 77u);
    ASSERT_EQ(view.getChunks().size(), 2u);

    gp::ConstVectorView<UInt32> layout{};
    ASSERT_TRUE(asset::viewChunkAs(view.getRawChunkBytes(asset::ChunkType::MeshLayout), layout));
    ASSERT_EQ(layout.size(), 3u);
    EXPECT_EQ(layout[2], 3u);

    const gp::ConstVectorView<UInt8> indices = view.getRawChunkBytes(asset::ChunkType::IndexBuffer);
    ASSERT_EQ(indices.size(), 5u);
    EXPECT_EQ(indices[0], 9u);
    EXPECT_EQ(indices[4], 5u);
    for (const asset::AssetBlobChunk& chunk: view.getChunks())
    {
        EXPECT_EQ(chunk.offset % asset::kAssetBlobAlignment, 0u);
    }
}

TEST(CookerBaseTest, EmptyBlobIsValid)
{
    const AssetBlobWriter writer(asset::AssetType::Scene, 1u, 0u, 0u);
    const gp::Vector<UInt8> blob = writer.finish();

    asset::AssetBlobView view{};
    ASSERT_EQ(asset::validateAssetBlob(blob, asset::AssetType::Scene, view), asset::AssetBlobError::None);
    EXPECT_TRUE(view.getChunks().isEmpty());
    EXPECT_TRUE(view.getDependencies().isEmpty());
}

TEST(CookerBaseTest, ManifestRoundTripsThroughAssetManifest)
{
    ManifestWriter writer{};
    EXPECT_TRUE(writer.add(30u, asset::AssetType::Texture, "cache://cooked/b.gptx"));
    EXPECT_TRUE(writer.add(10u, asset::AssetType::Mesh, "cache://cooked/a.gpms"));
    EXPECT_TRUE(writer.add(10u, asset::AssetType::Mesh, "cache://cooked/a.gpms"));    // Same row: accepted.
    EXPECT_FALSE(writer.add(10u, asset::AssetType::Mesh, "cache://cooked/z.gpms"));   // Same id, other path.
    EXPECT_FALSE(writer.add(asset::kInvalidAssetId, asset::AssetType::Mesh, "x"));

    asset::AssetManifest manifest{};
    ASSERT_TRUE(manifest.load(writer.finish(99u, 1u)));
    ASSERT_EQ(manifest.getEntries().size(), 2u);
    EXPECT_EQ(manifest.getEntries()[0].id, 10u);   // Sorted by id.

    const asset::AssetManifestEntry* const texture = manifest.find(30u);
    ASSERT_NE(texture, nullptr);
    EXPECT_EQ(texture->type, asset::AssetType::Texture);
    EXPECT_EQ(manifest.getPath(*texture), gp::StringView("cache://cooked/b.gptx"));
    EXPECT_EQ(manifest.find(20u), nullptr);
}

TEST(CookerBaseTest, ManifestRejectsPathOutsideStringPool)
{
    ManifestWriter writer{};
    ASSERT_TRUE(writer.add(10u, asset::AssetType::Mesh, "cache://cooked/a.gpms"));
    gp::Vector<UInt8> blob = writer.finish(99u, 1u);

    asset::AssetBlobView view{};
    ASSERT_EQ(asset::validateAssetBlob(blob, asset::AssetType::Manifest, view), asset::AssetBlobError::None);
    const asset::AssetBlobChunk* const entries = view.findChunk(asset::ChunkType::ManifestEntries);
    ASSERT_NE(entries, nullptr);
    reinterpret_cast<asset::AssetManifestEntry*>(blob.data() + entries->offset)->pathLength = 4096u;

    asset::AssetManifest manifest{};
    EXPECT_FALSE(manifest.load(blob));
    EXPECT_TRUE(manifest.getEntries().isEmpty());
}

TEST(CookerBaseTest, CookContextRegistersIdsAndKeysOnPlatformSettingsAndSource)
{
    CookContext context(CookPlatform::DesktopBC);
    const asset::AssetId id = context.registerAsset("game://models/helmet.gltf#mesh_0");
    ASSERT_NE(id, asset::kInvalidAssetId);
    EXPECT_EQ(context.registerAsset("GAME://models/./helmet.gltf#mesh_0"), id);
    EXPECT_EQ(context.findAssetUri(id), gp::StringView("game://models/helmet.gltf#mesh_0"));
    EXPECT_EQ(context.registerAsset("not a uri"), asset::kInvalidAssetId);

    const UInt8 source[4]{ 1u, 2u, 3u, 4u };
    const UInt8 settingsA[2]{ 1u, 0u };
    const UInt8 settingsB[2]{ 2u, 0u };
    const UInt64 key = context.makeSourceHash(source, settingsA);
    EXPECT_EQ(context.makeSourceHash(source, settingsA), key);
    EXPECT_NE(context.makeSourceHash(source, settingsB), key);
    EXPECT_NE(CookContext(CookPlatform::MobileASTC).makeSourceHash(source, settingsA), key);

    const UInt8 otherSource[4]{ 1u, 2u, 3u, 5u };
    EXPECT_NE(context.makeSourceHash(otherSource, settingsA), key);
}

TEST_F(CookerBaseDdcTest, BlobUriUsesHexIdAndLowercaseTypeExtension)
{
    const DerivedDataCache cache{};
    EXPECT_EQ(
        cache.makeBlobUri(0xAB0C68BA02CFDA99ull, asset::AssetType::Mesh).view(),
        gp::StringView("cache://cooked/ab0c68ba02cfda99.gpms")
    );
    EXPECT_EQ(
        cache.makeBlobUri(1u, asset::AssetType::Texture).view(), gp::StringView("cache://cooked/0000000000000001.gptx")
    );
}

TEST_F(CookerBaseDdcTest, HitOnlyWhenKeyMatches)
{
    const DerivedDataCache cache{};
    gp::Vector<UInt8> loaded{};

    EXPECT_FALSE(cache.tryLoad(42u, asset::AssetType::Mesh, 0xBEEFu, 3u, loaded));   // Nothing stored yet.

    const gp::Vector<UInt8> blob = makeBlob(42u, 0xBEEFu, 3u);
    ASSERT_TRUE(cache.store(asset::AssetType::Mesh, blob));

    ASSERT_TRUE(cache.tryLoad(42u, asset::AssetType::Mesh, 0xBEEFu, 3u, loaded));
    ASSERT_EQ(loaded.size(), blob.size());
    EXPECT_EQ(loaded[loaded.size() - 1u], blob[blob.size() - 1u]);

    EXPECT_FALSE(cache.tryLoad(42u, asset::AssetType::Mesh, 0xBEEEu, 3u, loaded));      // Source or settings changed.
    EXPECT_TRUE(loaded.isEmpty());
    EXPECT_FALSE(cache.tryLoad(42u, asset::AssetType::Mesh, 0xBEEFu, 4u, loaded));      // Cooker version bumped.
    EXPECT_FALSE(cache.tryLoad(43u, asset::AssetType::Mesh, 0xBEEFu, 3u, loaded));      // Other asset.
    EXPECT_FALSE(cache.tryLoad(42u, asset::AssetType::Texture, 0xBEEFu, 3u, loaded));   // Other type / extension.
}

TEST_F(CookerBaseDdcTest, CorruptEntryIsAMissAndInvalidBlobIsNotStored)
{
    const DerivedDataCache cache{};
    gp::Vector<UInt8> blob = makeBlob(42u, 0xBEEFu, 3u);
    ASSERT_TRUE(cache.store(asset::AssetType::Mesh, blob));

    const gp::PathBuffer uri = cache.makeBlobUri(42u, asset::AssetType::Mesh);
    ASSERT_TRUE(vfs::VirtualFileSystem::writeAllBytes(uri.view(), blob.data(), blob.size() - 16u).hasValue());

    gp::Vector<UInt8> loaded{};
    EXPECT_FALSE(cache.tryLoad(42u, asset::AssetType::Mesh, 0xBEEFu, 3u, loaded));

    blob[0] = 0u;   // Breaks the magic.
    EXPECT_FALSE(cache.store(asset::AssetType::Mesh, blob));
}

}   // namespace gp::cooker::tests
