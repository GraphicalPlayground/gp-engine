// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "GltfImporter.hpp"
#include "ClusterDagCooker.hpp"
#include "ClusterPageCooker.hpp"
#include "CookContext.hpp"
#include "DerivedDataCache.hpp"
#include "format/AssetBlobValidation.hpp"
#include "format/MaterialBlob.hpp"
#include "format/SceneBlob.hpp"
#include "geometry/MeshLayout.hpp"
#include "manifest/AssetManifest.hpp"
#include "ManifestWriter.hpp"
#include "memory/Memory.hpp"
#include "texture/TextureLayout.hpp"
#include "vfs/MemoryMountBackend.hpp"
#include "vfs/VirtualFileSystem.hpp"
#include <gtest/gtest.h>

namespace gp::cooker::tests
{

namespace
{

constexpr gp::StringView kSourceUri = "game://models/tiny/Tiny.gltf";

// Node 0 is a translated root; node 1, its child, draws mesh 0; node 2 is a camera. Mesh 0 has two triangle
// primitives, so two sections. Material 0 uses images 0 (base color), 1 (normal) and 2 (metallic-roughness only);
// material 1 carries the layered BSDF closure extensions.
constexpr gp::StringView kGltf = R"({
  "asset": { "version": "2.0" },
  "extensionsUsed": [ "KHR_materials_clearcoat", "KHR_materials_sheen", "KHR_materials_anisotropy",
                      "KHR_materials_iridescence" ],
  "scene": 0,
  "scenes": [ { "nodes": [ 0, 2 ] } ],
  "nodes": [
    { "translation": [ 10.0, 0.0, 0.0 ], "children": [ 1 ] },
    { "mesh": 0, "scale": [ 2.0, 2.0, 2.0 ] },
    { "camera": 0 }
  ],
  "cameras": [ { "type": "perspective", "perspective": { "yfov": 0.5, "znear": 0.25 } } ],
  "meshes": [ { "primitives": [
    { "attributes": { "POSITION": 0 }, "material": 0 },
    { "attributes": { "POSITION": 1 }, "material": 1 }
  ] } ],
  "materials": [
    { "pbrMetallicRoughness": { "baseColorTexture": { "index": 0 }, "metallicRoughnessTexture": { "index": 2 },
                                "roughnessFactor": 0.25 },
      "normalTexture": { "index": 1 } },
    { "pbrMetallicRoughness": { "baseColorFactor": [ 1.0, 0.5, 0.25, 1.0 ] },
      "extensions": {
        "KHR_materials_clearcoat": { "clearcoatFactor": 0.75, "clearcoatRoughnessFactor": 0.1 },
        "KHR_materials_sheen": { "sheenColorFactor": [ 0.5, 0.25, 0.125 ], "sheenRoughnessFactor": 0.4 },
        "KHR_materials_anisotropy": { "anisotropyStrength": 0.6, "anisotropyRotation": 1.5 },
        "KHR_materials_iridescence": { "iridescenceFactor": 1.0, "iridescenceIor": 1.4,
                                       "iridescenceThicknessMaximum": 450.0 } } }
  ],
  "textures": [ { "source": 0 }, { "source": 1 }, { "source": 2 } ],
  "images": [ { "uri": "color.tga" }, { "uri": "normal.tga" }, { "uri": "mr.tga" } ],
  "buffers": [ { "uri": "Tiny.bin", "byteLength": 72 } ],
  "bufferViews": [ { "buffer": 0, "byteLength": 72 } ],
  "accessors": [
    { "bufferView": 0, "byteOffset": 0, "componentType": 5126, "count": 3, "type": "VEC3",
      "min": [ 0.0, 0.0, 0.0 ], "max": [ 1.0, 1.0, 0.0 ] },
    { "bufferView": 0, "byteOffset": 36, "componentType": 5126, "count": 3, "type": "VEC3",
      "min": [ 0.0, 0.0, 1.0 ], "max": [ 1.0, 1.0, 1.0 ] }
  ]
})";

constexpr gp::StringView kMappedUri = "game://models/tiny/Mapped.gltf";

