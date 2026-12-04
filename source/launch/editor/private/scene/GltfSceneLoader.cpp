// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "GltfSceneLoader.hpp"
#include "EditorLog.hpp"
#include "geometry/VertexPacking.hpp"
#include "maths/geometry/primitives/Aabb.hpp"
#include "maths/matrix/Matrix4x4.hpp"
#include "platforms/base/system/FileSystem.hpp"
#include "resources/GpuResourceManager.hpp"
#include "scene/components/MeshComponents.hpp"
#include "scene/components/TransformComponents.hpp"
#include "vfs/VirtualFileSystem.hpp"
#include "world/World.hpp"
#include <cmath>
#include <filesystem>
#include <variant>

GP_THIRD_PARTY_INCLUDES_START
#include <fastgltf/core.hpp>
#include <fastgltf/tools.hpp>
#include <fastgltf/types.hpp>

// The only translation unit that compiles stb_image; RGBA8 decode from memory is all the loader needs.
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#include <stb_image.h>
GP_THIRD_PARTY_INCLUDES_END

namespace gp::editor
{

namespace
{

/// @brief Spawns a root entity drawing `mesh` with `material` at `worldFromLocal`.
/// @param[in,out] world World receiving the entity.
/// @param[in] mesh Mesh drawn.
/// @param[in] material Material of section 0 (invalid: the default material).
/// @param[in] worldFromLocal Placement.
/// @return The entity.
ecs::Entity spawnMeshEntity(
    ecs::World& world,
    const renderer::MeshHandle mesh,
    const renderer::MaterialHandle material,
    const gp::math::Matrix3x4F& worldFromLocal
) noexcept
{
    const ecs::Entity entity = world.create();
    world.add(entity, engine::makeLocalTransform(worldFromLocal));
    world.add(entity, engine::WorldTransform{});
    engine::StaticMeshComponent meshComponent{};
    meshComponent.mesh = mesh;
    meshComponent.material = material;
    world.add(entity, meshComponent);
    return entity;
}

/// @brief Converts a `std::string_view` coming out of fastgltf into an engine view (no copy).
/// @param[in] view Standard view.
/// @return Engine view over the same characters.
[[nodiscard]] gp::StringView toStringView(const std::string_view view) noexcept
{
    return gp::StringView(view.data(), static_cast<gp::USize>(view.size()));
}

/// @brief Reads a whole file addressed by a VFS URI into memory.
/// @param[in] vfsUri Logical VFS URI.
/// @param[out] outBytes Receives the file content.
/// @return True if the URI resolved to a readable, non-empty file.
[[nodiscard]] bool readVfsFile(const gp::StringView vfsUri, gp::Vector<gp::Byte>& outBytes) noexcept
{
    const gp::Expected<gp::PathBuffer, gp::vfs::VfsError> physicalPath =
        gp::vfs::VirtualFileSystem::resolvePhysicalPath(vfsUri);
    if (!physicalPath.hasValue())
    {
        GP_LOG_ERROR(LogEditor, "glTF: cannot resolve '{}' through the VFS.", vfsUri);
        return false;
    }

    const gp::Expected<gp::USize, gp::platform::FileError> readResult =
        gp::platform::FileSystem::readAllBytes(physicalPath.value().view(), outBytes);
    if (!readResult.hasValue() || readResult.value() == 0u)
    {
        GP_LOG_ERROR(LogEditor, "glTF: failed to read '{}' ({}).", vfsUri, physicalPath.value().view());
        return false;
    }
    return true;
}

/// @brief Builds the VFS URI of a file referenced relative to the glTF document.
/// @param[in] baseDirectoryUri VFS directory of the glTF file, ending with `/`.
/// @param[in] relativePath Decoded relative path from the glTF `uri` field.
/// @return Combined VFS URI.
[[nodiscard]] gp::String
    makeSiblingUri(const gp::StringView baseDirectoryUri, const std::string_view relativePath) noexcept
{
    gp::String uri(baseDirectoryUri);
    uri.append(toStringView(relativePath));
    return uri;
}

/// @brief Replaces every external (`uri`) buffer of the asset with bytes read through the VFS.
/// @details fastgltf is parsed without `Options::LoadExternalBuffers`, so file references stay unresolved
///          `sources::URI` entries; they are swapped for `sources::ByteView` spans over @p outStorage. GLB-embedded and
///          base64 data-URI buffers are already decoded by fastgltf and left untouched.
/// @param[in,out] asset Parsed asset whose buffers are patched.
/// @param[in] baseDirectoryUri VFS directory of the glTF file, ending with `/`.
/// @param[out] outStorage Owns the loaded bytes; must outlive every accessor read on @p asset.
/// @return True if every external buffer was loaded.
[[nodiscard]] bool loadExternalBuffers(
    fastgltf::Asset& asset, const gp::StringView baseDirectoryUri, gp::Vector<gp::Vector<gp::Byte>>& outStorage
) noexcept
{
    outStorage.reserve(static_cast<gp::USize>(asset.buffers.size()));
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
                LogEditor, "glTF: buffer URI '{}' is not a local path.", toStringView(uriSource->uri->string())
            );
            return false;
        }

        gp::Vector<gp::Byte>& bytes = outStorage.emplaceBack();
        const gp::String bufferUri = makeSiblingUri(baseDirectoryUri, uriSource->uri->path());
        if (!readVfsFile(bufferUri.view(), bytes) || bytes.size() < uriSource->fileByteOffset + buffer.byteLength)
        {
            return false;
        }

        buffer.data = fastgltf::sources::ByteView{
            std::span<const std::byte>(bytes.data() + uriSource->fileByteOffset, buffer.byteLength),
            fastgltf::MimeType::None
        };
    }
    return true;
}

