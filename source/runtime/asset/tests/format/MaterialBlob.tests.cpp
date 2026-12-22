// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "format/MaterialBlob.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "hashing/XxHash.hpp"
#include <gtest/gtest.h>

namespace gp::asset::tests
{

namespace
{

constexpr gp::StringView kHlsl = "void evaluateMaterialPixel() {}\n";

/// @brief Writes a chunk with one vector and one texture parameter.
gp::Vector<UInt8> writeTwoParameterChunk()
{
    gp::hashing::XxHash64 hasher{};
    hasher.update(static_cast<const void*>(kHlsl.data()), kHlsl.size());

    MaterialShaderBlobHeader header{};
    header.shaderHash = hasher.finalize();
    header.permutationFlags = 1u;
    header.parameterVectorCount = 1u;
    header.textureParameterCount = 1u;

    MaterialParameterBlobEntry entries[2]{};
    entries[0].name = "BaseColorFactor";
    entries[0].record.kind = MaterialParameterKind::Vector;
    entries[0].record.value[2] = 0.5f;
    entries[1].name = "Normal";
    entries[1].record.kind = MaterialParameterKind::Texture;
    entries[1].record.textureFallback = MaterialTextureFallback::FlatNormal;
    entries[1].record.texture = 77u;

    gp::Vector<UInt8> bytes;
    writeMaterialShaderChunk(header, gp::ConstVectorView<MaterialParameterBlobEntry>(entries, 2u), kHlsl, bytes);
    return bytes;
}

}   // namespace

TEST(MaterialShaderChunkTest, RoundTripsRecordsNamesAndHlsl)
{
    const gp::Vector<UInt8> bytes = writeTwoParameterChunk();

    MaterialShaderChunkView view{};
    ASSERT_TRUE(readMaterialShaderChunk(gp::ConstVectorView<UInt8>(bytes.data(), bytes.size()), view));
    EXPECT_EQ(view.header.permutationFlags, 1u);
    ASSERT_EQ(view.parameters.size(), 2u);
    EXPECT_EQ(getMaterialParameterName(view.names, view.parameters[0]), gp::StringView("BaseColorFactor"));
    EXPECT_EQ(getMaterialParameterName(view.names, view.parameters[1]), gp::StringView("Normal"));
    EXPECT_FLOAT_EQ(view.parameters[0].value[2], 0.5f);
    EXPECT_EQ(view.parameters[1].texture, 77u);
    EXPECT_EQ(view.parameters[1].textureFallback, MaterialTextureFallback::FlatNormal);
    EXPECT_EQ(view.hlsl, kHlsl);
}

TEST(MaterialShaderChunkTest, RejectsTruncationHashMismatchAndBadSlots)
{
    const gp::Vector<UInt8> bytes = writeTwoParameterChunk();
    MaterialShaderChunkView view{};

    // Truncated: the declared sizes no longer add up.
    EXPECT_FALSE(readMaterialShaderChunk(gp::ConstVectorView<UInt8>(bytes.data(), bytes.size() - 1u), view));

    // One flipped HLSL byte: the stored hash no longer matches.
    gp::Vector<UInt8> corruptHlsl = bytes;
    corruptHlsl[corruptHlsl.size() - 2u] ^= 0x20u;
    EXPECT_FALSE(readMaterialShaderChunk(gp::ConstVectorView<UInt8>(corruptHlsl.data(), corruptHlsl.size()), view));

    // A vector slot past `parameterVectorCount` would read another material's block.
    gp::Vector<UInt8> badSlot = bytes;
    badSlot[sizeof(MaterialShaderBlobHeader) + offsetof(MaterialParameterBlobRecord, slot)] = 1u;
    EXPECT_FALSE(readMaterialShaderChunk(gp::ConstVectorView<UInt8>(badSlot.data(), badSlot.size()), view));

    // A name running past the name bytes.
    gp::Vector<UInt8> badName = bytes;
    badName[sizeof(MaterialShaderBlobHeader) + offsetof(MaterialParameterBlobRecord, nameLength)] = 200u;
    EXPECT_FALSE(readMaterialShaderChunk(gp::ConstVectorView<UInt8>(badName.data(), badName.size()), view));
}

}   // namespace gp::asset::tests