// One double-sided triangle whose textures all read TEXCOORD_1 through one transform, occlusion aside; the node's
// quaternion is rounded to three decimals, as many exporters write it.
constexpr gp::StringView kMappedGltf = R"({
  "asset": { "version": "2.0" },
  "extensionsUsed": [ "KHR_texture_transform", "KHR_materials_clearcoat" ],
  "scene": 0,
  "scenes": [ { "nodes": [ 0 ] } ],
  "nodes": [ { "mesh": 0, "rotation": [ 0.0, 0.0, 0.707, 0.707 ] } ],
  "meshes": [ { "primitives": [
    { "attributes": { "POSITION": 0, "TEXCOORD_0": 1, "TEXCOORD_1": 2 }, "material": 0 } ] } ],
  "materials": [
    { "doubleSided": true,
      "pbrMetallicRoughness": {
        "baseColorTexture": { "index": 0, "texCoord": 0, "extensions": { "KHR_texture_transform": {
          "offset": [ 0.5, 0.25 ], "rotation": 1.5707963, "scale": [ 2.0, 3.0 ], "texCoord": 1 } } },
        "metallicRoughnessTexture": { "index": 1, "texCoord": 1, "extensions": { "KHR_texture_transform": {
          "offset": [ 0.5, 0.25 ], "rotation": 1.5707963, "scale": [ 2.0, 3.0 ] } } } },
      "occlusionTexture": { "index": 0 },
      "extensions": { "KHR_materials_clearcoat": { "clearcoatFactor": 0.5, "clearcoatTexture": { "index": 0 } } } } ],
  "textures": [ { "source": 0 }, { "source": 1 } ],
  "images": [ { "uri": "color.tga" }, { "uri": "mr.tga" } ],
  "buffers": [ { "uri": "Mapped.bin", "byteLength": 84 } ],
  "bufferViews": [ { "buffer": 0, "byteLength": 84 } ],
  "accessors": [
    { "bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3",
      "min": [ 0.0, 0.0, 0.0 ], "max": [ 1.0, 1.0, 0.0 ] },
    { "bufferView": 0, "byteOffset": 36, "componentType": 5126, "count": 3, "type": "VEC2" },
    { "bufferView": 0, "byteOffset": 60, "componentType": 5126, "count": 3, "type": "VEC2" }
  ]
})";

constexpr gp::StringView kSkinnedUri = "game://models/tiny/Skinned.gltf";

// Node 0 draws mesh 0 with skin 0; node 1 is the root joint and node 2, its child, the second joint. Joints are
// UNSIGNED_BYTE, weights FLOAT; joint 1's inverse bind matrix translates by -1 on x.
constexpr gp::StringView kSkinnedGltf = R"({
  "asset": { "version": "2.0" },
  "scene": 0,
  "scenes": [ { "nodes": [ 0, 1 ] } ],
  "nodes": [
    { "mesh": 0, "skin": 0 },
    { "children": [ 2 ] },
    { "translation": [ 1.0, 0.0, 0.0 ] }
  ],
  "skins": [ { "joints": [ 1, 2 ], "inverseBindMatrices": 3 } ],
  "meshes": [ { "primitives": [ { "attributes": { "POSITION": 0, "JOINTS_0": 1, "WEIGHTS_0": 2 } } ] } ],
  "buffers": [ { "uri": "Skinned.bin", "byteLength": 224 } ],
  "bufferViews": [ { "buffer": 0, "byteLength": 224 } ],
  "accessors": [
    { "bufferView": 0, "byteOffset": 0, "componentType": 5126, "count": 3, "type": "VEC3",
      "min": [ 0.0, 0.0, 0.0 ], "max": [ 1.0, 1.0, 0.0 ] },
    { "bufferView": 0, "byteOffset": 36, "componentType": 5121, "count": 3, "type": "VEC4" },
    { "bufferView": 0, "byteOffset": 48, "componentType": 5126, "count": 3, "type": "VEC4" },
    { "bufferView": 0, "byteOffset": 96, "componentType": 5126, "count": 2, "type": "MAT4" }
  ]
})";

/// @brief Mounts in-memory `game://` and `cache://` and writes the tiny glTF and its files into them.
class GltfImporterTest : public ::testing::Test
{
protected:
    vfs::MemoryMountBackend m_game{ "[memory:gltf_importer_game]" };
    vfs::MemoryMountBackend m_cache{ "[memory:gltf_importer_cache]" };