/// @brief Every GPU resource one load created, so a failed load can give them back.
struct LoadedResources
{
    gp::Vector<renderer::TextureHandle> textures{};
    gp::Vector<renderer::MaterialHandle> materials{};
    gp::Vector<renderer::MeshHandle> meshes{};

    /// @brief Releases everything listed and forgets it.
    /// @param[in,out] resources Manager that created the handles.
    void release(renderer::GpuResourceManager& resources) noexcept
    {
        for (const renderer::TextureHandle handle: textures)
        {
            resources.release(handle);
        }
        for (const renderer::MaterialHandle handle: materials)
        {
            resources.release(handle);
        }
        for (const renderer::MeshHandle handle: meshes)
        {
            resources.release(handle);
        }
        textures.clear();
        materials.clear();
        meshes.clear();
    }
};

/// @brief Creates a 2D RGBA8 texture with a single mip through the resource manager.
/// @param[in,out] resources Manager creating the texture.
/// @param[in] debugName RHI debug label.
/// @param[in] width Width in texels.
/// @param[in] height Height in texels.
/// @param[in] rgba8Pixels Tightly packed RGBA8 pixels (`width * height * 4` bytes); free once this returns.
/// @return The texture, or an invalid handle on failure.
[[nodiscard]] renderer::TextureHandle createTextureRGBA8(
    renderer::GpuResourceManager& resources,
    const gp::StringView debugName,
    const gp::UInt32 width,
    const gp::UInt32 height,
    const gp::UInt8* const rgba8Pixels
) noexcept
{
    // shortcut: single mip, sRGB-encoded bytes stored as UNorm (the scene target is UNorm too); cook textures offline
    //           with mips and an sRGB format once the asset pipeline lands.
    renderer::TextureUploadDesc desc{};
    desc.debugName = debugName;
    desc.layout.width = width;
    desc.layout.height = height;
    desc.layout.format = math::PixelFormat::R8G8B8A8_UNorm;
    desc.layout.usage = rendercore::TextureUsage::UI;
    desc.layout.mipCount = 1u;
    desc.layout.firstTailMip = 1u;
    const gp::ConstVectorView<gp::UInt8> mip(rgba8Pixels, static_cast<gp::USize>(width) * height * 4u);
    desc.mips = gp::ConstVectorView<gp::ConstVectorView<gp::UInt8>>(&mip, 1u);
    return resources.createTexture(desc);
}

/// @brief Fetches the encoded (PNG / JPEG) bytes of a glTF image, wherever they live.
/// @param[in] asset Parsed asset with resolved buffers.
/// @param[in] image Image to read.
/// @param[in] baseDirectoryUri VFS directory of the glTF file, ending with `/`.
/// @param[out] outFileBytes Backing storage when the image is an external file.
/// @param[out] outEncoded Receives a view over the encoded bytes.
/// @return True if the bytes were found.
[[nodiscard]] bool getEncodedImageBytes(
    const fastgltf::Asset& asset,
    const fastgltf::Image& image,
    const gp::StringView baseDirectoryUri,
    gp::Vector<gp::Byte>& outFileBytes,
    std::span<const std::byte>& outEncoded
) noexcept
{
    if (const fastgltf::sources::URI* const uriSource = std::get_if<fastgltf::sources::URI>(&image.data))
    {
        if (!uriSource->uri->isLocalPath() ||
            !readVfsFile(makeSiblingUri(baseDirectoryUri, uriSource->uri->path()).view(), outFileBytes))
        {
            return false;
        }
        outEncoded = std::span<const std::byte>(outFileBytes.data(), outFileBytes.size());
        return true;
    }
    if (const fastgltf::sources::Array* const arraySource = std::get_if<fastgltf::sources::Array>(&image.data))
    {
        outEncoded = std::span<const std::byte>(arraySource->bytes.data(), arraySource->bytes.size_bytes());
        return true;
    }
    if (const fastgltf::sources::BufferView* const viewSource = std::get_if<fastgltf::sources::BufferView>(&image.data))
    {
        outEncoded = fastgltf::DefaultBufferDataAdapter{}(asset, viewSource->bufferViewIndex);
        return true;
    }
    return false;
}

/// @brief Decodes and uploads every glTF image.
/// @param[in] asset Parsed asset with resolved buffers.
/// @param[in] baseDirectoryUri VFS directory of the glTF file, ending with `/`.
/// @param[in,out] resources Manager creating the textures.
/// @param[in,out] ioLoaded Receives every created texture.
/// @param[out] outImageToTexture Receives the texture of each glTF image (invalid, so a fallback, on failure).
void loadImages(
    const fastgltf::Asset& asset,
    const gp::StringView baseDirectoryUri,
    renderer::GpuResourceManager& resources,
    LoadedResources& ioLoaded,
    gp::Vector<renderer::TextureHandle>& outImageToTexture
) noexcept
{
    outImageToTexture.resize(static_cast<gp::USize>(asset.images.size()), renderer::TextureHandle::invalid());
    for (gp::USize imageIndex = 0u; imageIndex < asset.images.size(); ++imageIndex)
    {
        const fastgltf::Image& image = asset.images[imageIndex];

        gp::Vector<gp::Byte> fileBytes{};
        std::span<const std::byte> encoded{};
        if (!getEncodedImageBytes(asset, image, baseDirectoryUri, fileBytes, encoded) || encoded.empty())
        {
            GP_LOG_WARNING(
                LogEditor, "glTF: image {} ('{}') has no readable data.", imageIndex, toStringView(image.name)
            );
            continue;
        }

        int width = 0;
        int height = 0;
        int sourceChannels = 0;
        stbi_uc* const pixels = stbi_load_from_memory(
            reinterpret_cast<const stbi_uc*>(encoded.data()),
            static_cast<int>(encoded.size()),
            &width,
            &height,
            &sourceChannels,
            STBI_rgb_alpha
        );
        if (pixels == nullptr)
        {
            GP_LOG_WARNING(
                LogEditor,
                "glTF: image {} ('{}') decode failed: {}.",
                imageIndex,
                toStringView(image.name),
                stbi_failure_reason()
            );
            continue;
        }

        const renderer::TextureHandle texture = createTextureRGBA8(
            resources, "GltfTexture", static_cast<gp::UInt32>(width), static_cast<gp::UInt32>(height), pixels
        );
        stbi_image_free(pixels);
        if (!texture.isValid())
        {
            GP_LOG_WARNING(LogEditor, "glTF: image {} ({}x{}) texture creation failed.", imageIndex, width, height);
            continue;
        }

        outImageToTexture[imageIndex] = texture;
        ioLoaded.textures.pushBack(texture);
    }
}

