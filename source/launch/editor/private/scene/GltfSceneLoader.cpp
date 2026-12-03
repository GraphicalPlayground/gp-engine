// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "GltfSceneLoader.hpp"
#include "commands/CommandEnums.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "EditorLog.hpp"
#include "platforms/base/system/FileSystem.hpp"
#include "RenderScene.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "resources/TextureEnums.hpp"
#include "resources/TextureInitializer.hpp"
#include "sync/SyncEnums.hpp"
#include "vfs/VirtualFileSystem.hpp"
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

/// @brief Bounding-sphere radius the loaded scene is rescaled to, matching the orbit camera's default framing.
constexpr gp::Float32 kFitRadius = 1.5f;

/// @brief Axis-aligned bounding box accumulated in a single space.
struct Aabb
{
    gp::Float32 min[3]{ 1e30f, 1e30f, 1e30f };
    gp::Float32 max[3]{ -1e30f, -1e30f, -1e30f };

    /// @brief Grows the box to contain a point.
    /// @param[in] x Point X.
    /// @param[in] y Point Y.
    /// @param[in] z Point Z.
    void expand(const gp::Float32 x, const gp::Float32 y, const gp::Float32 z) noexcept
    {
        const gp::Float32 point[3] = { x, y, z };
        for (gp::UInt32 axis = 0u; axis < 3u; ++axis)
        {
            min[axis] = (point[axis] < min[axis]) ? point[axis] : min[axis];
            max[axis] = (point[axis] > max[axis]) ? point[axis] : max[axis];
        }
    }

    /// @brief Checks whether at least one point was accumulated.
    /// @return True when `min <= max` on every axis.
    [[nodiscard]] bool isValid() const noexcept
    {
        return min[0] <= max[0] && min[1] <= max[1] && min[2] <= max[2];
    }
};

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

/// @brief Creates a 2D RGBA8 shader-resource texture and uploads its single mip.
/// @param[in] debugName RHI debug label.
/// @param[in] width Width in texels.
/// @param[in] height Height in texels.
/// @param[in] rgba8Pixels Tightly packed RGBA8 pixels (`width * height * 4` bytes).
/// @return The texture, or an invalid reference on failure.
[[nodiscard]] gp::rhi::resource::TextureRef createTextureRGBA8(
    const gp::StringView debugName, const gp::UInt32 width, const gp::UInt32 height, const gp::UInt8* const rgba8Pixels
) noexcept
{
    // shortcut: single mip, sRGB-encoded bytes stored as UNorm (the scene target is UNorm too); add mip generation and
    //           an `_SRGB` view once the renderer moves to a linear HDR target.
    const gp::rhi::resource::TextureCreateDesc createDesc =
        gp::rhi::resource::TextureCreateDesc::create2D(
            debugName,
            static_cast<gp::Int32>(width),
            static_cast<gp::Int32>(height),
            gp::rhi::PixelFormat::R8G8B8A8_UNorm
        )
            .setFlags(gp::rhi::resource::TextureCreateFlags::ShaderResource)
            .setInitialState(gp::rhi::sync::ResourceAccess::SRVGraphics);

    gp::rhi::command::CommandListImmediate& cmdList = gp::rhi::command::getImmediateCommandList();
    gp::rhi::resource::TextureRef texture = cmdList.createTexture(createDesc);
    if (!texture.isValid())
    {
        return texture;
    }

    cmdList.updateTexture2D(
        texture.get(),
        0u,
        gp::rhi::resource::UpdateTextureRegion2D(0u, 0u, 0, 0, width, height),
        width * 4u,
        rgba8Pixels
    );
    // The caller frees the pixels right after: make sure the RHI thread consumed them.
    cmdList.immediateFlush(gp::rhi::command::ImmediateFlushType::FlushRHIThread);
    return texture;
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

/// @brief Decodes and uploads every glTF image, appending to `outScene.textures` after the white fallback.
/// @param[in] asset Parsed asset with resolved buffers.
/// @param[in] baseDirectoryUri VFS directory of the glTF file, ending with `/`.
/// @param[in,out] outScene Scene receiving the textures.
/// @param[out] outImageToTexture Receives the `RenderScene::textures` slot of each glTF image (white on failure).
void loadImages(
    const fastgltf::Asset& asset,
    const gp::StringView baseDirectoryUri,
    RenderScene& outScene,
    gp::Vector<gp::UInt32>& outImageToTexture
) noexcept
{
    outImageToTexture.resize(static_cast<gp::USize>(asset.images.size()), RenderScene::kWhiteTextureIndex);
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

        gp::rhi::resource::TextureRef texture =
            createTextureRGBA8("GltfTexture", static_cast<gp::UInt32>(width), static_cast<gp::UInt32>(height), pixels);
        stbi_image_free(pixels);
        if (!texture.isValid())
        {
            GP_LOG_WARNING(LogEditor, "glTF: image {} ({}x{}) texture creation failed.", imageIndex, width, height);
            continue;
        }

        outImageToTexture[imageIndex] = static_cast<gp::UInt32>(outScene.textures.size());
        outScene.textures.pushBack(std::move(texture));
    }
}