    void SetUp() override
    {
        vfs::VirtualFileSystem::shutdown();
        ASSERT_TRUE(
            vfs::VirtualFileSystem::mountBackend(
                "game://", &m_game, vfs::MountPriority::Base, vfs::MountAccess::ReadWrite
            )
                .hasValue()
        );
        ASSERT_TRUE(
            vfs::VirtualFileSystem::mountBackend(
                "cache://", &m_cache, vfs::MountPriority::Base, vfs::MountAccess::ReadWrite
            )
                .hasValue()
        );

        ASSERT_TRUE(vfs::VirtualFileSystem::createDirectoryTree("game://models/tiny").hasValue());
        writeFile("game://models/tiny/Tiny.gltf", kGltf.data(), kGltf.size());
        const Float32 positions[18]{ 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 1, 0, 1, 0, 1, 1 };
        writeFile("game://models/tiny/Tiny.bin", positions, sizeof(positions));
        writeTga("game://models/tiny/color.tga", 200u, 100u, 50u);
        writeTga("game://models/tiny/normal.tga", 128u, 128u, 255u);
        writeTga("game://models/tiny/mr.tga", 0u, 64u, 192u);   // R unused by glTF: must not become occlusion.

        writeFile("game://models/tiny/Mapped.gltf", kMappedGltf.data(), kMappedGltf.size());
        const Float32 mapped[21]{ 0, 0, 0, 1, 0, 0, 0, 1, 0, 9, 9, 8, 8, 7, 7, 0, 0, 1, 0, 0, 1 };
        writeFile("game://models/tiny/Mapped.bin", mapped, sizeof(mapped));

        writeFile("game://models/tiny/Skinned.gltf", kSkinnedGltf.data(), kSkinnedGltf.size());
        UInt8 skinned[224]{};
        const Float32 skinnedPositions[9]{ 0, 0, 0, 1, 0, 0, 0, 1, 0 };
        const UInt8 joints[12]{ 0, 0, 0, 0, 0, 1, 0, 0, 1, 0, 0, 0 };
        const Float32 weights[12]{ 1, 0, 0, 0, 0.25f, 0.75f, 0, 0, 0, 1, 0, 0 };
        Float32 inverseBinds[32]{ 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0,  0, 0, 1,
                                  1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -1, 0, 0, 1 };
        gp::memory::copyMemory(skinned, skinnedPositions, sizeof(skinnedPositions));
        gp::memory::copyMemory(skinned + 36, joints, sizeof(joints));
        gp::memory::copyMemory(skinned + 48, weights, sizeof(weights));
        gp::memory::copyMemory(skinned + 96, inverseBinds, sizeof(inverseBinds));
        writeFile("game://models/tiny/Skinned.bin", skinned, sizeof(skinned));
    }

    void TearDown() override
    {
        vfs::VirtualFileSystem::shutdown();
    }

    /// @brief Writes bytes at a VFS URI.
    static void writeFile(const gp::StringView uri, const void* const data, const USize size)
    {
        ASSERT_TRUE(vfs::VirtualFileSystem::writeAtomic(uri, data, size).hasValue());
    }

    /// @brief Writes a 2x2 uncompressed 32-bit TGA of one RGB color.
    static void writeTga(const gp::StringView uri, const UInt8 r, const UInt8 g, const UInt8 b)
    {
        UInt8 tga[18 + 16]{ 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 0, 2, 0, 32, 8 };
        for (UInt32 texel = 0u; texel < 4u; ++texel)
        {
            UInt8* const bgra = &tga[18 + texel * 4u];
            bgra[0] = b;
            bgra[1] = g;
            bgra[2] = r;
            bgra[3] = 255u;
        }
        writeFile(uri, tga, sizeof(tga));
    }

    /// @brief Imports the tiny glTF on the uncompressed platform.
    asset::AssetId import(ManifestWriter& manifest)
    {
        DerivedDataCache cache{};
        CookContext context(CookPlatform::Uncompressed, &cache);
        return importGltf(kSourceUri, context, manifest);
    }