/// @brief Creates one renderer material per glTF material (in order; invalid, so the default material, on failure).
/// @param[in] asset Parsed asset.
/// @param[in] imageToTexture Texture of each glTF image.
/// @param[in,out] resources Manager creating the materials.
/// @param[in,out] ioLoaded Receives every created material, indexed like `asset.materials`.
void loadMaterials(
    const fastgltf::Asset& asset,
    const gp::Vector<renderer::TextureHandle>& imageToTexture,
    renderer::GpuResourceManager& resources,
    LoadedResources& ioLoaded
) noexcept
{
    ioLoaded.materials.reserve(static_cast<gp::USize>(asset.materials.size()));
    for (const fastgltf::Material& material: asset.materials)
    {
        renderer::MaterialDesc renderMaterial{};
        for (gp::UInt32 channel = 0u; channel < 4u; ++channel)
        {
            renderMaterial.baseColorFactor[channel] = material.pbrData.baseColorFactor[channel];
        }

        if (material.pbrData.baseColorTexture.has_value())
        {
            const fastgltf::Texture& texture = asset.textures[material.pbrData.baseColorTexture->textureIndex];
            if (texture.imageIndex.has_value())
            {
                renderMaterial.baseColorTexture = imageToTexture[*texture.imageIndex];
            }
        }

        renderMaterial.metallicFactor = material.pbrData.metallicFactor;
        renderMaterial.roughnessFactor = material.pbrData.roughnessFactor;
        if (material.pbrData.metallicRoughnessTexture.has_value())
        {
            const fastgltf::Texture& texture = asset.textures[material.pbrData.metallicRoughnessTexture->textureIndex];
            if (texture.imageIndex.has_value())
            {
                renderMaterial.metallicRoughnessTexture = imageToTexture[*texture.imageIndex];
            }
        }

        if (material.normalTexture.has_value())
        {
            renderMaterial.normalScale = material.normalTexture->scale;
            const fastgltf::Texture& texture = asset.textures[material.normalTexture->textureIndex];
            if (texture.imageIndex.has_value())
            {
                renderMaterial.normalTexture = imageToTexture[*texture.imageIndex];
            }
        }

        if (material.occlusionTexture.has_value())
        {
            renderMaterial.occlusionStrength = material.occlusionTexture->strength;
            const fastgltf::Texture& texture = asset.textures[material.occlusionTexture->textureIndex];
            if (texture.imageIndex.has_value())
            {
                renderMaterial.occlusionTexture = imageToTexture[*texture.imageIndex];
            }
        }

        const gp::Float32 emissiveStrength = material.emissiveStrength;
        for (gp::UInt32 channel = 0u; channel < 3u; ++channel)
        {
            renderMaterial.emissiveFactor[channel] = material.emissiveFactor[channel] * emissiveStrength;
        }
        if (material.emissiveTexture.has_value())
        {
            const fastgltf::Texture& texture = asset.textures[material.emissiveTexture->textureIndex];
            if (texture.imageIndex.has_value())
            {
                renderMaterial.emissiveTexture = imageToTexture[*texture.imageIndex];
            }
        }

        renderMaterial.alphaCutoff = (material.alphaMode == fastgltf::AlphaMode::Mask) ? material.alphaCutoff : 0.0f;
        ioLoaded.materials.pushBack(resources.createMaterial(renderMaterial));
    }
}

/// @brief Interleaved full-precision vertex the loader builds and generates tangents on, before stream encoding.
struct LoaderVertex
{
    gp::Float32 position[3];                            ///< Object-space position.
    gp::Float32 normal[3];                              ///< Object-space normal (zero when the source has none).
    gp::Float32 uv[2];                                  ///< Texture coordinate.
    gp::Float32 tangent[4]{ 1.0f, 0.0f, 0.0f, 1.0f };   ///< Object-space tangent and bitangent sign (`w`).
};

/// @brief Returns `vector` normalized, or `fallback` when it is too short to have a direction.
/// @param[in] vector Vector to normalize.
/// @param[in] fallback Unit vector used for degenerate input.
/// @return Unit vector.
[[nodiscard]] math::Vector3<gp::Float32>
    normalizeOr(const math::Vector3<gp::Float32>& vector, const math::Vector3<gp::Float32>& fallback) noexcept
{
    const gp::Float32 length = vector.length();
    return (length > 1e-6f) ? vector / length : fallback;
}

