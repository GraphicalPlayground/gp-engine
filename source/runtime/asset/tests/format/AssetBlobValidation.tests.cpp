// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "format/AssetBlobValidation.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "format/MaterialBlob.hpp"
#include "format/SceneBlob.hpp"
#include "memory/Memory.hpp"
#include <gtest/gtest.h>

namespace gp::asset::tests
{

namespace
{

constexpr UInt32 kDependencyOffset = 64u;
constexpr UInt32 kChunkTableOffset = 80u;
constexpr UInt64 kPayloadOffset = 128u;
constexpr UInt64 kPayloadSize = 24u;
constexpr UInt64 kBlobSize = kPayloadOffset + 32u;

/// @brief Hand-built texture blob: one dependency, two chunks (a known one and an unknown future one).
struct TestBlob
{
    gp::Vector<UInt8> bytes{};

    TestBlob()
    {
        bytes.resize(kBlobSize, 0u);

        AssetBlobHeader header{};
        header.magic = static_cast<UInt32>(AssetType::Texture);
        header.cookerVersion = 3u;
        header.assetId = 0x1234ull;
        header.sourceHash = 0x5678ull;
        header.dependencyCount = 1u;
        header.dependencyOffset = kDependencyOffset;
        header.chunkCount = 1u;
        header.chunkTableOffset = kChunkTableOffset;
        header.totalSize = kBlobSize;
        gp::memory::copyMemory(bytes.data(), &header, sizeof(header));

        const AssetId dependency = 0xABCDull;
        gp::memory::copyMemory(bytes.data() + kDependencyOffset, &dependency, sizeof(dependency));

        AssetBlobChunk chunk{};
        chunk.type = ChunkType::MipTail;
        chunk.offset = kPayloadOffset;
        chunk.storedSize = kPayloadSize;
        chunk.rawSize = kPayloadSize;
        gp::memory::copyMemory(bytes.data() + kChunkTableOffset, &chunk, sizeof(chunk));

        for (UInt64 i = 0u; i < kPayloadSize; ++i)
        {
            bytes[kPayloadOffset + i] = static_cast<UInt8>(i);
        }
    }

    AssetBlobHeader& header()
    {
        return *reinterpret_cast<AssetBlobHeader*>(bytes.data());
    }

    AssetBlobChunk& chunk()
    {
        return *reinterpret_cast<AssetBlobChunk*>(bytes.data() + kChunkTableOffset);
    }