    /// @brief Reads and validates one cooked blob.
    static void readBlob(
        const asset::AssetId id, const asset::AssetType type, gp::Vector<UInt8>& outBytes, asset::AssetBlobView& outView
    )
    {
        const DerivedDataCache cache{};
        ASSERT_TRUE(vfs::VirtualFileSystem::readAllBytes(cache.makeBlobUri(id, type).view(), outBytes).hasValue());
        ASSERT_EQ(
            asset::validateAssetBlob(gp::ConstVectorView<UInt8>(outBytes.data(), outBytes.size()), type, outView),
            asset::AssetBlobError::None
        );
    }

    /// @brief Id of a sub-asset of the tiny glTF.
    static asset::AssetId subAssetId(const gp::StringView fragment)
    {
        gp::String uri(kSourceUri);
        uri.append(fragment);
        return asset::makeAssetId(uri.view());
    }
};

}   // namespace

TEST_F(GltfImporterTest, SceneKeepsHierarchyTransformsAndSectionMaterials)
{
    ManifestWriter manifest{};
    const asset::AssetId sceneId = import(manifest);
    ASSERT_EQ(sceneId, asset::makeAssetId(kSourceUri));

    gp::Vector<UInt8> bytes{};
    asset::AssetBlobView blob{};
    readBlob(sceneId, asset::AssetType::Scene, bytes, blob);
    asset::SceneBlobView scene{};
    ASSERT_TRUE(asset::readSceneChunk(blob.getRawChunkBytes(asset::ChunkType::Scene), scene));
    ASSERT_EQ(scene.entities.size(), 3u);

    // Depth-first: root, its mesh child, then the camera root. Nothing is rescaled or recentered.
    EXPECT_EQ(scene.entities[0].parentIndex, asset::kSceneNoIndex);
    EXPECT_FLOAT_EQ(scene.entities[0].translation[0], 10.0f);
    EXPECT_EQ(scene.entities[1].parentIndex, 0);
    EXPECT_FLOAT_EQ(scene.entities[1].scale[1], 2.0f);
    EXPECT_EQ(scene.entities[1].mesh, subAssetId("#mesh0"));
    ASSERT_EQ(scene.entities[1].materialCount, 2u);
    EXPECT_EQ(scene.materials[scene.entities[1].firstMaterial], subAssetId("#material0"));
    EXPECT_EQ(scene.materials[scene.entities[1].firstMaterial + 1u], subAssetId("#material1"));
    EXPECT_EQ(scene.entities[2].cameraIndex, 0);
    ASSERT_EQ(scene.cameras.size(), 1u);
    EXPECT_FLOAT_EQ(scene.cameras[0].verticalFov, 0.5f);

    // Primitives became sections of one mesh.
    gp::Vector<UInt8> meshBytes{};
    asset::AssetBlobView meshBlob{};
    readBlob(subAssetId("#mesh0"), asset::AssetType::Mesh, meshBytes, meshBlob);
    rendercore::MeshLayoutHeader layout{};
    const gp::ConstVectorView<UInt8> layoutBytes = meshBlob.getRawChunkBytes(asset::ChunkType::MeshLayout);
    ASSERT_GE(layoutBytes.size(), sizeof(layout));
    gp::memory::copyMemory(&layout, layoutBytes.data(), sizeof(layout));
    EXPECT_EQ(layout.sectionCount, 2u);

    // Every cooked asset is listed in the manifest.
    asset::AssetManifest loaded{};
    ASSERT_TRUE(loaded.load(manifest.finish(1u, 1u)));
    EXPECT_NE(loaded.find(sceneId), nullptr);
    EXPECT_NE(loaded.find(subAssetId("#mesh0")), nullptr);
    EXPECT_NE(loaded.find(subAssetId("#image0.basecolor")), nullptr);
}