/// @brief Encodes one mesh to the `rendercore` split streams and uploads it into the geometry pool.
/// @details The mesh's UV bounding box becomes its section's `uv0ScaleBias`, so its `UNorm16` UVs use the full 16-bit
///          range. Octahedral encoding has no zero vector: a missing normal becomes `+Y` and a missing tangent `+X`,
///          which the G-buffer pass already treats as "no normal map basis".
/// @param[in,out] resources Manager creating the mesh.
/// @param[in] debugName Debug label.
/// @param[in] vertices Interleaved vertices of the mesh.
/// @param[in] indices Triangle-list indices of the mesh (`UInt32`); a trailing partial triangle is dropped.
/// @param[in] localBounds Mesh-space bounds of `vertices`.
/// @return The mesh (one LOD, one section, material slot 0), or an invalid handle on failure.
[[nodiscard]] renderer::MeshHandle createMesh(
    renderer::GpuResourceManager& resources,
    const gp::StringView debugName,
    const gp::Vector<LoaderVertex>& vertices,
    const gp::Vector<gp::UInt32>& indices,
    const math::Aabb& localBounds
) noexcept
{
    math::Vector2<gp::Float32> minUV{ 1e30f, 1e30f };
    math::Vector2<gp::Float32> maxUV{ -1e30f, -1e30f };
    for (const LoaderVertex& vertex: vertices)
    {
        minUV.x = (vertex.uv[0] < minUV.x) ? vertex.uv[0] : minUV.x;
        minUV.y = (vertex.uv[1] < minUV.y) ? vertex.uv[1] : minUV.y;
        maxUV.x = (vertex.uv[0] > maxUV.x) ? vertex.uv[0] : maxUV.x;
        maxUV.y = (vertex.uv[1] > maxUV.y) ? vertex.uv[1] : maxUV.y;
    }
    const rendercore::UVScaleBias uvScaleBias =
        vertices.isEmpty() ? rendercore::UVScaleBias{} : rendercore::computeUVScaleBias(minUV, maxUV);

    gp::Vector<rendercore::VertexPosition> positions{};
    gp::Vector<rendercore::VertexTangentFrame> tangentFrames{};
    gp::Vector<rendercore::VertexUV> uv0{};
    positions.reserve(vertices.size());
    tangentFrames.reserve(vertices.size());
    uv0.reserve(vertices.size());
    gp::Float32 radius = 0.0f;
    const math::Vector3<gp::Float32> center = localBounds.getCenter();
    for (const LoaderVertex& vertex: vertices)
    {
        const math::Vector3<gp::Float32> normal = normalizeOr(
            math::Vector3<gp::Float32>{ vertex.normal[0], vertex.normal[1], vertex.normal[2] },
            math::Vector3<gp::Float32>{ 0.0f, 1.0f, 0.0f }
        );
        const math::Vector3<gp::Float32> tangent = normalizeOr(
            math::Vector3<gp::Float32>{ vertex.tangent[0], vertex.tangent[1], vertex.tangent[2] },
            math::Vector3<gp::Float32>{ 1.0f, 0.0f, 0.0f }
        );
        positions.pushBack(rendercore::VertexPosition{ vertex.position[0], vertex.position[1], vertex.position[2] });
        tangentFrames.pushBack(rendercore::packTangentFrame(normal, tangent, vertex.tangent[3]));
        uv0.pushBack(rendercore::packUV(math::Vector2<gp::Float32>{ vertex.uv[0], vertex.uv[1] }, uvScaleBias));
        const gp::Float32 distance =
            (math::Vector3<gp::Float32>{ vertex.position[0], vertex.position[1], vertex.position[2] } - center)
                .length();
        radius = (distance > radius) ? distance : radius;
    }

    const gp::UInt32 vertexCount = static_cast<gp::UInt32>(vertices.size());
    const gp::UInt32 indexCount = static_cast<gp::UInt32>(indices.size() - (indices.size() % 3u));
    rendercore::MeshLod lod{};
    lod.vertexCount = vertexCount;
    lod.indexCount = indexCount;
    lod.sectionCount = 1u;
    rendercore::MeshSection section{};
    section.uv0ScaleBias = uvScaleBias;
    section.indexCount = indexCount;

    renderer::MeshUploadDesc desc{};
    desc.debugName = debugName;
    desc.layout.bounds = rendercore::MeshBounds::fromAabb(localBounds, radius);
    desc.layout.vertexCount = vertexCount;
    desc.layout.indexCount = indexCount;
    desc.layout.sectionCount = 1u;
    desc.layout.lodCount = 1u;
    desc.layout.indexFormat = rendercore::IndexFormat::UInt32;
    desc.lods = gp::ConstVectorView<rendercore::MeshLod>(&lod, 1u);
    desc.sections = gp::ConstVectorView<rendercore::MeshSection>(&section, 1u);
    desc.vertexStreams[static_cast<gp::UInt32>(rendercore::VertexStream::Position)] = gp::ConstVectorView<gp::UInt8>(
        reinterpret_cast<const gp::UInt8*>(positions.data()), positions.size() * sizeof(rendercore::VertexPosition)
    );
    desc.vertexStreams[static_cast<gp::UInt32>(rendercore::VertexStream::TangentFrame)] =
        gp::ConstVectorView<gp::UInt8>(
            reinterpret_cast<const gp::UInt8*>(tangentFrames.data()),
            tangentFrames.size() * sizeof(rendercore::VertexTangentFrame)
        );
    desc.vertexStreams[static_cast<gp::UInt32>(rendercore::VertexStream::UV0)] = gp::ConstVectorView<gp::UInt8>(
        reinterpret_cast<const gp::UInt8*>(uv0.data()), uv0.size() * sizeof(rendercore::VertexUV)
    );
    desc.indices = gp::ConstVectorView<gp::UInt8>(
        reinterpret_cast<const gp::UInt8*>(indices.data()), static_cast<gp::USize>(indexCount) * sizeof(gp::UInt32)
    );
    return resources.createMesh(desc);
}