/// @brief Converts glTF materials into `RenderMaterial`s, plus a trailing default material for unassigned primitives.
/// @param[in] asset Parsed asset.
/// @param[in] imageToTexture Texture slot of each glTF image.
/// @param[in,out] outScene Scene receiving the materials.
void loadMaterials(
    const fastgltf::Asset& asset, const gp::Vector<gp::UInt32>& imageToTexture, RenderScene& outScene
) noexcept
{
    outScene.materials.reserve(static_cast<gp::USize>(asset.materials.size()) + 1u);
    for (const fastgltf::Material& material: asset.materials)
    {
        RenderMaterial renderMaterial{};
        for (gp::UInt32 channel = 0u; channel < 4u; ++channel)
        {
            renderMaterial.baseColorFactor[channel] = material.pbrData.baseColorFactor[channel];
        }

        if (material.pbrData.baseColorTexture.has_value())
        {
            const fastgltf::Texture& texture = asset.textures[material.pbrData.baseColorTexture->textureIndex];
            if (texture.imageIndex.has_value())
            {
                renderMaterial.baseColorTextureIndex = imageToTexture[*texture.imageIndex];
            }
        }

        renderMaterial.metallicFactor = material.pbrData.metallicFactor;
        renderMaterial.roughnessFactor = material.pbrData.roughnessFactor;
        if (material.pbrData.metallicRoughnessTexture.has_value())
        {
            const fastgltf::Texture& texture = asset.textures[material.pbrData.metallicRoughnessTexture->textureIndex];
            if (texture.imageIndex.has_value())
            {
                renderMaterial.metallicRoughnessTextureIndex = imageToTexture[*texture.imageIndex];
            }
        }

        if (material.normalTexture.has_value())
        {
            renderMaterial.normalScale = material.normalTexture->scale;
            const fastgltf::Texture& texture = asset.textures[material.normalTexture->textureIndex];
            if (texture.imageIndex.has_value())
            {
                renderMaterial.normalTextureIndex = imageToTexture[*texture.imageIndex];
            }
        }

        if (material.occlusionTexture.has_value())
        {
            renderMaterial.occlusionStrength = material.occlusionTexture->strength;
            const fastgltf::Texture& texture = asset.textures[material.occlusionTexture->textureIndex];
            if (texture.imageIndex.has_value())
            {
                renderMaterial.occlusionTextureIndex = imageToTexture[*texture.imageIndex];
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
                renderMaterial.emissiveTextureIndex = imageToTexture[*texture.imageIndex];
            }
        }

        renderMaterial.alphaCutoff = (material.alphaMode == fastgltf::AlphaMode::Mask) ? material.alphaCutoff : 0.0f;
        outScene.materials.pushBack(renderMaterial);
    }

    outScene.materials.pushBack(RenderMaterial{});
}

/// @brief CPU copy of the whole scene's geometry, uploaded once into the shared buffers of `RenderScene`.
struct SceneGeometryStaging
{
    gp::Vector<renderer::SceneVertex> vertices{};
    gp::Vector<gp::UInt32> indices{};
};