TEST_F(GltfImporterTest, CookedGltfMeshEmitsValidClusterDagWithMonotonicErrors)
{
    ManifestWriter manifest{};
    ASSERT_NE(import(manifest), asset::kInvalidAssetId);

    gp::Vector<UInt8> meshBytes{};
    asset::AssetBlobView meshBlob{};
    readBlob(subAssetId("#mesh0"), asset::AssetType::Mesh, meshBytes, meshBlob);

    const gp::ConstVectorView<UInt8> dagBytes = meshBlob.getRawChunkBytes(asset::ChunkType::ClusterDag);
    ASSERT_FALSE(dagBytes.isEmpty());

    ClusterDagData dag{};
    ASSERT_TRUE(deserializeClusterDag(dagBytes, dag));
    EXPECT_EQ(dag.header.rootNodeIndex, 0u);
    EXPECT_GT(dag.header.nodeCount, 0u);
    EXPECT_GT(dag.header.groupCount, 0u);
    EXPECT_GT(dag.header.clusterCount, 0u);
    ASSERT_LT(dag.header.rootGroupIndex, dag.groups.size());
    EXPECT_EQ(dag.groups[dag.header.rootGroupIndex].parentError, rendercore::kClusterDagInfiniteError);

    for (const rendercore::ClusterGroup& group: dag.groups)
    {
        EXPECT_TRUE(rendercore::isClusterErrorMonotonic(group));
    }

    const gp::ConstVectorView<UInt8> pagesBytes = meshBlob.getRawChunkBytes(asset::ChunkType::ClusterPages);
    ASSERT_FALSE(pagesBytes.isEmpty());
    ClusterPagesData pages{};
    ASSERT_TRUE(deserializeClusterPages(pagesBytes, pages));
    EXPECT_TRUE(validateClusterPages(pages, dag));
    EXPECT_NE(
        pages.pages[0u].header.flags & rendercore::ClusterPageFlags::HasAttributes, rendercore::ClusterPageFlags::None
    );
}

TEST_F(GltfImporterTest, TextureUsageComesFromTheMaterialSlot)
{
    ManifestWriter manifest{};
    ASSERT_NE(import(manifest), asset::kInvalidAssetId);

    gp::Vector<UInt8> bytes{};
    asset::AssetBlobView blob{};
    readBlob(subAssetId("#material0"), asset::AssetType::Material, bytes, blob);
    asset::MaterialBlobData material{};
    ASSERT_TRUE(asset::readMaterialChunk(blob.getRawChunkBytes(asset::ChunkType::Material), material));
    EXPECT_FLOAT_EQ(material.roughnessFactor, 0.25f);
    EXPECT_EQ(
        material.textures[static_cast<UInt32>(asset::MaterialTextureSlot::BaseColor)], subAssetId("#image0.basecolor")
    );
    EXPECT_EQ(material.textures[static_cast<UInt32>(asset::MaterialTextureSlot::Normal)], subAssetId("#image1.normal"));
    EXPECT_EQ(
        material.textures[static_cast<UInt32>(asset::MaterialTextureSlot::OcclusionRoughnessMetallic)],
        subAssetId("#ormx.2")
    );

    const auto readTexture =
        [](const asset::AssetId id, gp::Vector<UInt8>& outBytes, rendercore::TextureLayoutHeader& outHeader) -> void
    {
        asset::AssetBlobView textureBlob{};
        readBlob(id, asset::AssetType::Texture, outBytes, textureBlob);
        const gp::ConstVectorView<UInt8> layout = textureBlob.getRawChunkBytes(asset::ChunkType::TextureLayout);
        ASSERT_GE(layout.size(), sizeof(outHeader));
        gp::memory::copyMemory(&outHeader, layout.data(), sizeof(outHeader));
    };
    gp::Vector<UInt8> colorBytes{};
    rendercore::TextureLayoutHeader color{};
    readTexture(subAssetId("#image0.basecolor"), colorBytes, color);
    EXPECT_EQ(color.usage, rendercore::TextureUsage::BaseColor);
    EXPECT_NE(color.flags & rendercore::TextureLayoutFlags::SRGB, rendercore::TextureLayoutFlags::None);

    gp::Vector<UInt8> normalBytes{};
    rendercore::TextureLayoutHeader normal{};
    readTexture(subAssetId("#image1.normal"), normalBytes, normal);
    EXPECT_EQ(normal.usage, rendercore::TextureUsage::Normal);
    EXPECT_EQ(normal.flags & rendercore::TextureLayoutFlags::SRGB, rendercore::TextureLayoutFlags::None);

    // No occlusion map: the ORM texture's R is white, G and B come from the metallic-roughness map.
    gp::Vector<UInt8> ormBytes{};
    asset::AssetBlobView ormBlob{};
    readBlob(subAssetId("#ormx.2"), asset::AssetType::Texture, ormBytes, ormBlob);
    const gp::ConstVectorView<UInt8> tail = ormBlob.getRawChunkBytes(asset::ChunkType::MipTail);
    ASSERT_GE(tail.size(), 4u);   // Mip 0 is a 2x2 RGBA8 tail mip at offset 0.
    EXPECT_EQ(tail[0], 255u);
    EXPECT_EQ(tail[1], 64u);
    EXPECT_EQ(tail[2], 192u);
}