/// @brief Synthesizes smooth per-vertex tangents and handedness (`w`) from positions, normals, UVs and triangle
/// indices.
/// @details Uses Lengyel's tangent/bitangent accumulation followed by Gram-Schmidt orthogonalization against each
///          vertex normal, falling back to an arbitrary perpendicular axis when UVs are degenerate.
/// @param[in,out] ioVertices Vertex array whose `tangent` field is populated.
/// @param[in] indices Triangle-list index array.
void generateVertexTangents(gp::Vector<LoaderVertex>& ioVertices, const gp::Vector<gp::UInt32>& indices) noexcept
{
    const gp::USize vertexCount = ioVertices.size();
    gp::Vector<gp::Float32> tan1{};
    gp::Vector<gp::Float32> tan2{};
    tan1.resize(vertexCount * 3u, 0.0f);
    tan2.resize(vertexCount * 3u, 0.0f);

    const gp::USize triangleCount = indices.size() / 3u;
    for (gp::USize tri = 0u; tri < triangleCount; ++tri)
    {
        const gp::UInt32 i0 = indices[tri * 3u + 0u];
        const gp::UInt32 i1 = indices[tri * 3u + 1u];
        const gp::UInt32 i2 = indices[tri * 3u + 2u];
        if (i0 >= vertexCount || i1 >= vertexCount || i2 >= vertexCount)
        {
            continue;
        }

        const LoaderVertex& v0 = ioVertices[i0];
        const LoaderVertex& v1 = ioVertices[i1];
        const LoaderVertex& v2 = ioVertices[i2];

        const gp::Float32 x1 = v1.position[0] - v0.position[0];
        const gp::Float32 y1 = v1.position[1] - v0.position[1];
        const gp::Float32 z1 = v1.position[2] - v0.position[2];
        const gp::Float32 x2 = v2.position[0] - v0.position[0];
        const gp::Float32 y2 = v2.position[1] - v0.position[1];
        const gp::Float32 z2 = v2.position[2] - v0.position[2];

        const gp::Float32 s1 = v1.uv[0] - v0.uv[0];
        const gp::Float32 t1 = v1.uv[1] - v0.uv[1];
        const gp::Float32 s2 = v2.uv[0] - v0.uv[0];
        const gp::Float32 t2 = v2.uv[1] - v0.uv[1];

        const gp::Float32 det = s1 * t2 - s2 * t1;
        if (std::fabs(det) < 1e-8f)
        {
            continue;
        }
        const gp::Float32 invDet = 1.0f / det;
        const gp::Float32 sx = (t2 * x1 - t1 * x2) * invDet;
        const gp::Float32 sy = (t2 * y1 - t1 * y2) * invDet;
        const gp::Float32 sz = (t2 * z1 - t1 * z2) * invDet;
        const gp::Float32 tx = (s1 * x2 - s2 * x1) * invDet;
        const gp::Float32 ty = (s1 * y2 - s2 * y1) * invDet;
        const gp::Float32 tz = (s1 * z2 - s2 * z1) * invDet;

        for (const gp::UInt32 idx: { i0, i1, i2 })
        {
            tan1[idx * 3u + 0u] += sx;
            tan1[idx * 3u + 1u] += sy;
            tan1[idx * 3u + 2u] += sz;
            tan2[idx * 3u + 0u] += tx;
            tan2[idx * 3u + 1u] += ty;
            tan2[idx * 3u + 2u] += tz;
        }
    }

    for (gp::USize i = 0u; i < vertexCount; ++i)
    {
        LoaderVertex& v = ioVertices[i];
        gp::Float32 nx = v.normal[0];
        gp::Float32 ny = v.normal[1];
        gp::Float32 nz = v.normal[2];
        const gp::Float32 nLen = std::sqrt(nx * nx + ny * ny + nz * nz);
        if (nLen > 1e-6f)
        {
            nx /= nLen;
            ny /= nLen;
            nz /= nLen;
        }
        else
        {
            nx = 0.0f;
            ny = 1.0f;
            nz = 0.0f;
        }

        const gp::Float32 tx = tan1[i * 3u + 0u];
        const gp::Float32 ty = tan1[i * 3u + 1u];
        const gp::Float32 tz = tan1[i * 3u + 2u];

        // Gram-Schmidt orthogonalize: T' = normalize(T - N * dot(N, T)).
        const gp::Float32 nDotT = nx * tx + ny * ty + nz * tz;
        gp::Float32 ox = tx - nx * nDotT;
        gp::Float32 oy = ty - ny * nDotT;
        gp::Float32 oz = tz - nz * nDotT;
        const gp::Float32 oLen = std::sqrt(ox * ox + oy * oy + oz * oz);
        if (oLen > 1e-6f)
        {
            ox /= oLen;
            oy /= oLen;
            oz /= oLen;

            // Handedness sign: +1 when (N x T) aligns with accumulated bitangent B, -1 otherwise.
            const gp::Float32 cx = ny * oz - nz * oy;
            const gp::Float32 cy = nz * ox - nx * oz;
            const gp::Float32 cz = nx * oy - ny * ox;
            const gp::Float32 bDot = cx * tan2[i * 3u + 0u] + cy * tan2[i * 3u + 1u] + cz * tan2[i * 3u + 2u];
            v.tangent[0] = ox;
            v.tangent[1] = oy;
            v.tangent[2] = oz;
            v.tangent[3] = (bDot < 0.0f) ? -1.0f : 1.0f;
        }
        else
        {
            // Degenerate UVs: pick an arbitrary unit vector perpendicular to N.
            const gp::Float32 refX = (std::fabs(ny) < 0.99f) ? 0.0f : 1.0f;
            const gp::Float32 refY = (std::fabs(ny) < 0.99f) ? 1.0f : 0.0f;
            gp::Float32 fx = refY * nz;
            gp::Float32 fy = -refX * nz;
            gp::Float32 fz = refX * ny - refY * nx;
            const gp::Float32 fLen = std::sqrt(fx * fx + fy * fy + fz * fz);
            if (fLen > 1e-6f)
            {
                fx /= fLen;
                fy /= fLen;
                fz /= fLen;
            }
            v.tangent[0] = fx;
            v.tangent[1] = fy;
            v.tangent[2] = fz;
            v.tangent[3] = 1.0f;
        }
    }
}