/// @brief Appends one mesh to the scene geometry and records where it landed.
/// @param[in] vertices Interleaved vertices of the mesh.
/// @param[in] indices Triangle-list indices of the mesh; the first `ioMesh.indexCount` are kept.
/// @param[in,out] ioMesh Mesh with `indexCount` set; receives `firstIndex` / `baseVertex`.
/// @param[in,out] ioStaging Scene geometry to append to.
void appendMeshGeometry(
    const gp::Vector<renderer::SceneVertex>& vertices,
    const gp::Vector<gp::UInt32>& indices,
    RenderMesh& ioMesh,
    SceneGeometryStaging& ioStaging
) noexcept
{
    ioMesh.baseVertex = static_cast<gp::Int32>(ioStaging.vertices.size());
    ioMesh.firstIndex = static_cast<gp::UInt32>(ioStaging.indices.size());
    for (const renderer::SceneVertex& vertex: vertices)
    {
        ioStaging.vertices.pushBack(vertex);
    }
    for (gp::UInt32 i = 0u; i < ioMesh.indexCount; ++i)
    {
        ioStaging.indices.pushBack(indices[i]);
    }
}

/// @brief Creates the shared GPU vertex and index buffers of the scene.
/// @param[in] staging Geometry of every mesh; must not be empty.
/// @param[in,out] ioScene Scene receiving `vertexBuffer` / `indexBuffer`.
/// @return True if both buffers were created.
[[nodiscard]] bool uploadSceneGeometry(const SceneGeometryStaging& staging, RenderScene& ioScene) noexcept
{
    gp::rhi::command::CommandListImmediate& cmdList = gp::rhi::command::getImmediateCommandList();

    gp::rhi::resource::ResourceArrayUploadView vertexUpload(
        staging.vertices.data(), static_cast<gp::UInt32>(staging.vertices.size() * sizeof(renderer::SceneVertex))
    );
    gp::rhi::resource::BufferCreateDesc vertexDesc =
        gp::rhi::resource::BufferCreateDesc::createVertex<renderer::SceneVertex>(
            "SceneVertexBuffer", static_cast<gp::UInt32>(staging.vertices.size())
        );
    vertexDesc.setInitActionResourceArray(&vertexUpload);
    ioScene.vertexBuffer = cmdList.createBuffer(vertexDesc);

    gp::rhi::resource::ResourceArrayUploadView indexUpload(
        staging.indices.data(), static_cast<gp::UInt32>(staging.indices.size() * sizeof(gp::UInt32))
    );
    gp::rhi::resource::BufferCreateDesc indexDesc = gp::rhi::resource::BufferCreateDesc::createIndex<gp::UInt32>(
        "SceneIndexBuffer", static_cast<gp::UInt32>(staging.indices.size())
    );
    indexDesc.setInitActionResourceArray(&indexUpload);
    ioScene.indexBuffer = cmdList.createBuffer(indexDesc);

    return ioScene.vertexBuffer.isValid() && ioScene.indexBuffer.isValid();
}

/// @brief Synthesizes smooth per-vertex tangents and handedness (`w`) from positions, normals, UVs and triangle
/// indices.
/// @details Uses Lengyel's tangent/bitangent accumulation followed by Gram-Schmidt orthogonalization against each
///          vertex normal, falling back to an arbitrary perpendicular axis when UVs are degenerate.
/// @param[in,out] ioVertices Vertex array whose `tangent` field is populated.
/// @param[in] indices Triangle-list index array.
void generateVertexTangents(
    gp::Vector<renderer::SceneVertex>& ioVertices, const gp::Vector<gp::UInt32>& indices
) noexcept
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

        const renderer::SceneVertex& v0 = ioVertices[i0];
        const renderer::SceneVertex& v1 = ioVertices[i1];
        const renderer::SceneVertex& v2 = ioVertices[i2];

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
        renderer::SceneVertex& v = ioVertices[i];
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