TEST_F(GltfImporterTest, ClosureExtensionsReachTheMaterialChunk)
{
    ManifestWriter manifest{};
    ASSERT_NE(import(manifest), asset::kInvalidAssetId);

    gp::Vector<UInt8> bytes{};
    asset::AssetBlobView blob{};
    readBlob(subAssetId("#material1"), asset::AssetType::Material, bytes, blob);
    asset::MaterialBlobData material{};
    ASSERT_TRUE(asset::readMaterialChunk(blob.getRawChunkBytes(asset::ChunkType::Material), material));
    EXPECT_FLOAT_EQ(material.clearcoatFactor, 0.75f);
    EXPECT_FLOAT_EQ(material.clearcoatRoughnessFactor, 0.1f);
    EXPECT_FLOAT_EQ(material.sheenColorFactor[0], 0.5f);
    EXPECT_FLOAT_EQ(material.sheenColorFactor[2], 0.125f);
    EXPECT_FLOAT_EQ(material.sheenRoughnessFactor, 0.4f);
    EXPECT_FLOAT_EQ(material.anisotropyStrength, 0.6f);
    EXPECT_FLOAT_EQ(material.anisotropyRotation, 1.5f);
    EXPECT_FLOAT_EQ(material.iridescenceFactor, 1.0f);
    EXPECT_FLOAT_EQ(material.iridescenceIor, 1.4f);
    EXPECT_FLOAT_EQ(material.iridescenceThickness, 450.0f);

    // A material without the extensions keeps every closure off.
    readBlob(subAssetId("#material0"), asset::AssetType::Material, bytes, blob);
    ASSERT_TRUE(asset::readMaterialChunk(blob.getRawChunkBytes(asset::ChunkType::Material), material));
    EXPECT_FLOAT_EQ(material.clearcoatFactor, 0.0f);
    EXPECT_FLOAT_EQ(material.sheenColorFactor[0], 0.0f);
    EXPECT_FLOAT_EQ(material.iridescenceFactor, 0.0f);
}

TEST_F(GltfImporterTest, MaterialsShareOneCompiledShaderAndKeepTheirValues)
{
    ManifestWriter manifest{};
    ASSERT_NE(import(manifest), asset::kInvalidAssetId);

    gp::Vector<UInt8> bytes0{};
    gp::Vector<UInt8> bytes1{};
    asset::AssetBlobView blob0{};
    asset::AssetBlobView blob1{};
    readBlob(subAssetId("#material0"), asset::AssetType::Material, bytes0, blob0);
    readBlob(subAssetId("#material1"), asset::AssetType::Material, bytes1, blob1);
    asset::MaterialShaderChunkView shader0{};
    asset::MaterialShaderChunkView shader1{};
    ASSERT_TRUE(asset::readMaterialShaderChunk(blob0.getRawChunkBytes(asset::ChunkType::MaterialShader), shader0));
    ASSERT_TRUE(asset::readMaterialShaderChunk(blob1.getRawChunkBytes(asset::ChunkType::MaterialShader), shader1));

    // Different textures and factors, same graph shape: one shader for both (the parent), two parameter blocks.
    EXPECT_EQ(shader0.header.shaderHash, shader1.header.shaderHash);
    EXPECT_EQ(shader0.hlsl, shader1.hlsl);

    const auto findRecord = [](const asset::MaterialShaderChunkView& view,
                               const gp::StringView name) -> const asset::MaterialParameterBlobRecord*
    {
        for (const asset::MaterialParameterBlobRecord& record: view.parameters)
        {
            if (asset::getMaterialParameterName(view.names, record) == name)
            {
                return &record;
            }
        }
        return nullptr;
    };
    const asset::MaterialParameterBlobRecord* const roughness0 = findRecord(shader0, "RoughnessFactor");
    const asset::MaterialParameterBlobRecord* const color1 = findRecord(shader1, "BaseColorFactor");
    const asset::MaterialParameterBlobRecord* const normal0 = findRecord(shader0, "Normal");
    const asset::MaterialParameterBlobRecord* const normal1 = findRecord(shader1, "Normal");
    ASSERT_NE(roughness0, nullptr);
    ASSERT_NE(color1, nullptr);
    ASSERT_NE(normal0, nullptr);
    ASSERT_NE(normal1, nullptr);
    EXPECT_FLOAT_EQ(roughness0->value[0], 0.25f);
    EXPECT_FLOAT_EQ(color1->value[1], 0.5f);
    EXPECT_EQ(normal0->texture, subAssetId("#image1.normal"));
    EXPECT_EQ(normal0->textureFallback, asset::MaterialTextureFallback::FlatNormal);
    EXPECT_EQ(normal1->texture, asset::kInvalidAssetId);
    EXPECT_EQ(findRecord(shader0, "Emissive"), nullptr);   // Black emissive factor: no emissive term.
}