    AssetBlobError validate(const AssetType type = AssetType::Texture) const
    {
        AssetBlobView view{};
        return validateAssetBlob(bytes, type, view);
    }
};

}   // namespace

TEST(AssetBlobTest, ValidBlobExposesTablesAndChunks)
{
    const TestBlob blob{};
    AssetBlobView view{};
    ASSERT_EQ(validateAssetBlob(blob.bytes, AssetType::Texture, view), AssetBlobError::None);

    EXPECT_EQ(view.getHeader().assetId, 0x1234ull);
    EXPECT_EQ(view.getHeader().cookerVersion, 3u);
    ASSERT_EQ(view.getDependencies().size(), 1u);
    EXPECT_EQ(view.getDependencies()[0], 0xABCDull);

    const AssetBlobChunk* const mipTail = view.findChunk(ChunkType::MipTail);
    ASSERT_NE(mipTail, nullptr);
    const gp::ConstVectorView<UInt8> payload = view.getChunkBytes(*mipTail);
    ASSERT_EQ(payload.size(), kPayloadSize);
    EXPECT_EQ(payload[5], 5u);
    EXPECT_EQ(view.findChunk(ChunkType::MeshLayout), nullptr);
}

TEST(AssetBlobTest, UnknownChunkTypeIsSkippedNotRejected)
{
    TestBlob blob{};
    blob.chunk().type = static_cast<ChunkType>(0x7777u);

    AssetBlobView view{};
    ASSERT_EQ(validateAssetBlob(blob.bytes, AssetType::Texture, view), AssetBlobError::None);
    EXPECT_EQ(view.findChunk(ChunkType::MipTail), nullptr);
}

TEST(AssetBlobTest, EachCorruptedHeaderFieldIsRejected)
{
    {
        TestBlob blob{};
        blob.header().magic = static_cast<UInt32>(AssetType::Mesh);
        EXPECT_EQ(blob.validate(), AssetBlobError::BadMagic);
    }
    {
        const TestBlob blob{};
        EXPECT_EQ(blob.validate(AssetType::Mesh), AssetBlobError::BadMagic);
    }
    {
        TestBlob blob{};
        blob.header().formatVersion = kAssetBlobFormatVersion + 1u;
        EXPECT_EQ(blob.validate(), AssetBlobError::BadVersion);
    }
    {
        TestBlob blob{};
        blob.header().headerSize = 48u;
        EXPECT_EQ(blob.validate(), AssetBlobError::BadHeaderSize);
    }
    {
        TestBlob blob{};
        blob.header().totalSize = kBlobSize + 16u;
        EXPECT_EQ(blob.validate(), AssetBlobError::SizeMismatch);
    }
    {
        TestBlob blob{};
        blob.bytes.resize(kBlobSize - 16u);
        EXPECT_EQ(blob.validate(), AssetBlobError::SizeMismatch);
    }
    {
        TestBlob blob{};
        blob.bytes.resize(32u);
        EXPECT_EQ(blob.validate(), AssetBlobError::TooSmall);
    }
}

TEST(AssetBlobTest, EachCorruptedTableFieldIsRejected)
{
    {
        TestBlob blob{};
        blob.header().dependencyOffset = 8u;   // Overlaps the header.
        EXPECT_EQ(blob.validate(), AssetBlobError::BadDependencyTable);
    }
    {
        TestBlob blob{};
        blob.header().dependencyOffset = kDependencyOffset + 4u;   // Misaligned.
        EXPECT_EQ(blob.validate(), AssetBlobError::BadDependencyTable);
    }
    {
        TestBlob blob{};
        blob.header().dependencyCount = 0x40000000u;   // count * 8 overflows 32 bits and runs past the file.
        EXPECT_EQ(blob.validate(), AssetBlobError::BadDependencyTable);
    }
    {
        TestBlob blob{};
        blob.header().chunkTableOffset = static_cast<UInt32>(kBlobSize);
        EXPECT_EQ(blob.validate(), AssetBlobError::BadChunkTable);
    }
    {
        TestBlob blob{};
        blob.header().chunkCount = 0xFFFFFFFFu;
        EXPECT_EQ(blob.validate(), AssetBlobError::BadChunkTable);
    }
}

TEST(AssetBlobTest, EachCorruptedChunkFieldIsRejected)
{
    {
        TestBlob blob{};
        blob.chunk().offset = 16u;   // Inside the header.
        EXPECT_EQ(blob.validate(), AssetBlobError::BadChunkRange);
    }
    {
        TestBlob blob{};
        blob.chunk().offset = kPayloadOffset + 8u;   // Not 16-byte aligned.
        EXPECT_EQ(blob.validate(), AssetBlobError::BadChunkRange);
    }
    {
        TestBlob blob{};
        blob.chunk().storedSize = 33u;   // Past the end.
        blob.chunk().rawSize = 33u;
        EXPECT_EQ(blob.validate(), AssetBlobError::BadChunkRange);
    }
    {
        TestBlob blob{};
        blob.chunk().offset = 0xFFFFFFFFFFFFFFF0ull;   // offset + size wraps around.
        EXPECT_EQ(blob.validate(), AssetBlobError::BadChunkRange);
    }
    {
        TestBlob blob{};
        blob.chunk().compression = static_cast<ChunkCompression>(9u);
        EXPECT_EQ(blob.validate(), AssetBlobError::BadCompression);
    }
    {
        TestBlob blob{};
        blob.chunk().rawSize = kPayloadSize * 2u;   // Uncompressed, so raw must equal stored.
        EXPECT_EQ(blob.validate(), AssetBlobError::BadCompression);
    }
}

TEST(AssetBlobTest, MisalignedBufferIsRejected)
{
    const TestBlob blob{};
    gp::Vector<UInt8> shifted{};
    shifted.resize(blob.bytes.size() + 1u, 0u);
    gp::memory::copyMemory(shifted.data() + 1u, blob.bytes.data(), blob.bytes.size());

    AssetBlobView view{};
    const gp::ConstVectorView<UInt8> misaligned(shifted.data() + 1u, blob.bytes.size());
    EXPECT_EQ(validateAssetBlob(misaligned, AssetType::Texture, view), AssetBlobError::Misaligned);
}

TEST(AssetBlobTest, MaterialChunkRoundTripsAndRejectsCorruption)
{
    MaterialBlobData source{};
    source.textures[0] = 42u;
    source.roughnessFactor = 0.25f;
    source.alphaMode = MaterialAlphaMode::Mask;

    MaterialBlobData read{};
    const gp::ConstVectorView<UInt8> bytes(reinterpret_cast<const UInt8*>(&source), sizeof(source));
    ASSERT_TRUE(readMaterialChunk(bytes, read));
    EXPECT_EQ(read.textures[0], 42u);
    EXPECT_FLOAT_EQ(read.roughnessFactor, 0.25f);
    EXPECT_EQ(read.alphaMode, MaterialAlphaMode::Mask);

    EXPECT_FALSE(readMaterialChunk(bytes.slice(0u, sizeof(source) - 8u), read));

    MaterialBlobData corrupt = source;
    corrupt.alphaMode = static_cast<MaterialAlphaMode>(7u);
    const gp::ConstVectorView<UInt8> corruptBytes(reinterpret_cast<const UInt8*>(&corrupt), sizeof(corrupt));
    EXPECT_FALSE(readMaterialChunk(corruptBytes, read));
}

TEST(AssetBlobTest, SceneChunkValidatesEveryCrossReference)
{
    SceneBlobHeader header{};
    header.entityCount = 2u;
    header.materialRefCount = 1u;
    header.lightCount = 1u;
    header.cameraCount = 1u;

    gp::Vector<UInt64> storage{};   // UInt64 storage keeps the chunk 8-byte aligned.
    storage.resize(static_cast<gp::USize>(computeSceneChunkSize(header) / 8u), 0u);
    UInt8* const bytes = reinterpret_cast<UInt8*>(storage.data());

    SceneEntity root{};
    root.mesh = 7u;
    root.materialCount = 1u;
    SceneEntity child{};
    child.parentIndex = 0;
    child.lightIndex = 0;
    child.cameraIndex = 0;

    UInt8* cursor = bytes;
    gp::memory::copyMemory(cursor, &header, sizeof(header));
    cursor += sizeof(header);
    gp::memory::copyMemory(cursor, &root, sizeof(root));
    SceneEntity* const childSlot = reinterpret_cast<SceneEntity*>(cursor + sizeof(root));
    gp::memory::copyMemory(childSlot, &child, sizeof(child));

    const gp::ConstVectorView<UInt8> chunk(bytes, storage.size() * 8u);
    SceneBlobView view{};
    ASSERT_TRUE(readSceneChunk(chunk, view));
    EXPECT_EQ(view.entities.size(), 2u);
    EXPECT_EQ(view.entities[0].mesh, 7u);
    EXPECT_EQ(view.lights.size(), 1u);
    EXPECT_EQ(view.cameras.size(), 1u);

    EXPECT_FALSE(readSceneChunk(chunk.slice(0u, chunk.size() - 8u), view));

    childSlot->parentIndex = 1;   // Self-parent: parents must come first.
    EXPECT_FALSE(readSceneChunk(chunk, view));
    childSlot->parentIndex = 0;

    childSlot->lightIndex = 1;
    EXPECT_FALSE(readSceneChunk(chunk, view));
    childSlot->lightIndex = 0;

    childSlot->cameraIndex = 5;
    EXPECT_FALSE(readSceneChunk(chunk, view));
    childSlot->cameraIndex = 0;

    childSlot->firstMaterial = 1u;
    childSlot->materialCount = 1u;
    EXPECT_FALSE(readSceneChunk(chunk, view));
    childSlot->materialCount = 0u;

    EXPECT_TRUE(readSceneChunk(chunk, view));
}

}   // namespace gp::asset::tests