/// @brief Loads one triangle primitive as a `RenderMesh` and appends its geometry to the scene's.
/// @param[in] asset Parsed asset with resolved buffers.
/// @param[in] primitive Source primitive (must be a triangle list with `POSITION`).
/// @param[in] defaultMaterialIndex Material used when the primitive has none.
/// @param[out] outMesh Receives the counts and the mesh's range of the scene geometry.
/// @param[out] outLocalBounds Receives the primitive's mesh-space bounds.
/// @param[in,out] ioStaging Scene geometry the primitive is appended to.
/// @return True if the primitive had drawable triangles.
[[nodiscard]] bool loadPrimitive(
    const fastgltf::Asset& asset,
    const fastgltf::Primitive& primitive,
    const gp::UInt32 defaultMaterialIndex,
    RenderMesh& outMesh,
    Aabb& outLocalBounds,
    SceneGeometryStaging& ioStaging
) noexcept
{
    const auto positionAttribute = primitive.findAttribute("POSITION");
    if (positionAttribute == primitive.attributes.end())
    {
        return false;
    }

    const fastgltf::Accessor& positionAccessor = asset.accessors[positionAttribute->accessorIndex];
    gp::Vector<renderer::SceneVertex> vertices{};
    vertices.resize(static_cast<gp::USize>(positionAccessor.count), renderer::SceneVertex{});

    fastgltf::iterateAccessorWithIndex<fastgltf::math::fvec3>(
        asset,
        positionAccessor,
        [&vertices, &outLocalBounds](const fastgltf::math::fvec3 position, const std::size_t index) -> void
    {
        renderer::SceneVertex& vertex = vertices[index];
        vertex.position[0] = position.x();
        vertex.position[1] = position.y();
        vertex.position[2] = position.z();
        outLocalBounds.expand(position.x(), position.y(), position.z());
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

    outMesh.vertexCount = static_cast<gp::UInt32>(vertices.size());
    outMesh.indexCount = static_cast<gp::UInt32>(indices.size() - (indices.size() % 3u));
    outMesh.materialIndex =
        primitive.materialIndex.has_value() ? static_cast<gp::UInt32>(*primitive.materialIndex) : defaultMaterialIndex;
    if (outLocalBounds.isValid())
    {
        outMesh.localBoundsCenter[0] = (outLocalBounds.min[0] + outLocalBounds.max[0]) * 0.5f;
        outMesh.localBoundsCenter[1] = (outLocalBounds.min[1] + outLocalBounds.max[1]) * 0.5f;
        outMesh.localBoundsCenter[2] = (outLocalBounds.min[2] + outLocalBounds.max[2]) * 0.5f;
        const gp::Float32 hx = (outLocalBounds.max[0] - outLocalBounds.min[0]) * 0.5f;
        const gp::Float32 hy = (outLocalBounds.max[1] - outLocalBounds.min[1]) * 0.5f;
        const gp::Float32 hz = (outLocalBounds.max[2] - outLocalBounds.min[2]) * 0.5f;
        outMesh.localBoundsRadius = std::sqrt(hx * hx + hy * hy + hz * hz);
    }

    appendMeshGeometry(vertices, indices, outMesh, ioStaging);
    return true;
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
void expandTransformedBounds(const gp::math::Matrix4x4F& world, const Aabb& local, Aabb& ioWorldBounds) noexcept
{
    for (gp::UInt32 corner = 0u; corner < 8u; ++corner)
    {
        const gp::math::Vector3<gp::Float32> point(
            (corner & 1u) ? local.max[0] : local.min[0],
            (corner & 2u) ? local.max[1] : local.min[1],
            (corner & 4u) ? local.max[2] : local.min[2]
        );
        const gp::math::Vector3<gp::Float32> transformed = world.transformPoint(point);
        ioWorldBounds.expand(transformed.x, transformed.y, transformed.z);
    }
}

}   // namespace

bool loadGltfScene(const gp::StringView vfsUri, RenderScene& outScene) noexcept
{
    outScene.reset();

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

    const gp::UInt8 whitePixel[4] = { 255u, 255u, 255u, 255u };
    const gp::UInt8 flatNormalPixel[4] = { 128u, 128u, 255u, 255u };
    outScene.textures.pushBack(createTextureRGBA8("GltfWhiteTexture", 1u, 1u, whitePixel));
    outScene.textures.pushBack(createTextureRGBA8("GltfFlatNormalTexture", 1u, 1u, flatNormalPixel));

    gp::Vector<gp::UInt32> imageToTexture{};
    loadImages(asset, baseDirectoryUri.view(), outScene, imageToTexture);
    loadMaterials(asset, imageToTexture, outScene);
    const gp::UInt32 defaultMaterialIndex = static_cast<gp::UInt32>(outScene.materials.size() - 1u);

    // Flatten glTF meshes -> primitives: `meshFirstPrimitive[m]` .. `+ meshPrimitiveCount[m]` index `outScene.meshes`.
    gp::Vector<gp::UInt32> meshFirstPrimitive{};
    gp::Vector<gp::UInt32> meshPrimitiveCount{};
    gp::Vector<Aabb> primitiveBounds{};
    SceneGeometryStaging geometry{};
    meshFirstPrimitive.resize(static_cast<gp::USize>(asset.meshes.size()), 0u);
    meshPrimitiveCount.resize(static_cast<gp::USize>(asset.meshes.size()), 0u);
    for (gp::USize meshIndex = 0u; meshIndex < asset.meshes.size(); ++meshIndex)
    {
        meshFirstPrimitive[meshIndex] = static_cast<gp::UInt32>(outScene.meshes.size());
        for (const fastgltf::Primitive& primitive: asset.meshes[meshIndex].primitives)
        {
            if (primitive.type != fastgltf::PrimitiveType::Triangles)
            {
                continue;
            }

            RenderMesh mesh{};
            Aabb localBounds{};
            if (!loadPrimitive(asset, primitive, defaultMaterialIndex, mesh, localBounds, geometry))
            {
                GP_LOG_WARNING(LogEditor, "glTF: skipped a primitive of mesh {} (missing data).", meshIndex);
                continue;
            }
            outScene.meshes.pushBack(std::move(mesh));
            primitiveBounds.pushBack(localBounds);
            ++meshPrimitiveCount[meshIndex];
        }
    }

    // Flatten the node tree: one instance per (node, primitive) pair, carrying its accumulated world matrix.
    Aabb worldBounds{};
    const std::size_t sceneIndex = asset.defaultScene.has_value() ? *asset.defaultScene : 0u;
    if (sceneIndex < asset.scenes.size())
    {
        fastgltf::iterateSceneNodes(
            asset,
            sceneIndex,
            fastgltf::math::fmat4x4(),
            [&outScene, &meshFirstPrimitive, &meshPrimitiveCount, &primitiveBounds, &worldBounds](
                fastgltf::Node& node, const fastgltf::math::fmat4x4& matrix
            ) -> void
        {
            if (!node.meshIndex.has_value())
            {
                return;
            }

            const gp::math::Matrix4x4F world = toMatrix4x4(matrix);
            const gp::UInt32 first = meshFirstPrimitive[*node.meshIndex];
            for (gp::UInt32 primitive = first; primitive < first + meshPrimitiveCount[*node.meshIndex]; ++primitive)
            {
                outScene.worldTransforms.pushBack(world);
                outScene.instanceMeshIndices.pushBack(primitive);
                expandTransformedBounds(world, primitiveBounds[primitive], worldBounds);
            }
        }
        );
    }

    if (outScene.isEmpty() || !worldBounds.isValid())
    {
        GP_LOG_ERROR(LogEditor, "glTF: '{}' has no drawable triangle geometry in its default scene.", vfsUri);
        outScene.reset();
        return false;
    }
    if (!uploadSceneGeometry(geometry, outScene))
    {
        GP_LOG_ERROR(LogEditor, "glTF: failed to upload the geometry of '{}'.", vfsUri);
        outScene.reset();
        return false;
    }

    // shortcut: bakes a fit-to-camera root transform into the world matrices because the orbit camera only circles the
    //           origin; drop it once the camera can frame arbitrary bounds.
    const gp::Float32 center[3] = { (worldBounds.min[0] + worldBounds.max[0]) * 0.5f,
                                    (worldBounds.min[1] + worldBounds.max[1]) * 0.5f,
                                    (worldBounds.min[2] + worldBounds.max[2]) * 0.5f };
    const gp::Float32 halfX = (worldBounds.max[0] - worldBounds.min[0]) * 0.5f;
    const gp::Float32 halfY = (worldBounds.max[1] - worldBounds.min[1]) * 0.5f;
    const gp::Float32 halfZ = (worldBounds.max[2] - worldBounds.min[2]) * 0.5f;
    const gp::Float32 radius = std::sqrt(halfX * halfX + halfY * halfY + halfZ * halfZ);
    const gp::Float32 scale = (radius > 0.0f) ? kFitRadius / radius : 1.0f;
    const gp::math::Matrix4x4F fit =
        gp::math::Matrix4x4F::translation(-center[0] * scale, -center[1] * scale, -center[2] * scale) *
        gp::math::Matrix4x4F::scale(scale, scale, scale);
    for (gp::math::Matrix4x4F& world: outScene.worldTransforms)
    {
        world = fit * world;
    }

    GP_LOG_INFO(
        LogEditor,
        "glTF: loaded '{}' ({} meshes, {} instances, {} materials, {} textures, radius {:.2f} -> {:.2f}).",
        vfsUri,
        outScene.meshes.size(),
        outScene.instanceMeshIndices.size(),
        outScene.materials.size(),
        outScene.textures.size(),
        radius,
        kFitRadius
    );
    return true;
}

bool loadDemoScene(RenderScene& outScene) noexcept
{
    outScene.reset();

    // Unit cube with 4 vertices per face, so each face keeps its own flat normal.
    constexpr gp::Float32 kFaceNormals[6u][3u] = {
        {  0.0f,  0.0f,  1.0f },
        {  0.0f,  0.0f, -1.0f },
        {  1.0f,  0.0f,  0.0f },
        { -1.0f,  0.0f,  0.0f },
        {  0.0f,  1.0f,  0.0f },
        {  0.0f, -1.0f,  0.0f }
    };
    gp::Vector<renderer::SceneVertex> vertices{};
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
            renderer::SceneVertex vertex{};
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

    const gp::UInt8 whitePixel[4] = { 255u, 255u, 255u, 255u };
    const gp::UInt8 flatNormalPixel[4] = { 128u, 128u, 255u, 255u };
    outScene.textures.pushBack(createTextureRGBA8("DemoWhiteTexture", 1u, 1u, whitePixel));
    outScene.textures.pushBack(createTextureRGBA8("DemoFlatNormalTexture", 1u, 1u, flatNormalPixel));

    // One cube mesh per material: a glossy coral dielectric and a rough grey floor slab.
    RenderMaterial cubeMaterial{};
    cubeMaterial.baseColorFactor[0] = 0.90f;
    cubeMaterial.baseColorFactor[1] = 0.32f;
    cubeMaterial.baseColorFactor[2] = 0.25f;
    cubeMaterial.metallicFactor = 0.0f;
    cubeMaterial.roughnessFactor = 0.35f;
    RenderMaterial floorMaterial{};
    floorMaterial.baseColorFactor[0] = 0.55f;
    floorMaterial.baseColorFactor[1] = 0.56f;
    floorMaterial.baseColorFactor[2] = 0.60f;
    floorMaterial.metallicFactor = 0.0f;
    floorMaterial.roughnessFactor = 0.85f;
    outScene.materials.pushBack(cubeMaterial);
    outScene.materials.pushBack(floorMaterial);

    // Both meshes draw the same cube geometry with a different material.
    SceneGeometryStaging geometry{};
    RenderMesh cubeMesh{};
    cubeMesh.vertexCount = static_cast<gp::UInt32>(vertices.size());
    cubeMesh.indexCount = static_cast<gp::UInt32>(indices.size());
    cubeMesh.localBoundsCenter[0] = 0.0f;
    cubeMesh.localBoundsCenter[1] = 0.0f;
    cubeMesh.localBoundsCenter[2] = 0.0f;
    cubeMesh.localBoundsRadius = 0.8660254f;
    appendMeshGeometry(vertices, indices, cubeMesh, geometry);
    if (!uploadSceneGeometry(geometry, outScene))
    {
        outScene.reset();
        return false;
    }
    for (gp::UInt32 material = 0u; material < 2u; ++material)
    {
        RenderMesh mesh = cubeMesh;
        mesh.materialIndex = material;
        outScene.meshes.pushBack(std::move(mesh));
    }

    // Instance 0 is the spinning cube (its transform is animated by the host), instance 1 the floor slab.
    outScene.instanceMeshIndices.pushBack(0u);
    outScene.worldTransforms.pushBack(gp::math::Matrix4x4F::identity());
    outScene.instanceMeshIndices.pushBack(1u);
    outScene.worldTransforms.pushBack(
        gp::math::Matrix4x4F::translation(0.0f, -1.05f, 0.0f) * gp::math::Matrix4x4F::scale(3.8f, 0.08f, 3.8f)
    );
    return true;
}

}   // namespace gp::editor