TEST_F(GltfImporterTest, SharedTextureTransformIsBakedIntoTheMesh)
{
    DerivedDataCache cache{};
    CookContext context(CookPlatform::Uncompressed, &cache);
    ManifestWriter manifest{};
    const asset::AssetId sceneId = importGltf(kMappedUri, context, manifest);
    ASSERT_NE(sceneId, asset::kInvalidAssetId);

    gp::Vector<UInt8> bytes{};
    asset::AssetBlobView blob{};
    readBlob(asset::makeAssetId("game://models/tiny/Mapped.gltf#mesh0"), asset::AssetType::Mesh, bytes, blob);
    const gp::ConstVectorView<UInt8> layout = blob.getRawChunkBytes(asset::ChunkType::MeshLayout);
    rendercore::MeshLayoutHeader header{};
    gp::memory::copyMemory(&header, layout.data(), sizeof(header));
    rendercore::MeshSection section{};
    gp::memory::copyMemory(
        &section, layout.data() + sizeof(header) + header.lodCount * sizeof(rendercore::MeshLod), sizeof(section)
    );
    // TEXCOORD_1 is (0,0) (1,0) (0,1). Scaled by (2,3), turned a quarter, then moved: (.5,.25) (.5,-1.75) (3.5,.25).
    EXPECT_NEAR(section.uv0ScaleBias.biasU, 0.5f, 1e-4f);
    EXPECT_NEAR(section.uv0ScaleBias.biasV, -1.75f, 1e-4f);
    EXPECT_NEAR(section.uv0ScaleBias.scaleU, 3.0f, 1e-3f);
    EXPECT_NEAR(section.uv0ScaleBias.scaleV, 2.0f, 1e-3f);

    gp::ConstVectorView<rendercore::Meshlet> meshlets{};
    ASSERT_TRUE(asset::viewChunkAs(blob.getRawChunkBytes(asset::ChunkType::Meshlets), meshlets));
    EXPECT_NE(meshlets[0].flags & rendercore::MeshletFlags::DoubleSided, rendercore::MeshletFlags::None);

    // Occlusion reads other UVs than roughness: it cannot share their texture, so it is dropped.
    asset::MaterialBlobData material{};
    readBlob(asset::makeAssetId("game://models/tiny/Mapped.gltf#material0"), asset::AssetType::Material, bytes, blob);
    ASSERT_TRUE(asset::readMaterialChunk(blob.getRawChunkBytes(asset::ChunkType::Material), material));
    EXPECT_EQ(
        material.textures[static_cast<UInt32>(asset::MaterialTextureSlot::OcclusionRoughnessMetallic)],
        asset::makeAssetId("game://models/tiny/Mapped.gltf#ormx.1")
    );
    // The coat texture is uniformly 200 / 255 in R.
    EXPECT_NEAR(material.clearcoatFactor, 0.5f * 200.0f / 255.0f, 1e-4f);

    asset::SceneBlobView scene{};
    readBlob(sceneId, asset::AssetType::Scene, bytes, blob);
    ASSERT_TRUE(asset::readSceneChunk(blob.getRawChunkBytes(asset::ChunkType::Scene), scene));
    const Float32* const rotation = scene.entities[0].rotation;
    EXPECT_NEAR(rotation[2] * rotation[2] + rotation[3] * rotation[3], 1.0f, 1e-6f);
}