/// @brief Loads one triangle primitive as a renderer mesh.
/// @param[in] asset Parsed asset with resolved buffers.
/// @param[in] primitive Source primitive (must be a triangle list with `POSITION`).
/// @param[in,out] resources Manager creating the mesh.
/// @param[out] outMesh Receives the mesh.
/// @param[out] outLocalBounds Receives the primitive's mesh-space bounds.
/// @return True if the primitive had drawable triangles and its mesh was created.
[[nodiscard]] bool loadPrimitive(
    const fastgltf::Asset& asset,
    const fastgltf::Primitive& primitive,
    renderer::GpuResourceManager& resources,
    renderer::MeshHandle& outMesh,
    math::Aabb& outLocalBounds
) noexcept
{
    const auto positionAttribute = primitive.findAttribute("POSITION");
    if (positionAttribute == primitive.attributes.end())
    {
        return false;
    }

    const fastgltf::Accessor& positionAccessor = asset.accessors[positionAttribute->accessorIndex];
    gp::Vector<LoaderVertex> vertices{};
    vertices.resize(static_cast<gp::USize>(positionAccessor.count), LoaderVertex{});

    fastgltf::iterateAccessorWithIndex<fastgltf::math::fvec3>(
        asset,
        positionAccessor,
        [&vertices, &outLocalBounds](const fastgltf::math::fvec3 position, const std::size_t index) -> void
    {
        LoaderVertex& vertex = vertices[index];
        vertex.position[0] = position.x();
        vertex.position[1] = position.y();
        vertex.position[2] = position.z();
        outLocalBounds.merge(math::Vector3<gp::Float32>{ position.x(), position.y(), position.z() });
    }
    );

    const auto normalAttribute = primitive.findAttribute("NORMAL");
    if (normalAttribute != primitive.attributes.end())
    {
        fastgltf::iterateAccessorWithIndex<fastgltf::math::fvec3>(
            asset,
            asset.accessors[normalAttribute->accessorIndex],
            [&vertices](const fastgltf::math::fvec3 normal, const std::size_t index) -> void
        {
            vertices[index].normal[0] = normal.x();
            vertices[index].normal[1] = normal.y();
            vertices[index].normal[2] = normal.z();
        }
        );
    }

    const auto uvAttribute = primitive.findAttribute("TEXCOORD_0");
    if (uvAttribute != primitive.attributes.end())
    {
        fastgltf::iterateAccessorWithIndex<fastgltf::math::fvec2>(
            asset,
            asset.accessors[uvAttribute->accessorIndex],
            [&vertices](const fastgltf::math::fvec2 uv, const std::size_t index) -> void
        {
            vertices[index].uv[0] = uv.x();
            vertices[index].uv[1] = uv.y();
        }
        );
    }

    gp::Vector<gp::UInt32> indices{};
    if (primitive.indicesAccessor.has_value())
    {
        const fastgltf::Accessor& indexAccessor = asset.accessors[*primitive.indicesAccessor];
        indices.resize(static_cast<gp::USize>(indexAccessor.count), 0u);
        fastgltf::copyFromAccessor<std::uint32_t>(asset, indexAccessor, indices.data());
    }
    else
    {
        // Non-indexed primitive: synthesize the identity index list so every mesh takes the same indexed draw path.
        indices.resize(vertices.size(), 0u);
        for (gp::USize i = 0u; i < indices.size(); ++i)
        {
            indices[i] = static_cast<gp::UInt32>(i);
        }
    }

    if (vertices.isEmpty() || indices.size() < 3u)
    {
        return false;
    }

    const auto tangentAttribute = primitive.findAttribute("TANGENT");
    if (tangentAttribute != primitive.attributes.end())
    {
        fastgltf::iterateAccessorWithIndex<fastgltf::math::fvec4>(
            asset,
            asset.accessors[tangentAttribute->accessorIndex],
            [&vertices](const fastgltf::math::fvec4 tangent, const std::size_t index) -> void
        {
            vertices[index].tangent[0] = tangent.x();
            vertices[index].tangent[1] = tangent.y();
            vertices[index].tangent[2] = tangent.z();
            vertices[index].tangent[3] = (tangent.w() < 0.0f) ? -1.0f : 1.0f;
        }
        );
    }
    else
    {
        generateVertexTangents(vertices, indices);
    }

    outMesh = createMesh(resources, "GltfMesh", vertices, indices, outLocalBounds);
    return outMesh.isValid();
}

/// @brief Copies a fastgltf column-major matrix into a row-major `gp::math::Matrix4x4F`.
/// @param[in] matrix Source column-major matrix (`matrix[column][row]`).
/// @return Engine-side row-major matrix.
[[nodiscard]] gp::math::Matrix4x4F toMatrix4x4(const fastgltf::math::fmat4x4& matrix) noexcept
{
    gp::math::Matrix4x4F result{};
    for (gp::UInt32 row = 0u; row < 4u; ++row)
    {
        for (gp::UInt32 column = 0u; column < 4u; ++column)
        {
            result(row, column) = matrix[column][row];
        }
    }
    return result;
}

/// @brief Transforms the 8 corners of a local box by an affine matrix and grows a world box.
/// @param[in] world Row-major world matrix.
/// @param[in] local Mesh-space box.
/// @param[in,out] ioWorldBounds World box to grow.
void expandTransformedBounds(
    const gp::math::Matrix4x4F& world, const math::Aabb& local, math::Aabb& ioWorldBounds
) noexcept
{
    for (gp::UInt32 corner = 0u; corner < 8u; ++corner)
    {
        const gp::math::Vector3<gp::Float32> point(
            (corner & 1u) ? local.max.x : local.min.x,
            (corner & 2u) ? local.max.y : local.min.y,
            (corner & 4u) ? local.max.z : local.min.z
        );
        ioWorldBounds.merge(world.transformPoint(point));
    }
}

}   // namespace

