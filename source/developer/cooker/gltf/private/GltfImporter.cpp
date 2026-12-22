// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "GltfImporter.hpp"
#include "AssetBlobWriter.hpp"
#include "CookContext.hpp"
#include "DerivedDataCache.hpp"
#include "format/MaterialBlob.hpp"
#include "format/SceneBlob.hpp"
#include "geometry/VertexPacking.hpp"
#include "GltfMaterialShader.hpp"
#include "hashing/XxHash.hpp"
#include "ImageDescription.hpp"
#include "logging/LogMacros.hpp"
#include "ManifestWriter.hpp"
#include "MeshCooker.hpp"
#include "MeshDescription.hpp"
#include "TextureCooker.hpp"
#include "TextureCookSettings.hpp"
#include "vfs/VirtualFileSystem.hpp"
#include <charconv>
#include <cmath>
#include <filesystem>
#include <variant>

GP_THIRD_PARTY_INCLUDES_START
#include <fastgltf/core.hpp>
#include <fastgltf/tools.hpp>
#include <fastgltf/types.hpp>
GP_THIRD_PARTY_INCLUDES_END

namespace gp::cooker
{

namespace
{

GP_DEFINE_LOG_CATEGORY_INLINE(LogGltfImporter, gp::log::LogLevel::Info, gp::log::LogLevel::Trace);

/// @brief Marks a missing image in an ORM pair.
constexpr UInt32 kNoImage = ~0u;

/// @brief Converts a `std::string_view` coming out of fastgltf into an engine view (no copy).
/// @param[in] view Standard view.
/// @return Engine view over the same characters.
[[nodiscard]] gp::StringView toStringView(const std::string_view view) noexcept
{
    return gp::StringView(view.data(), static_cast<gp::USize>(view.size()));
}

/// @brief Appends a decimal index to a string.
/// @param[in,out] ioText String to extend.
/// @param[in] value Index.
void appendIndex(gp::String& ioText, const USize value) noexcept
{
    char digits[24]{};
    const std::to_chars_result result = std::to_chars(digits, digits + sizeof(digits), value);
    ioText.append(gp::StringView(digits, static_cast<USize>(result.ptr - digits)));
}

/// @brief Builds `<sourceUri>#<prefix><index>`.
/// @param[in] sourceUri glTF file URI.
/// @param[in] prefix Fragment prefix, e.g. `mesh`.
/// @param[in] index Element index.
/// @return The sub-asset URI.
[[nodiscard]] gp::String
    makeSubAssetUri(const gp::StringView sourceUri, const gp::StringView prefix, const USize index) noexcept
{
    gp::String uri(sourceUri);
    uri.append("#");
    uri.append(prefix);
    appendIndex(uri, index);
    return uri;
}

/// @brief Reads a whole file through the VFS.
/// @param[in] uri VFS URI.
/// @param[out] outBytes Receives the content.
/// @return True if the file was read and is not empty.
[[nodiscard]] bool readFile(const gp::StringView uri, gp::Vector<UInt8>& outBytes) noexcept
{
    if (!vfs::VirtualFileSystem::readAllBytes(uri, outBytes).hasValue() || outBytes.isEmpty())
    {
        GP_LOG_ERROR(LogGltfImporter, "glTF: cannot read '{}'.", uri);
        return false;
    }
    return true;
}

/// @brief Everything one import shares: the parsed file, where it lives, and where its output goes.
struct ImportContext
{
    const fastgltf::Asset* asset{ nullptr };      //<! Parsed file with every buffer resolved.
    gp::StringView sourceUri{};                   //<! URI of the `.gltf` file.
    gp::StringView baseDirectoryUri{};            //<! Directory of the file, ending with `/`.
    UInt64 documentHash{ 0u };                    //<! Hash of the JSON and every buffer.
    CookContext* context{ nullptr };              //<! Platform, ids and cache.
    DerivedDataCache* cache{ nullptr };           //<! Output cache.
    ManifestWriter* manifest{ nullptr };          //<! Output manifest.
    gp::Vector<gp::Vector<UInt8>> imageFiles{};   //<! Encoded bytes of each image, read on first use.
};

/// @brief Replaces every external (`uri`) buffer of the asset with bytes read through the VFS.
/// @details fastgltf is parsed without `Options::LoadExternalBuffers`, so file references stay `sources::URI`
///          entries; they become `sources::ByteView` spans over `outStorage`. Data-URI buffers are already decoded.
/// @param[in,out] asset Parsed asset whose buffers are patched.
/// @param[in] baseDirectoryUri Directory of the glTF file, ending with `/`.
/// @param[out] outStorage Owns the loaded bytes; must outlive every accessor read on `asset`.
/// @return True if every external buffer was loaded.
[[nodiscard]] bool loadExternalBuffers(
    fastgltf::Asset& asset, const gp::StringView baseDirectoryUri, gp::Vector<gp::Vector<UInt8>>& outStorage
) noexcept
{
    outStorage.reserve(static_cast<USize>(asset.buffers.size()));
    for (fastgltf::Buffer& buffer: asset.buffers)
    {
        const fastgltf::sources::URI* const uriSource = std::get_if<fastgltf::sources::URI>(&buffer.data);
        if (uriSource == nullptr)
        {
            continue;
        }
        if (!uriSource->uri->isLocalPath())
        {
            GP_LOG_ERROR(
                LogGltfImporter, "glTF: buffer '{}' is not a local path.", toStringView(uriSource->uri->string())
            );
            return false;
        }

        gp::Vector<UInt8>& bytes = outStorage.emplaceBack();
        gp::String bufferUri(baseDirectoryUri);
        bufferUri.append(toStringView(uriSource->uri->path()));
        if (!readFile(bufferUri.view(), bytes) || bytes.size() < uriSource->fileByteOffset + buffer.byteLength)
        {
            return false;
        }
        buffer.data = fastgltf::sources::ByteView{
            std::span<const std::byte>(
                reinterpret_cast<const std::byte*>(bytes.data()) + uriSource->fileByteOffset, buffer.byteLength
            ),
            fastgltf::MimeType::None
        };
    }
    return true;
}

/// @brief Hashes the JSON and every resolved buffer: what meshes, materials and the scene are cooked from.
/// @param[in] asset Parsed asset with every buffer resolved.
/// @param[in] jsonBytes The `.gltf` file.
/// @return The hash.
[[nodiscard]] UInt64 hashDocument(const fastgltf::Asset& asset, const gp::ConstVectorView<UInt8> jsonBytes) noexcept
{
    hashing::XxHash64 hasher{};
    hasher.update(jsonBytes.data(), jsonBytes.size());
    for (std::size_t bufferIndex = 0u; bufferIndex < asset.buffers.size(); ++bufferIndex)
    {
        const std::span<const std::byte> bytes = fastgltf::DefaultBufferDataAdapter{}(asset, bufferIndex);
        hasher.update(bytes.data(), bytes.size());
    }
    return hasher.finalize();
}

/// @brief Returns the encoded (PNG / JPEG / TGA) bytes of a glTF image, wherever they live.
/// @param[in,out] import Import state; external files are read once and kept.
/// @param[in] imageIndex Image index.
/// @return The bytes, or an empty view if the image has no readable data.
[[nodiscard]] gp::ConstVectorView<UInt8> getEncodedImage(ImportContext& import, const UInt32 imageIndex) noexcept
{
    const fastgltf::Asset& asset = *import.asset;
    if (imageIndex >= asset.images.size())
    {
        return {};
    }
    const fastgltf::Image& image = asset.images[imageIndex];
    std::span<const std::byte> encoded{};
    if (const fastgltf::sources::URI* const uriSource = std::get_if<fastgltf::sources::URI>(&image.data))
    {
        gp::Vector<UInt8>& file = import.imageFiles[imageIndex];
        if (file.isEmpty())
        {
            gp::String imageUri(import.baseDirectoryUri);
            imageUri.append(toStringView(uriSource->uri->path()));
            if (!uriSource->uri->isLocalPath() || !readFile(imageUri.view(), file))
            {
                return {};
            }
        }
        return gp::ConstVectorView<UInt8>(file.data(), file.size());
    }
    if (const fastgltf::sources::Array* const arraySource = std::get_if<fastgltf::sources::Array>(&image.data))
    {
        encoded = std::span<const std::byte>(arraySource->bytes.data(), arraySource->bytes.size_bytes());
    }
    else if (
        const fastgltf::sources::BufferView* const viewSource = std::get_if<fastgltf::sources::BufferView>(&image.data)
    )
    {
        encoded = fastgltf::DefaultBufferDataAdapter{}(asset, viewSource->bufferViewIndex);
    }
    return gp::ConstVectorView<UInt8>(reinterpret_cast<const UInt8*>(encoded.data()), encoded.size());
}

/// @brief Looks a blob up in the cache; on a miss builds it, stores it, and lists it in the manifest either way.
/// @param[in,out] import Import state.
/// @param[in] type Asset type.
/// @param[in] id Asset id.
/// @param[in] sourceHash Cache key of the inputs.
/// @param[in] cookerVersion Version of the code that builds the blob.
/// @param[in] buildBlob `(gp::Vector<UInt8>& outBlob) -> bool`, called on a miss only.
/// @return True if the blob is in the cache and listed.
template <typename InBuild>
[[nodiscard]] bool cookCached(
    ImportContext& import,
    const asset::AssetType type,
    const asset::AssetId id,
    const UInt64 sourceHash,
    const UInt32 cookerVersion,
    InBuild buildBlob
) noexcept
{
    gp::Vector<UInt8> blob{};
    if (!import.cache->tryLoad(id, type, sourceHash, cookerVersion, blob))
    {
        if (!buildBlob(blob) || !import.cache->store(type, gp::ConstVectorView<UInt8>(blob.data(), blob.size())))
        {
            return false;
        }
    }
    return import.manifest->add(id, type, import.cache->makeBlobUri(id, type).view());
}

/// @brief Cooks one texture: a single image, or an occlusion + metallic-roughness pair packed into ORM.
/// @param[in,out] import Import state.
/// @param[in] uri Sub-asset URI of the texture.
/// @param[in] usage Texture usage.
/// @param[in] imageIndex Image cooked as-is, or the occlusion image of an ORM pair (`kNoImage` if absent).
/// @param[in] roughnessMetallicIndex Metallic-roughness image of an ORM pair, `kNoImage` otherwise.
/// @param[in] isOcclusionRoughnessMetallic True to pack the pair.
/// @return The texture id, or `kInvalidAssetId` if it could not be cooked (the material then uses a fallback).
[[nodiscard]] asset::AssetId cookTextureAsset(
    ImportContext& import,
    const gp::StringView uri,
    const rendercore::TextureUsage usage,
    const UInt32 imageIndex,
    const UInt32 roughnessMetallicIndex,
    const bool isOcclusionRoughnessMetallic
) noexcept
{
    const asset::AssetId id = import.context->registerAsset(uri);
    const gp::ConstVectorView<UInt8> first = getEncodedImage(import, imageIndex);
    const gp::ConstVectorView<UInt8> second = getEncodedImage(import, roughnessMetallicIndex);
    if (id == asset::kInvalidAssetId || (first.isEmpty() && second.isEmpty()))
    {
        GP_LOG_WARNING(LogGltfImporter, "glTF: texture '{}' has no readable image.", uri);
        return asset::kInvalidAssetId;
    }

    TextureCookSettings settings{};
    settings.usage = usage;
    gp::Vector<UInt8> sourceBytes{};
    sourceBytes.append(first.data(), first.size());
    sourceBytes.append(second.data(), second.size());
    const UInt64 sourceHash = import.context->makeSourceHash(
        gp::ConstVectorView<UInt8>(sourceBytes.data(), sourceBytes.size()),
        gp::ConstVectorView<UInt8>(reinterpret_cast<const UInt8*>(&settings), sizeof(settings))
    );

    const ImageColorSpace colorSpace =
        usage == rendercore::TextureUsage::BaseColor ? ImageColorSpace::SRGB : ImageColorSpace::Linear;
    const CookPlatform platform = import.context->getPlatform();
    gp::thread::JobSystem* const jobSystem = import.context->getJobSystem();
    const bool isCooked = cookCached(
        import,
        asset::AssetType::Texture,
        id,
        sourceHash,
        kTextureCookerVersion,
        [&first,
         &second,
         &settings,
         &uri,
         colorSpace,
         platform,
         jobSystem,
         id,
         sourceHash,
         isOcclusionRoughnessMetallic](gp::Vector<UInt8>& outBlob) -> bool
    {
        ImageDescription image{};
        if (!isOcclusionRoughnessMetallic)
        {
            if (!decodeImage(first, colorSpace, image))
            {
                return false;
            }
        }
        else
        {
            // A missing half of the pair is white: full occlusion strength, factor-only roughness and metallic.
            ImageDescription occlusion{};
            ImageDescription roughnessMetallic{};
            const bool hasOcclusion = !first.isEmpty() && decodeImage(first, ImageColorSpace::Linear, occlusion);
            const bool hasRoughnessMetallic =
                !second.isEmpty() && decodeImage(second, ImageColorSpace::Linear, roughnessMetallic);
            if (hasOcclusion && hasRoughnessMetallic &&
                (occlusion.width != roughnessMetallic.width || occlusion.height != roughnessMetallic.height))
            {
                GP_LOG_WARNING(LogGltfImporter, "glTF: '{}' occlusion size differs; occlusion dropped.", uri);
                occlusion = ImageDescription{};
            }
            ImageDescription& present = roughnessMetallic.isValid() ? roughnessMetallic : occlusion;
            if (!present.isValid())
            {
                return false;
            }
            ImageDescription white{};
            white.width = present.width;
            white.height = present.height;
            white.colorSpace = ImageColorSpace::Linear;
            white.pixels.resize(present.pixels.size(), 255u);
            if (!packOcclusionRoughnessMetallic(
                    occlusion.isValid() ? occlusion : white,
                    roughnessMetallic.isValid() ? roughnessMetallic : white,
                    image
                ))
            {
                return false;
            }
        }

        AssetBlobWriter writer(asset::AssetType::Texture, id, sourceHash, kTextureCookerVersion);
        if (!cookTexture(image, settings, platform, writer, jobSystem))
        {
            return false;
        }
        outBlob = writer.finish();
        return true;
    }
    );
    if (!isCooked)
    {
        GP_LOG_WARNING(LogGltfImporter, "glTF: texture '{}' could not be cooked.", uri);
        return asset::kInvalidAssetId;
    }
    return id;
}

/// @brief Returns the image of a glTF texture reference, or `kNoImage`.
/// @param[in] asset Parsed asset.
/// @param[in] textureIndex glTF texture index.
/// @return Image index.
[[nodiscard]] UInt32 getTextureImage(const fastgltf::Asset& asset, const std::size_t textureIndex) noexcept
{
    if (textureIndex >= asset.textures.size() || !asset.textures[textureIndex].imageIndex.has_value())
    {
        return kNoImage;
    }
    return static_cast<UInt32>(*asset.textures[textureIndex].imageIndex);
}

/// @brief Cooks a single-image texture slot, named by image and usage so materials sharing an image share the asset.
/// @param[in,out] import Import state.
/// @param[in] textureIndex glTF texture index.
/// @param[in] usage Texture usage.
/// @param[in] usageName URI suffix of the usage.
/// @return The texture id, or `kInvalidAssetId`.
[[nodiscard]] asset::AssetId cookImageSlot(
    ImportContext& import,
    const std::size_t textureIndex,
    const rendercore::TextureUsage usage,
    const gp::StringView usageName
) noexcept
{
    const UInt32 imageIndex = getTextureImage(*import.asset, textureIndex);
    if (imageIndex == kNoImage)
    {
        return asset::kInvalidAssetId;
    }
    gp::String uri = makeSubAssetUri(import.sourceUri, "image", imageIndex);
    uri.append(".");
    uri.append(usageName);
    return cookTextureAsset(import, uri.view(), usage, imageIndex, kNoImage, false);
}

/// @brief Cooks one material and the textures it references.
/// @param[in,out] import Import state.
/// @param[in] materialIndex glTF material index.
/// @return The material id, or `kInvalidAssetId`.
[[nodiscard]] asset::AssetId cookMaterialAsset(ImportContext& import, const USize materialIndex) noexcept
{
    const fastgltf::Material& material = import.asset->materials[materialIndex];
    const gp::String uri = makeSubAssetUri(import.sourceUri, "material", materialIndex);
    const asset::AssetId id = import.context->registerAsset(uri.view());
    if (id == asset::kInvalidAssetId)
    {
        return asset::kInvalidAssetId;
    }

    asset::MaterialBlobData data{};
    for (UInt32 channel = 0u; channel < 4u; ++channel)
    {
        data.baseColorFactor[channel] = static_cast<Float32>(material.pbrData.baseColorFactor[channel]);
    }
    for (UInt32 channel = 0u; channel < 3u; ++channel)
    {
        data.emissiveFactor[channel] =
            static_cast<Float32>(material.emissiveFactor[channel] * material.emissiveStrength);
    }
    data.metallicFactor = static_cast<Float32>(material.pbrData.metallicFactor);
    data.roughnessFactor = static_cast<Float32>(material.pbrData.roughnessFactor);
    data.alphaCutoff = static_cast<Float32>(material.alphaCutoff);
    data.alphaMode = material.alphaMode == fastgltf::AlphaMode::Mask    ? asset::MaterialAlphaMode::Mask
                     : material.alphaMode == fastgltf::AlphaMode::Blend ? asset::MaterialAlphaMode::Blend
                                                                        : asset::MaterialAlphaMode::Opaque;
    data.isDoubleSided = material.doubleSided ? 1u : 0u;

    // Layered BSDF closures: factors only (shortcut: closure textures are dropped, cook them when a scene needs them).
    if (material.clearcoat.has_value())
    {
        data.clearcoatFactor = static_cast<Float32>(material.clearcoat->clearcoatFactor);
        data.clearcoatRoughnessFactor = static_cast<Float32>(material.clearcoat->clearcoatRoughnessFactor);
    }
    if (material.sheen.has_value())
    {
        for (UInt32 channel = 0u; channel < 3u; ++channel)
        {
            data.sheenColorFactor[channel] = static_cast<Float32>(material.sheen->sheenColorFactor[channel]);
        }
        data.sheenRoughnessFactor = static_cast<Float32>(material.sheen->sheenRoughnessFactor);
    }
    if (material.anisotropy.has_value())
    {
        data.anisotropyStrength = static_cast<Float32>(material.anisotropy->anisotropyStrength);
        data.anisotropyRotation = static_cast<Float32>(material.anisotropy->anisotropyRotation);
    }
    if (material.iridescence.has_value())
    {
        // Without the thickness texture the film sits at the range maximum (the extension's untextured value).
        data.iridescenceFactor = static_cast<Float32>(material.iridescence->iridescenceFactor);
        data.iridescenceIor = static_cast<Float32>(material.iridescence->iridescenceIor);
        data.iridescenceThickness = static_cast<Float32>(material.iridescence->iridescenceThicknessMaximum);
    }

    constexpr UInt32 kBaseColor = static_cast<UInt32>(asset::MaterialTextureSlot::BaseColor);
    constexpr UInt32 kOrm = static_cast<UInt32>(asset::MaterialTextureSlot::OcclusionRoughnessMetallic);
    constexpr UInt32 kNormal = static_cast<UInt32>(asset::MaterialTextureSlot::Normal);
    constexpr UInt32 kEmissive = static_cast<UInt32>(asset::MaterialTextureSlot::Emissive);
    if (material.pbrData.baseColorTexture.has_value())
    {
        data.textures[kBaseColor] = cookImageSlot(
            import, material.pbrData.baseColorTexture->textureIndex, rendercore::TextureUsage::BaseColor, "basecolor"
        );
    }
    if (material.emissiveTexture.has_value())
    {
        data.textures[kEmissive] = cookImageSlot(
            import, material.emissiveTexture->textureIndex, rendercore::TextureUsage::BaseColor, "basecolor"
        );
    }
    if (material.normalTexture.has_value())
    {
        data.normalScale = static_cast<Float32>(material.normalTexture->scale);
        data.textures[kNormal] =
            cookImageSlot(import, material.normalTexture->textureIndex, rendercore::TextureUsage::Normal, "normal");
    }

    const UInt32 occlusionImage = material.occlusionTexture.has_value()
                                      ? getTextureImage(*import.asset, material.occlusionTexture->textureIndex)
                                      : kNoImage;
    const UInt32 roughnessMetallicImage =
        material.pbrData.metallicRoughnessTexture.has_value()
            ? getTextureImage(*import.asset, material.pbrData.metallicRoughnessTexture->textureIndex)
            : kNoImage;
    if (material.occlusionTexture.has_value())
    {
        data.occlusionStrength = static_cast<Float32>(material.occlusionTexture->strength);
    }
    if (occlusionImage != kNoImage || roughnessMetallicImage != kNoImage)
    {
        gp::String ormUri(import.sourceUri);
        ormUri.append("#orm");
        const auto appendImage = [&ormUri](const UInt32 image) -> void
        {
            if (image == kNoImage)
            {
                ormUri.append("x");
            }
            else
            {
                appendIndex(ormUri, image);
            }
        };
        appendImage(occlusionImage);
        ormUri.append(".");
        appendImage(roughnessMetallicImage);
        data.textures[kOrm] = cookTextureAsset(
            import, ormUri.view(), rendercore::TextureUsage::Mask, occlusionImage, roughnessMetallicImage, true
        );
    }

    // The graph is a pure function of `data` (and `kGltfImporterVersion`), so `data` alone keys the cache.
    const UInt64 sourceHash = import.context->makeSourceHash(
        gp::ConstVectorView<UInt8>(reinterpret_cast<const UInt8*>(&data), sizeof(data)), {}
    );
    const bool isCooked = cookCached(
        import,
        asset::AssetType::Material,
        id,
        sourceHash,
        kGltfImporterVersion,
        [&data, id, sourceHash](gp::Vector<UInt8>& outBlob) -> bool
    {
        AssetBlobWriter writer(asset::AssetType::Material, id, sourceHash, kGltfImporterVersion);
        for (const asset::AssetId texture: data.textures)
        {
            writer.addDependency(texture);
        }
        writer.addChunkOf(asset::ChunkType::Material, gp::ConstVectorView<asset::MaterialBlobData>(&data, 1u));
        // Without its shader chunk the material still renders through the fixed-function path.
        gp::Vector<UInt8> shaderChunk;
        if (buildGltfMaterialShaderChunk(data, shaderChunk))
        {
            writer.addChunk(
                asset::ChunkType::MaterialShader, gp::ConstVectorView<UInt8>(shaderChunk.data(), shaderChunk.size())
            );
        }
        outBlob = writer.finish();
        return true;
    }
    );
    return isCooked ? id : asset::kInvalidAssetId;
}

/// @brief Reads one float attribute of a primitive into `ioValues`, after the vertices already there.
/// @tparam InGltf fastgltf vector type of the accessor.
/// @tparam InValue Engine vector type stored.
/// @param[in] asset Parsed asset.
/// @param[in] primitive Primitive.
/// @param[in] name Attribute name.
/// @param[in] vertexCount Vertex count of the primitive.
/// @param[in,out] ioValues Grows by `vertexCount` values.
/// @return False if the primitive has no such attribute.
template <typename InGltf, typename InValue>
bool appendAttribute(
    const fastgltf::Asset& asset,
    const fastgltf::Primitive& primitive,
    const std::string_view name,
    const USize vertexCount,
    gp::Vector<InValue>& ioValues
) noexcept
{
    const auto attribute = primitive.findAttribute(name);
    if (attribute == primitive.attributes.end() || asset.accessors[attribute->accessorIndex].count != vertexCount)
    {
        return false;
    }
    const USize base = ioValues.size();
    ioValues.resize(base + vertexCount);
    fastgltf::iterateAccessorWithIndex<InGltf>(
        asset,
        asset.accessors[attribute->accessorIndex],
        [&ioValues, base](const InGltf value, const std::size_t index) -> void
    {
        InValue& out = ioValues[base + index];
        for (UInt32 component = 0u; component < sizeof(InValue) / sizeof(Float32); ++component)
        {
            out[static_cast<Int32>(component)] = static_cast<Float32>(value[component]);
        }
    }
    );
    return true;
}

/// @brief Converts the triangle primitives of one glTF mesh into a mesh description, one section per primitive.
/// @details An attribute is kept only if every kept primitive has it, so each array stays empty or full.
/// @param[in] asset Parsed asset with every buffer resolved.
/// @param[in] mesh glTF mesh.
/// @param[out] outDescription Receives the geometry.
/// @param[out] outSectionMaterials Receives the glTF material index of each section (`kNoImage` for none).
/// @return False if the mesh has no triangle primitive with positions.
[[nodiscard]] bool buildMeshDescription(
    const fastgltf::Asset& asset,
    const fastgltf::Mesh& mesh,
    MeshDescription& outDescription,
    gp::Vector<UInt32>& outSectionMaterials
) noexcept
{
    bool anyNormals = false;
    bool anyTangents = false;
    bool anyUV0 = false;
    bool anyUV1 = false;
    bool anySkin = false;
    gp::Vector<math::Vector4<Float32>> joints{};
    gp::Vector<math::Vector4<Float32>> weights{};
    for (const fastgltf::Primitive& primitive: mesh.primitives)
    {
        const auto position = primitive.findAttribute("POSITION");
        if (primitive.type != fastgltf::PrimitiveType::Triangles || position == primitive.attributes.end())
        {
            continue;
        }
        const USize vertexBase = outDescription.positions.size();
        const USize vertexCount = static_cast<USize>(asset.accessors[position->accessorIndex].count);
        appendAttribute<fastgltf::math::fvec3>(asset, primitive, "POSITION", vertexCount, outDescription.positions);
        if (appendAttribute<fastgltf::math::fvec3>(asset, primitive, "NORMAL", vertexCount, outDescription.normals))
        {
            anyNormals = true;
        }
        else
        {
            outDescription.normals.resize(vertexBase + vertexCount, math::Vector3<Float32>{ 0.0f, 1.0f, 0.0f });
        }
        if (appendAttribute<fastgltf::math::fvec4>(asset, primitive, "TANGENT", vertexCount, outDescription.tangents))
        {
            anyTangents = true;
        }
        else
        {
            outDescription.tangents.resize(vertexBase + vertexCount, math::Vector4<Float32>{ 1.0f, 0.0f, 0.0f, 1.0f });
        }
        if (appendAttribute<fastgltf::math::fvec2>(asset, primitive, "TEXCOORD_0", vertexCount, outDescription.uv0))
        {
            anyUV0 = true;
        }
        else
        {
            outDescription.uv0.resize(vertexBase + vertexCount, math::Vector2<Float32>{ 0.0f, 0.0f });
        }
        if (appendAttribute<fastgltf::math::fvec2>(asset, primitive, "TEXCOORD_1", vertexCount, outDescription.uv1))
        {
            anyUV1 = true;
        }
        else
        {
            outDescription.uv1.resize(vertexBase + vertexCount, math::Vector2<Float32>{ 0.0f, 0.0f });
        }
        // `fastgltf` widens `UNSIGNED_BYTE/SHORT` joints and normalized weights to float, so one path reads them all.
        joints.clear();
        weights.clear();
        const bool hasSkin =
            appendAttribute<fastgltf::math::fvec4>(asset, primitive, "JOINTS_0", vertexCount, joints) &&
            appendAttribute<fastgltf::math::fvec4>(asset, primitive, "WEIGHTS_0", vertexCount, weights);
        anySkin = anySkin || hasSkin;
        for (USize i = 0u; i < vertexCount; ++i)
        {
            outDescription.skin.pushBack(
                hasSkin ? rendercore::packVertexSkin(joints[i], weights[i]) : rendercore::VertexSkin{ {}, { 65535u } }
            );
        }

        const USize indexBase = outDescription.indices.size();
        if (primitive.indicesAccessor.has_value())
        {
            const fastgltf::Accessor& accessor = asset.accessors[*primitive.indicesAccessor];
            outDescription.indices.resize(indexBase + static_cast<USize>(accessor.count));
            fastgltf::copyFromAccessor<std::uint32_t>(asset, accessor, outDescription.indices.data() + indexBase);
        }
        else
        {
            outDescription.indices.resize(indexBase + vertexCount);
            for (USize i = 0u; i < vertexCount; ++i)
            {
                outDescription.indices[indexBase + i] = static_cast<UInt32>(i);
            }
        }
        // A trailing partial triangle is dropped; indices become mesh-wide.
        outDescription.indices.resize(indexBase + (outDescription.indices.size() - indexBase) / 3u * 3u);
        for (USize i = indexBase; i < outDescription.indices.size(); ++i)
        {
            outDescription.indices[i] += static_cast<UInt32>(vertexBase);
        }
        outDescription.triangleSections.resize(
            outDescription.indices.size() / 3u, static_cast<UInt32>(outSectionMaterials.size())
        );
        outSectionMaterials.pushBack(
            primitive.materialIndex.has_value() ? static_cast<UInt32>(*primitive.materialIndex) : kNoImage
        );
    }

    if (!anyNormals)
    {
        outDescription.normals.clear();
    }
    if (!anyTangents)
    {
        outDescription.tangents.clear();
    }
    if (!anyUV0)
    {
        outDescription.uv0.clear();
    }
    if (!anyUV1)
    {
        outDescription.uv1.clear();
    }
    if (!anySkin)
    {
        outDescription.skin.clear();
    }
    return !outDescription.positions.isEmpty() && !outDescription.indices.isEmpty();
}

/// @brief Fills a scene entity's local transform from a glTF node.
/// @param[in] node glTF node.
/// @param[out] outEntity Entity receiving translation, rotation and scale.
void readNodeTransform(const fastgltf::Node& node, asset::SceneEntity& outEntity) noexcept
{
    fastgltf::TRS trs{};
    if (const fastgltf::TRS* const source = std::get_if<fastgltf::TRS>(&node.transform))
    {
        trs = *source;
    }
    else if (const fastgltf::math::fmat4x4* const matrix = std::get_if<fastgltf::math::fmat4x4>(&node.transform))
    {
        fastgltf::math::decomposeTransformMatrix(*matrix, trs.scale, trs.rotation, trs.translation);
    }
    for (UInt32 axis = 0u; axis < 3u; ++axis)
    {
        outEntity.translation[axis] = static_cast<Float32>(trs.translation[axis]);
        outEntity.scale[axis] = static_cast<Float32>(trs.scale[axis]);
    }
    for (UInt32 component = 0u; component < 4u; ++component)
    {
        outEntity.rotation[component] = static_cast<Float32>(trs.rotation[component]);
    }
}

/// @brief Cooks the default scene: one entity per node reachable from its roots, parents first.
/// @param[in,out] import Import state.
/// @param[in] meshIds Mesh id of each glTF mesh (`kInvalidAssetId` if it was not cooked).
/// @param[in] meshSectionMaterials glTF material of each section of each mesh.
/// @param[in] materialIds Material id of each glTF material.
/// @return The scene id, or `kInvalidAssetId`.
[[nodiscard]] asset::AssetId cookSceneAsset(
    ImportContext& import,
    const gp::Vector<asset::AssetId>& meshIds,
    const gp::Vector<gp::Vector<UInt32>>& meshSectionMaterials,
    const gp::Vector<asset::AssetId>& materialIds
) noexcept
{
    const fastgltf::Asset& asset = *import.asset;
    const std::size_t sceneIndex = asset.defaultScene.has_value() ? *asset.defaultScene : 0u;
    const asset::AssetId id = import.context->registerAsset(import.sourceUri);
    if (sceneIndex >= asset.scenes.size() || id == asset::kInvalidAssetId)
    {
        GP_LOG_ERROR(LogGltfImporter, "glTF: '{}' has no scene.", import.sourceUri);
        return asset::kInvalidAssetId;
    }

    gp::Vector<asset::SceneEntity> entities{};
    gp::Vector<asset::AssetId> materialRefs{};
    gp::Vector<bool> isVisited{};
    isVisited.resize(static_cast<USize>(asset.nodes.size()), false);
    gp::Vector<Int32> nodeEntities{};   // Entity row of each node, for skin joints.
    nodeEntities.resize(static_cast<USize>(asset.nodes.size()), asset::kSceneNoIndex);
    gp::Vector<Int32> entitySkins{};    // glTF skin of each entity row.

    // Depth-first with an explicit stack of (node, parent entity); visited flags stop malformed cycles.
    struct PendingNode
    {
        USize node;
        Int32 parent;
    };

    gp::Vector<PendingNode> stack{};
    const std::vector<std::size_t>& roots = asset.scenes[sceneIndex].nodeIndices;
    for (std::size_t i = roots.size(); i > 0u; --i)
    {
        stack.pushBack(PendingNode{ static_cast<USize>(roots[i - 1u]), asset::kSceneNoIndex });
    }
    while (!stack.isEmpty())
    {
        const PendingNode pending = stack.back();
        stack.popBack();
        if (pending.node >= asset.nodes.size() || isVisited[pending.node])
        {
            continue;
        }
        isVisited[pending.node] = true;
        const fastgltf::Node& node = asset.nodes[pending.node];

        asset::SceneEntity entity{};
        entity.parentIndex = pending.parent;
        readNodeTransform(node, entity);
        if (node.meshIndex.has_value() && *node.meshIndex < meshIds.size() &&
            meshIds[*node.meshIndex] != asset::kInvalidAssetId)
        {
            entity.mesh = meshIds[*node.meshIndex];
            entity.firstMaterial = static_cast<UInt32>(materialRefs.size());
            for (const UInt32 material: meshSectionMaterials[*node.meshIndex])
            {
                materialRefs.pushBack(material < materialIds.size() ? materialIds[material] : asset::kInvalidAssetId);
            }
            entity.materialCount = static_cast<UInt32>(materialRefs.size()) - entity.firstMaterial;
        }
        if (node.lightIndex.has_value() && *node.lightIndex < asset.lights.size())
        {
            entity.lightIndex = static_cast<Int32>(*node.lightIndex);
        }
        if (node.cameraIndex.has_value() && *node.cameraIndex < asset.cameras.size())
        {
            entity.cameraIndex = static_cast<Int32>(*node.cameraIndex);
        }

        const Int32 entityIndex = static_cast<Int32>(entities.size());
        nodeEntities[pending.node] = entityIndex;
        entitySkins.pushBack(
            (entity.mesh != asset::kInvalidAssetId && node.skinIndex.has_value() &&
             *node.skinIndex < asset.skins.size())
                ? static_cast<Int32>(*node.skinIndex)
                : asset::kSceneNoIndex
        );
        entities.pushBack(entity);
        for (std::size_t i = node.children.size(); i > 0u; --i)
        {
            stack.pushBack(PendingNode{ static_cast<USize>(node.children[i - 1u]), entityIndex });
        }
    }

    // A skin whose joints are not all in the scene cannot be posed: its meshes stay rigid.
    gp::Vector<asset::SceneSkin> skins{};
    gp::Vector<asset::SceneJoint> joints{};
    gp::Vector<Int32> skinRows{};
    skinRows.resize(static_cast<USize>(asset.skins.size()), asset::kSceneNoIndex);
    for (USize skinIndex = 0u; skinIndex < asset.skins.size(); ++skinIndex)
    {
        const fastgltf::Skin& skin = asset.skins[skinIndex];
        gp::Vector<fastgltf::math::fmat4x4> inverseBinds{};
        inverseBinds.resize(static_cast<USize>(skin.joints.size()), fastgltf::math::fmat4x4{});
        if (skin.inverseBindMatrices.has_value() && *skin.inverseBindMatrices < asset.accessors.size() &&
            asset.accessors[*skin.inverseBindMatrices].count == skin.joints.size() &&
            asset.accessors[*skin.inverseBindMatrices].type == fastgltf::AccessorType::Mat4)
        {
            fastgltf::copyFromAccessor<fastgltf::math::fmat4x4>(
                asset, asset.accessors[*skin.inverseBindMatrices], inverseBinds.data()
            );
        }
        asset::SceneSkin row{ static_cast<UInt32>(joints.size()), static_cast<UInt32>(skin.joints.size()) };
        bool isPosable = !skin.joints.empty();
        for (USize j = 0u; j < skin.joints.size() && isPosable; ++j)
        {
            asset::SceneJoint joint{};
            joint.entityIndex =
                (skin.joints[j] < nodeEntities.size()) ? nodeEntities[skin.joints[j]] : asset::kSceneNoIndex;
            isPosable = joint.entityIndex != asset::kSceneNoIndex;
            // glTF matrices are column-major 4x4; the joint row keeps the top three rows.
            for (UInt32 r = 0u; r < 3u; ++r)
            {
                for (UInt32 c = 0u; c < 4u; ++c)
                {
                    joint.inverseBindMatrix[r * 4u + c] = inverseBinds[j][c][r];
                }
            }
            joints.pushBack(joint);
        }
        if (!isPosable)
        {
            joints.resize(row.firstJoint);
            GP_LOG_WARNING(
                LogGltfImporter, "glTF: skin {} of '{}' has joints outside the scene.", skinIndex, import.sourceUri
            );
            continue;
        }
        skinRows[skinIndex] = static_cast<Int32>(skins.size());
        skins.pushBack(row);
    }
    for (USize row = 0u; row < entities.size(); ++row)
    {
        entities[row].skinIndex =
            (entitySkins[row] >= 0) ? skinRows[static_cast<USize>(entitySkins[row])] : asset::kSceneNoIndex;
    }

    gp::Vector<asset::SceneLight> lights{};
    for (const fastgltf::Light& light: asset.lights)
    {
        asset::SceneLight row{};
        row.type = light.type == fastgltf::LightType::Directional ? asset::SceneLightType::Directional
                   : light.type == fastgltf::LightType::Spot      ? asset::SceneLightType::Spot
                                                                  : asset::SceneLightType::Point;
        for (UInt32 channel = 0u; channel < 3u; ++channel)
        {
            row.color[channel] = static_cast<Float32>(light.color[channel]);
        }
        row.intensity = static_cast<Float32>(light.intensity);
        row.range = light.range.has_value() ? static_cast<Float32>(*light.range) : 0.0f;
        // glTF defaults: inner cone 0, outer cone pi / 4.
        row.innerConeCos =
            std::cos(light.innerConeAngle.has_value() ? static_cast<Float32>(*light.innerConeAngle) : 0.0f);
        row.outerConeCos =
            std::cos(light.outerConeAngle.has_value() ? static_cast<Float32>(*light.outerConeAngle) : 0.785398163f);
        lights.pushBack(row);
    }

    gp::Vector<asset::SceneCamera> cameras{};
    for (const fastgltf::Camera& camera: asset.cameras)
    {
        // shortcut: orthographic cameras keep the default perspective row; map them when a scene needs one.
        asset::SceneCamera row{};
        if (const fastgltf::Camera::Perspective* const perspective =
                std::get_if<fastgltf::Camera::Perspective>(&camera.camera))
        {
            row.verticalFov = static_cast<Float32>(perspective->yfov);
            row.aspectRatio =
                perspective->aspectRatio.has_value() ? static_cast<Float32>(*perspective->aspectRatio) : 0.0f;
            row.nearZ = static_cast<Float32>(perspective->znear);
            row.farZ = perspective->zfar.has_value() ? static_cast<Float32>(*perspective->zfar) : 0.0f;
        }
        cameras.pushBack(row);
    }

    asset::SceneBlobHeader header{};
    header.entityCount = static_cast<UInt32>(entities.size());
    header.materialRefCount = static_cast<UInt32>(materialRefs.size());
    header.lightCount = static_cast<UInt32>(lights.size());
    header.cameraCount = static_cast<UInt32>(cameras.size());
    header.skinCount = static_cast<UInt32>(skins.size());
    header.jointCount = static_cast<UInt32>(joints.size());
    gp::Vector<UInt8> chunk{};
    chunk.append(reinterpret_cast<const UInt8*>(&header), sizeof(header));
    chunk.append(reinterpret_cast<const UInt8*>(entities.data()), entities.size() * sizeof(asset::SceneEntity));
    chunk.append(reinterpret_cast<const UInt8*>(materialRefs.data()), materialRefs.size() * sizeof(asset::AssetId));
    chunk.append(reinterpret_cast<const UInt8*>(lights.data()), lights.size() * sizeof(asset::SceneLight));
    chunk.append(reinterpret_cast<const UInt8*>(cameras.data()), cameras.size() * sizeof(asset::SceneCamera));
    chunk.append(reinterpret_cast<const UInt8*>(skins.data()), skins.size() * sizeof(asset::SceneSkin));
    chunk.append(reinterpret_cast<const UInt8*>(joints.data()), joints.size() * sizeof(asset::SceneJoint));

    const UInt64 sourceHash =
        import.context->makeSourceHash(gp::ConstVectorView<UInt8>(chunk.data(), chunk.size()), {});
    const bool isCooked = cookCached(
        import,
        asset::AssetType::Scene,
        id,
        sourceHash,
        kGltfImporterVersion,
        [&chunk, &entities, &materialRefs, id, sourceHash](gp::Vector<UInt8>& outBlob) -> bool
    {
        AssetBlobWriter writer(asset::AssetType::Scene, id, sourceHash, kGltfImporterVersion);
        for (const asset::SceneEntity& entity: entities)
        {
            writer.addDependency(entity.mesh);
        }
        for (const asset::AssetId material: materialRefs)
        {
            writer.addDependency(material);
        }
        writer.addChunk(asset::ChunkType::Scene, gp::ConstVectorView<UInt8>(chunk.data(), chunk.size()));
        outBlob = writer.finish();
        return true;
    }
    );
    return isCooked ? id : asset::kInvalidAssetId;
}

}   // namespace

asset::AssetId importGltf(const gp::StringView sourceUri, CookContext& context, ManifestWriter& manifest) noexcept
{
    if (context.getDerivedDataCache() == nullptr)
    {
        GP_LOG_ERROR(LogGltfImporter, "glTF: importing '{}' needs a derived-data cache.", sourceUri);
        return asset::kInvalidAssetId;
    }

    gp::Vector<UInt8> jsonBytes{};
    if (!readFile(sourceUri, jsonBytes))
    {
        return asset::kInvalidAssetId;
    }
    fastgltf::Expected<fastgltf::GltfDataBuffer> dataBuffer = fastgltf::GltfDataBuffer::FromBytes(
        reinterpret_cast<const std::byte*>(jsonBytes.data()), static_cast<std::size_t>(jsonBytes.size())
    );
    if (dataBuffer.error() != fastgltf::Error::None)
    {
        GP_LOG_ERROR(LogGltfImporter, "glTF: '{}' buffer setup failed.", sourceUri);
        return asset::kInvalidAssetId;
    }

    // No loading options: fastgltf only parses, and every file access goes through the VFS.
    fastgltf::Parser parser(
        fastgltf::Extensions::KHR_texture_transform | fastgltf::Extensions::KHR_materials_emissive_strength |
        fastgltf::Extensions::KHR_lights_punctual | fastgltf::Extensions::KHR_materials_clearcoat |
        fastgltf::Extensions::KHR_materials_sheen | fastgltf::Extensions::KHR_materials_anisotropy |
        fastgltf::Extensions::KHR_materials_iridescence
    );
    fastgltf::Expected<fastgltf::Asset> parsed =
        parser.loadGltf(dataBuffer.get(), std::filesystem::path{}, fastgltf::Options::DecomposeNodeMatrices);
    if (parsed.error() != fastgltf::Error::None)
    {
        GP_LOG_ERROR(
            LogGltfImporter,
            "glTF: '{}' parse failed: {}.",
            sourceUri,
            toStringView(fastgltf::getErrorMessage(parsed.error()))
        );
        return asset::kInvalidAssetId;
    }
    fastgltf::Asset& asset = parsed.get();

    const USize lastSlash = sourceUri.findLastOf('/');
    ImportContext import{};
    import.asset = &asset;
    import.sourceUri = sourceUri;
    import.baseDirectoryUri = sourceUri.substr(0u, lastSlash == gp::StringView::npos ? 0u : lastSlash + 1u);
    import.context = &context;
    import.cache = context.getDerivedDataCache();
    import.manifest = &manifest;
    import.imageFiles.resize(static_cast<USize>(asset.images.size()));

    gp::Vector<gp::Vector<UInt8>> bufferStorage{};
    if (!loadExternalBuffers(asset, import.baseDirectoryUri, bufferStorage))
    {
        GP_LOG_ERROR(LogGltfImporter, "glTF: '{}' external buffers could not be loaded.", sourceUri);
        return asset::kInvalidAssetId;
    }
    import.documentHash = hashDocument(asset, gp::ConstVectorView<UInt8>(jsonBytes.data(), jsonBytes.size()));

    gp::Vector<asset::AssetId> materialIds{};
    for (USize materialIndex = 0u; materialIndex < asset.materials.size(); ++materialIndex)
    {
        materialIds.pushBack(cookMaterialAsset(import, materialIndex));
    }

    const MeshCookSettings meshSettings{};
    const UInt64 meshHash = context.makeSourceHash(
        gp::ConstVectorView<UInt8>(reinterpret_cast<const UInt8*>(&import.documentHash), sizeof(UInt64)),
        gp::ConstVectorView<UInt8>(reinterpret_cast<const UInt8*>(&meshSettings), sizeof(meshSettings))
    );
    gp::Vector<asset::AssetId> meshIds{};
    gp::Vector<gp::Vector<UInt32>> meshSectionMaterials{};
    meshIds.resize(static_cast<USize>(asset.meshes.size()), asset::kInvalidAssetId);
    meshSectionMaterials.resize(static_cast<USize>(asset.meshes.size()));
    for (USize meshIndex = 0u; meshIndex < asset.meshes.size(); ++meshIndex)
    {
        const gp::String uri = makeSubAssetUri(sourceUri, "mesh", meshIndex);
        const asset::AssetId id = context.registerAsset(uri.view());
        MeshDescription description{};
        if (id == asset::kInvalidAssetId ||
            !buildMeshDescription(asset, asset.meshes[meshIndex], description, meshSectionMaterials[meshIndex]))
        {
            GP_LOG_WARNING(LogGltfImporter, "glTF: mesh {} of '{}' has no triangles.", meshIndex, sourceUri);
            continue;
        }
        const bool isCooked = cookCached(
            import,
            asset::AssetType::Mesh,
            id,
            meshHash,
            kMeshCookerVersion,
            [&description, &meshSettings, id, meshHash](gp::Vector<UInt8>& outBlob) -> bool
        {
            AssetBlobWriter writer(asset::AssetType::Mesh, id, meshHash, kMeshCookerVersion);
            if (!cookMesh(description, meshSettings, writer))
            {
                return false;
            }
            outBlob = writer.finish();
            return true;
        }
        );
        if (!isCooked)
        {
            GP_LOG_WARNING(LogGltfImporter, "glTF: mesh {} of '{}' could not be cooked.", meshIndex, sourceUri);
            continue;
        }
        meshIds[meshIndex] = id;
    }

    const asset::AssetId sceneId = cookSceneAsset(import, meshIds, meshSectionMaterials, materialIds);
    if (sceneId != asset::kInvalidAssetId)
    {
        GP_LOG_INFO(
            LogGltfImporter,
            "glTF: cooked '{}' ({} meshes, {} materials).",
            sourceUri,
            asset.meshes.size(),
            asset.materials.size()
        );
    }
    return sceneId;
}

}   // namespace gp::cooker