TEST_F(GltfImporterTest, SkinBecomesJointTableAndSkinStream)
{
    ManifestWriter manifest{};
    DerivedDataCache cache{};
    CookContext context(CookPlatform::Uncompressed, &cache);
    const asset::AssetId sceneId = importGltf(kSkinnedUri, context, manifest);
    ASSERT_EQ(sceneId, asset::makeAssetId(kSkinnedUri));

    gp::Vector<UInt8> bytes{};
    asset::AssetBlobView blob{};
    readBlob(sceneId, asset::AssetType::Scene, bytes, blob);
    asset::SceneBlobView scene{};
    ASSERT_TRUE(asset::readSceneChunk(blob.getRawChunkBytes(asset::ChunkType::Scene), scene));
    ASSERT_EQ(scene.entities.size(), 3u);
    EXPECT_EQ(scene.entities[0].skinIndex, 0);
    EXPECT_EQ(scene.entities[1].skinIndex, asset::kSceneNoIndex);
    ASSERT_EQ(scene.skins.size(), 1u);
    EXPECT_EQ(scene.skins[0].firstJoint, 0u);
    ASSERT_EQ(scene.skins[0].jointCount, 2u);
    EXPECT_EQ(scene.joints[0].entityIndex, 1);
    EXPECT_EQ(scene.joints[1].entityIndex, 2);
    EXPECT_FLOAT_EQ(scene.joints[0].inverseBindMatrix[3], 0.0f);
    EXPECT_FLOAT_EQ(scene.joints[1].inverseBindMatrix[3], -1.0f);
    EXPECT_FLOAT_EQ(scene.joints[1].inverseBindMatrix[10], 1.0f);

    gp::String meshUri(kSkinnedUri);
    meshUri.append("#mesh0");
    gp::Vector<UInt8> meshBytes{};
    asset::AssetBlobView meshBlob{};
    readBlob(asset::makeAssetId(meshUri.view()), asset::AssetType::Mesh, meshBytes, meshBlob);
    rendercore::MeshLayoutHeader layout{};
    const gp::ConstVectorView<UInt8> layoutBytes = meshBlob.getRawChunkBytes(asset::ChunkType::MeshLayout);
    ASSERT_GE(layoutBytes.size(), sizeof(layout));
    gp::memory::copyMemory(&layout, layoutBytes.data(), sizeof(layout));
    EXPECT_NE(layout.streams & rendercore::VertexStreamMask::Skin, rendercore::VertexStreamMask::None);

    const gp::ConstVectorView<UInt8> skinBytes =
        meshBlob.getRawChunkBytes(asset::makeVertexStreamChunk(static_cast<UInt32>(rendercore::VertexStream::Skin)));
    ASSERT_EQ(skinBytes.size(), 3u * sizeof(rendercore::VertexSkin));
    bool hasBlendedVertex = false;
    for (UInt32 v = 0u; v < 3u; ++v)
    {
        rendercore::VertexSkin skin{};
        gp::memory::copyMemory(&skin, skinBytes.data() + v * sizeof(skin), sizeof(skin));
        EXPECT_EQ(static_cast<UInt32>(skin.weights[0]) + skin.weights[1] + skin.weights[2] + skin.weights[3], 65535u);
        hasBlendedVertex =
            hasBlendedVertex || (skin.joints[1] == 1u && skin.weights[0] == 16384u && skin.weights[1] == 49151u);
    }
    EXPECT_TRUE(hasBlendedVertex);
}

TEST_F(GltfImporterTest, MissingFileReturnsInvalidId)
{
    ManifestWriter manifest{};
    DerivedDataCache cache{};
    CookContext context(CookPlatform::Uncompressed, &cache);
    EXPECT_EQ(importGltf("game://models/missing.gltf", context, manifest), asset::kInvalidAssetId);

    CookContext noCache(CookPlatform::Uncompressed);
    EXPECT_EQ(importGltf(kSourceUri, noCache, manifest), asset::kInvalidAssetId);
}

}   // namespace gp::cooker::tests