bool loadGltfScene(const gp::StringView vfsUri, renderer::GpuResourceManager& resources, ecs::World& world) noexcept
{
    gp::Vector<gp::Byte> fileBytes{};
    if (!readVfsFile(vfsUri, fileBytes))
    {
        return false;
    }

    fastgltf::Expected<fastgltf::GltfDataBuffer> dataBuffer =
        fastgltf::GltfDataBuffer::FromBytes(fileBytes.data(), static_cast<std::size_t>(fileBytes.size()));
    if (dataBuffer.error() != fastgltf::Error::None)
    {
        GP_LOG_ERROR(
            LogEditor,
            "glTF: '{}' buffer setup failed: {}.",
            vfsUri,
            toStringView(fastgltf::getErrorMessage(dataBuffer.error()))
        );
        return false;
    }

    // No external loading options: fastgltf only parses, every file access stays on the VFS side.
    fastgltf::Parser parser(
        fastgltf::Extensions::KHR_texture_transform | fastgltf::Extensions::KHR_materials_emissive_strength
    );
    fastgltf::Expected<fastgltf::Asset> parsed =
        parser.loadGltf(dataBuffer.get(), std::filesystem::path{}, fastgltf::Options::None);
    if (parsed.error() != fastgltf::Error::None)
    {
        GP_LOG_ERROR(
            LogEditor, "glTF: '{}' parse failed: {}.", vfsUri, toStringView(fastgltf::getErrorMessage(parsed.error()))
        );
        return false;
    }
    fastgltf::Asset& asset = parsed.get();

    gp::String baseDirectoryUri(vfsUri);
    const gp::USize lastSlash = baseDirectoryUri.findLastOf("/");
    baseDirectoryUri.resize((lastSlash == gp::String::npos) ? 0u : lastSlash + 1u);

    gp::Vector<gp::Vector<gp::Byte>> bufferStorage{};
    if (!loadExternalBuffers(asset, baseDirectoryUri.view(), bufferStorage))
    {
        GP_LOG_ERROR(LogEditor, "glTF: '{}' external buffers could not be loaded.", vfsUri);
        return false;
    }

    // Missing textures stay invalid handles: the manager resolves them to its white / flat-normal fallbacks.
    LoadedResources loaded{};
    gp::Vector<renderer::TextureHandle> imageToTexture{};
    loadImages(asset, baseDirectoryUri.view(), resources, loaded, imageToTexture);
    loadMaterials(asset, imageToTexture, resources, loaded);

    // Flatten glTF meshes -> primitives: `meshFirstPrimitive[m]` .. `+ meshPrimitiveCount[m]` index `loaded.meshes`.
    gp::Vector<gp::UInt32> meshFirstPrimitive{};
    gp::Vector<gp::UInt32> meshPrimitiveCount{};
    gp::Vector<math::Aabb> primitiveBounds{};
    gp::Vector<renderer::MaterialHandle> primitiveMaterials{};
    meshFirstPrimitive.resize(static_cast<gp::USize>(asset.meshes.size()), 0u);
    meshPrimitiveCount.resize(static_cast<gp::USize>(asset.meshes.size()), 0u);
    for (gp::USize meshIndex = 0u; meshIndex < asset.meshes.size(); ++meshIndex)
    {
        meshFirstPrimitive[meshIndex] = static_cast<gp::UInt32>(loaded.meshes.size());
        for (const fastgltf::Primitive& primitive: asset.meshes[meshIndex].primitives)
        {
            if (primitive.type != fastgltf::PrimitiveType::Triangles)
            {
                continue;
            }

            renderer::MeshHandle mesh{};
            math::Aabb localBounds{};
            if (!loadPrimitive(asset, primitive, resources, mesh, localBounds))
            {
                GP_LOG_WARNING(LogEditor, "glTF: skipped a primitive of mesh {} (missing data).", meshIndex);
                continue;
            }
            loaded.meshes.pushBack(mesh);
            primitiveBounds.pushBack(localBounds);
            // Invalid (no or broken material): the instance resolves to the default material.
            primitiveMaterials.pushBack(
                (primitive.materialIndex.has_value() && *primitive.materialIndex < loaded.materials.size())
                    ? loaded.materials[*primitive.materialIndex]
                    : renderer::MaterialHandle::invalid()
            );
            ++meshPrimitiveCount[meshIndex];
        }
    }

    // Flatten the node tree: one instance per (node, primitive) pair, carrying its accumulated world matrix.
    gp::Vector<gp::math::Matrix4x4F> instanceWorlds{};
    gp::Vector<gp::UInt32> instancePrimitives{};
    math::Aabb worldBounds{};
    const std::size_t sceneIndex = asset.defaultScene.has_value() ? *asset.defaultScene : 0u;
    if (sceneIndex < asset.scenes.size())
    {
        fastgltf::iterateSceneNodes(
            asset,
            sceneIndex,
            fastgltf::math::fmat4x4(),
            [&instanceWorlds,
             &instancePrimitives,
             &meshFirstPrimitive,
             &meshPrimitiveCount,
             &primitiveBounds,
             &worldBounds](fastgltf::Node& node, const fastgltf::math::fmat4x4& matrix) -> void
        {
            if (!node.meshIndex.has_value())
            {
                return;
            }

            const gp::math::Matrix4x4F world = toMatrix4x4(matrix);
            const gp::UInt32 first = meshFirstPrimitive[*node.meshIndex];
            for (gp::UInt32 primitive = first; primitive < first + meshPrimitiveCount[*node.meshIndex]; ++primitive)
            {
                instanceWorlds.pushBack(world);
                instancePrimitives.pushBack(primitive);
                expandTransformedBounds(world, primitiveBounds[primitive], worldBounds);
            }
        }
        );
    }

    if (instancePrimitives.isEmpty() || worldBounds.isEmpty())
    {
        GP_LOG_ERROR(LogEditor, "glTF: '{}' has no drawable triangle geometry in its default scene.", vfsUri);
        loaded.release(resources);
        return false;
    }

    // shortcut: the node tree is flattened into root entities; spawn one entity per node with `Parent` links once
    //           the scene instantiator (cooked scenes) lands.
    for (gp::USize instance = 0u; instance < instancePrimitives.size(); ++instance)
    {
        const gp::UInt32 primitive = instancePrimitives[instance];
        static_cast<void>(spawnMeshEntity(
            world, loaded.meshes[primitive], primitiveMaterials[primitive], instanceWorlds[instance].toMatrix3x4()
        ));
    }

    GP_LOG_INFO(
        LogEditor,
        "glTF: loaded '{}' ({} meshes, {} entities, {} materials, {} textures, radius {:.2f}).",
        vfsUri,
        loaded.meshes.size(),
        instancePrimitives.size(),
        loaded.materials.size(),
        loaded.textures.size(),
        worldBounds.getExtent().length()
    );
    return true;
}

bool loadDemoScene(renderer::GpuResourceManager& resources, ecs::World& world, ecs::Entity& outAnimatedEntity) noexcept
{
    // Unit cube with 4 vertices per face, so each face keeps its own flat normal.
    constexpr gp::Float32 kFaceNormals[6u][3u] = {
        {  0.0f,  0.0f,  1.0f },
        {  0.0f,  0.0f, -1.0f },
        {  1.0f,  0.0f,  0.0f },
        { -1.0f,  0.0f,  0.0f },
        {  0.0f,  1.0f,  0.0f },
        {  0.0f, -1.0f,  0.0f }
    };
    gp::Vector<LoaderVertex> vertices{};
    gp::Vector<gp::UInt32> indices{};
    vertices.reserve(24u);
    indices.reserve(36u);
    for (const gp::Float32(&normal)[3u]: kFaceNormals)
    {
        // Two tangent axes spanning the face: `u` is any axis perpendicular to `normal`, `v = normal x u`.
        const gp::Float32 u[3] = { normal[1] + normal[2], normal[0], 0.0f };
        const gp::Float32 v[3] = { normal[1] * u[2] - normal[2] * u[1],
                                   normal[2] * u[0] - normal[0] * u[2],
                                   normal[0] * u[1] - normal[1] * u[0] };
        constexpr gp::Float32 kCorners[4u][2u] = {
            { -0.5f, -0.5f },
            {  0.5f, -0.5f },
            {  0.5f,  0.5f },
            { -0.5f,  0.5f }
        };
        const gp::UInt32 base = static_cast<gp::UInt32>(vertices.size());
        for (const gp::Float32(&corner)[2u]: kCorners)
        {
            LoaderVertex vertex{};
            for (gp::UInt32 axis = 0u; axis < 3u; ++axis)
            {
                vertex.position[axis] = normal[axis] * 0.5f + u[axis] * corner[0] + v[axis] * corner[1];
                vertex.normal[axis] = normal[axis];
            }
            vertex.uv[0] = corner[0] + 0.5f;
            vertex.uv[1] = corner[1] + 0.5f;
            vertex.tangent[0] = u[0];
            vertex.tangent[1] = u[1];
            vertex.tangent[2] = u[2];
            vertex.tangent[3] = 1.0f;
            vertices.pushBack(vertex);
        }
        const gp::UInt32 quad[6u] = { base, base + 1u, base + 2u, base, base + 2u, base + 3u };
        for (const gp::UInt32 index: quad)
        {
            indices.pushBack(index);
        }
    }

    // One cube mesh drawn with two materials: a glossy coral dielectric and a rough grey floor slab.
    renderer::MaterialDesc cubeMaterial{};
    cubeMaterial.baseColorFactor[0] = 0.90f;
    cubeMaterial.baseColorFactor[1] = 0.32f;
    cubeMaterial.baseColorFactor[2] = 0.25f;
    cubeMaterial.metallicFactor = 0.0f;
    cubeMaterial.roughnessFactor = 0.35f;
    renderer::MaterialDesc floorMaterial{};
    floorMaterial.baseColorFactor[0] = 0.55f;
    floorMaterial.baseColorFactor[1] = 0.56f;
    floorMaterial.baseColorFactor[2] = 0.60f;
    floorMaterial.metallicFactor = 0.0f;
    floorMaterial.roughnessFactor = 0.85f;
    const renderer::MaterialHandle materials[2] = { resources.createMaterial(cubeMaterial),
                                                    resources.createMaterial(floorMaterial) };
    const math::Aabb cubeBounds = math::Aabb::fromCenterExtent(
        math::Vector3<gp::Float32>{ 0.0f, 0.0f, 0.0f }, math::Vector3<gp::Float32>{ 0.5f, 0.5f, 0.5f }
    );
    const renderer::MeshHandle cube = createMesh(resources, "DemoCube", vertices, indices, cubeBounds);
    if (!cube.isValid() || !materials[0].isValid() || !materials[1].isValid())
    {
        resources.release(cube);
        resources.release(materials[0]);
        resources.release(materials[1]);
        return false;
    }

    // The cube's transform is animated by the host; the floor slab stays put.
    outAnimatedEntity = spawnMeshEntity(world, cube, materials[0], gp::math::Matrix3x4F::identity());
    static_cast<void>(spawnMeshEntity(
        world,
        cube,
        materials[1],
        (gp::math::Matrix4x4F::translation(0.0f, -1.05f, 0.0f) * gp::math::Matrix4x4F::scale(3.8f, 0.08f, 3.8f))
            .toMatrix3x4()
    ));
    return true;
}

}   // namespace gp::editor
