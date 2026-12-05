// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "assets/RenderAssetBridge.hpp"
#include "format/MaterialBlob.hpp"
#include "geometry/MeshLayout.hpp"
#include "logging/LogMacros.hpp"
#include "resources/GpuResourceManager.hpp"
#include "resources/MaterialDesc.hpp"
#include "resources/MeshUploadDesc.hpp"
#include "resources/TextureUploadDesc.hpp"
#include "texture/TextureLayout.hpp"
#include "vfs/VirtualFileSystem.hpp"
#include <cstring>

namespace gp::engine
{

namespace
{

GP_DEFINE_LOG_CATEGORY_INLINE(LogRenderAssetBridge, gp::log::LogLevel::Info, gp::log::LogLevel::Trace);

/// @brief Views `count` elements of type `T` at `byteOffset` inside a chunk.
/// @param[in] bytes Chunk bytes.
/// @param[in] byteOffset Offset of the first element.
/// @param[in] count Element count.
/// @param[out] outElements Receives the view.
/// @return False if the elements do not fit.
template <typename T>
[[nodiscard]] bool viewElements(
    const gp::ConstVectorView<UInt8> bytes,
    const USize byteOffset,
    const USize count,
    gp::ConstVectorView<T>& outElements
) noexcept
{
    if (byteOffset > bytes.size() || count > (bytes.size() - byteOffset) / sizeof(T))
    {
        return false;
    }
    outElements = gp::ConstVectorView<T>(reinterpret_cast<const T*>(bytes.data() + byteOffset), count);
    return true;
}

/// @brief Points a mesh upload description at the chunks of a cooked mesh blob.
/// @param[in] blob Validated mesh blob.
/// @param[out] outWideIndices Storage for 16-bit indices widened to 32 bits; `outDesc.indices` may point at it.
/// @param[out] outDesc Receives views into the blob.
/// @return False if the layout chunk is missing or truncated.
[[nodiscard]] bool readMeshUploadDesc(
    const asset::AssetBlobView& blob, gp::Vector<UInt32>& outWideIndices, renderer::MeshUploadDesc& outDesc
) noexcept
{
    const gp::ConstVectorView<UInt8> layout = blob.getRawChunkBytes(asset::ChunkType::MeshLayout);
    if (layout.size() < sizeof(rendercore::MeshLayoutHeader))
    {
        return false;
    }
    std::memcpy(&outDesc.layout, layout.data(), sizeof(rendercore::MeshLayoutHeader));
    const USize lodsOffset = sizeof(rendercore::MeshLayoutHeader);
    const USize sectionsOffset = lodsOffset + outDesc.layout.lodCount * sizeof(rendercore::MeshLod);
    if (!viewElements(layout, lodsOffset, outDesc.layout.lodCount, outDesc.lods) ||
        !viewElements(layout, sectionsOffset, outDesc.layout.sectionCount, outDesc.sections))
    {
        return false;
    }

    for (UInt32 stream = 0u; stream < rendercore::kVertexStreamCount; ++stream)
    {
        outDesc.vertexStreams[stream] = blob.getRawChunkBytes(asset::makeVertexStreamChunk(stream));
    }
    outDesc.indices = blob.getRawChunkBytes(asset::ChunkType::IndexBuffer);
    // shortcut: the GPU scene draws from the 32-bit index buffer only, so 16-bit indices are widened here; upload
    //           them as-is once the instance culling pass emits a 16-bit draw batch.
    if (outDesc.layout.indexFormat == rendercore::IndexFormat::UInt16)
    {
        gp::ConstVectorView<UInt16> narrow{};
        if (!viewElements(outDesc.indices, 0u, outDesc.indices.size() / sizeof(UInt16), narrow))
        {
            return false;
        }
        outWideIndices.resize(narrow.size());
        for (USize i = 0u; i < narrow.size(); ++i)
        {
            outWideIndices[i] = narrow[i];
        }
        outDesc.layout.indexFormat = rendercore::IndexFormat::UInt32;
        outDesc.indices = gp::ConstVectorView<UInt8>(
            reinterpret_cast<const UInt8*>(outWideIndices.data()), outWideIndices.size() * sizeof(UInt32)
        );
    }
    outDesc.meshletTriangles = blob.getRawChunkBytes(asset::ChunkType::MeshletTriangles);
    // The renderer checks every view's size against the layout counts.
    const gp::ConstVectorView<UInt8> meshlets = blob.getRawChunkBytes(asset::ChunkType::Meshlets);
    const gp::ConstVectorView<UInt8> bounds = blob.getRawChunkBytes(asset::ChunkType::MeshletBounds);
    const gp::ConstVectorView<UInt8> vertices = blob.getRawChunkBytes(asset::ChunkType::MeshletVertices);
    return viewElements(meshlets, 0u, meshlets.size() / sizeof(rendercore::Meshlet), outDesc.meshlets) &&
           viewElements(bounds, 0u, bounds.size() / sizeof(rendercore::MeshletBounds), outDesc.meshletBounds) &&
           viewElements(vertices, 0u, vertices.size() / sizeof(UInt32), outDesc.meshletVertices);
}

/// @brief Points a texture upload description at the mips of a cooked texture blob.
/// @param[in] blob Validated texture blob.
/// @param[out] outMips Receives one view per mip; `outDesc.mips` points at it.
/// @param[out] outDesc Receives the layout and mips.
/// @return False if the layout chunk is missing or a mip is out of its chunk.
[[nodiscard]] bool readTextureUploadDesc(
    const asset::AssetBlobView& blob,
    gp::Vector<gp::ConstVectorView<UInt8>>& outMips,
    renderer::TextureUploadDesc& outDesc
) noexcept
{
    const gp::ConstVectorView<UInt8> layout = blob.getRawChunkBytes(asset::ChunkType::TextureLayout);
    if (layout.size() < sizeof(rendercore::TextureLayoutHeader))
    {
        return false;
    }
    std::memcpy(&outDesc.layout, layout.data(), sizeof(rendercore::TextureLayoutHeader));
    gp::ConstVectorView<rendercore::MipEntry> entries{};
    if (!viewElements(layout, sizeof(rendercore::TextureLayoutHeader), outDesc.layout.mipCount, entries))
    {
        return false;
    }

    const gp::ConstVectorView<UInt8> tail = blob.getRawChunkBytes(asset::ChunkType::MipTail);
    outMips.resize(outDesc.layout.mipCount);
    for (UInt32 mip = 0u; mip < outDesc.layout.mipCount; ++mip)
    {
        if (mip < outDesc.layout.firstTailMip)
        {
            outMips[mip] = blob.getRawChunkBytes(asset::makeMipLevelChunk(mip));
            continue;
        }
        if (!viewElements(tail, entries[mip].byteOffset, entries[mip].byteSize, outMips[mip]))
        {
            return false;
        }
    }
    outDesc.mips = gp::ConstVectorView<gp::ConstVectorView<UInt8>>(outMips.data(), outMips.size());
    return true;
}

}   // namespace

RenderAssetBridge::RenderAssetBridge(renderer::GpuResourceManager* const resources) noexcept
    : m_resources(resources)
{}

RenderAssetBridge::~RenderAssetBridge() noexcept
{
    releaseAll();
}

bool RenderAssetBridge::loadManifest(const gp::StringView uri) noexcept
{
    gp::Vector<UInt8> bytes{};
    if (!vfs::VirtualFileSystem::isFile(uri) || !vfs::VirtualFileSystem::readAllBytes(uri, bytes).hasValue() ||
        !m_manifest.load(std::move(bytes)))
    {
        GP_LOG_ERROR(LogRenderAssetBridge, "Asset manifest '{}' is missing or invalid.", uri);
        return false;
    }
    return true;
}

bool RenderAssetBridge::loadBlocking(
    const asset::AssetId id, const asset::AssetType type, gp::Vector<UInt8>& outBytes, asset::AssetBlobView& outView
) const noexcept
{
    const asset::AssetManifestEntry* const entry = m_manifest.find(id);
    if (entry == nullptr || entry->type != type)
    {
        GP_LOG_ERROR(LogRenderAssetBridge, "Asset {:016x} is not in the manifest.", id);
        return false;
    }
    const gp::StringView uri = m_manifest.getPath(*entry);
    if (!vfs::VirtualFileSystem::readAllBytes(uri, outBytes).hasValue())
    {
        GP_LOG_ERROR(LogRenderAssetBridge, "Cooked asset '{}' cannot be read.", uri);
        return false;
    }
    const asset::AssetBlobError error =
        asset::validateAssetBlob(gp::ConstVectorView<UInt8>(outBytes.data(), outBytes.size()), type, outView);
    if (error != asset::AssetBlobError::None || outView.getHeader().assetId != id)
    {
        GP_LOG_ERROR(LogRenderAssetBridge, "Cooked asset '{}' is invalid ({}).", uri, asset::toString(error));
        return false;
    }
    return true;
}

renderer::MeshHandle RenderAssetBridge::getMesh(const asset::AssetId id) noexcept
{
    if (const renderer::MeshHandle* const known = m_meshes.findPtr(id))
    {
        return *known;
    }
    renderer::MeshHandle handle = renderer::MeshHandle::invalid();
    gp::Vector<UInt8> bytes{};
    asset::AssetBlobView blob{};
    gp::Vector<UInt32> wideIndices{};
    renderer::MeshUploadDesc desc{};
    desc.debugName = "CookedMesh";
    if (m_resources != nullptr && loadBlocking(id, asset::AssetType::Mesh, bytes, blob))
    {
        handle = readMeshUploadDesc(blob, wideIndices, desc) ? m_resources->createMesh(desc) : handle;
        if (!handle.isValid())
        {
            GP_LOG_ERROR(LogRenderAssetBridge, "Mesh {:016x} could not be uploaded.", id);
        }
    }
    m_meshes.insert(id, handle);
    return handle;
}

renderer::TextureHandle RenderAssetBridge::getTexture(const asset::AssetId id) noexcept
{
    if (id == asset::kInvalidAssetId)
    {
        return renderer::TextureHandle::invalid();
    }
    if (const renderer::TextureHandle* const known = m_textures.findPtr(id))
    {
        return *known;
    }
    renderer::TextureHandle handle = renderer::TextureHandle::invalid();
    gp::Vector<UInt8> bytes{};
    asset::AssetBlobView blob{};
    gp::Vector<gp::ConstVectorView<UInt8>> mips{};
    renderer::TextureUploadDesc desc{};
    desc.debugName = "CookedTexture";
    if (m_resources != nullptr && loadBlocking(id, asset::AssetType::Texture, bytes, blob))
    {
        handle = readTextureUploadDesc(blob, mips, desc) ? m_resources->createTexture(desc) : handle;
        if (!handle.isValid())
        {
            GP_LOG_ERROR(LogRenderAssetBridge, "Texture {:016x} could not be uploaded.", id);
        }
    }
    m_textures.insert(id, handle);
    return handle;
}

renderer::MaterialHandle RenderAssetBridge::getMaterial(const asset::AssetId id) noexcept
{
    if (id == asset::kInvalidAssetId)
    {
        return renderer::MaterialHandle::invalid();
    }
    if (const renderer::MaterialHandle* const known = m_materials.findPtr(id))
    {
        return *known;
    }
    renderer::MaterialHandle handle = renderer::MaterialHandle::invalid();
    gp::Vector<UInt8> bytes{};
    asset::AssetBlobView blob{};
    asset::MaterialBlobData data{};
    if (m_resources != nullptr && loadBlocking(id, asset::AssetType::Material, bytes, blob) &&
        asset::readMaterialChunk(blob.getRawChunkBytes(asset::ChunkType::Material), data))
    {
        const auto texture = [this, &data](const asset::MaterialTextureSlot slot) -> renderer::TextureHandle
        {
            return getTexture(data.textures[static_cast<UInt32>(slot)]);
        };
        renderer::MaterialDesc desc{};
        desc.baseColorTexture = texture(asset::MaterialTextureSlot::BaseColor);
        // One packed ORM texture feeds both slots: the shader reads occlusion from R, roughness G, metallic B.
        desc.metallicRoughnessTexture = texture(asset::MaterialTextureSlot::OcclusionRoughnessMetallic);
        desc.occlusionTexture = desc.metallicRoughnessTexture;
        desc.normalTexture = texture(asset::MaterialTextureSlot::Normal);
        desc.emissiveTexture = texture(asset::MaterialTextureSlot::Emissive);
        std::memcpy(desc.baseColorFactor, data.baseColorFactor, sizeof(desc.baseColorFactor));
        std::memcpy(desc.emissiveFactor, data.emissiveFactor, sizeof(desc.emissiveFactor));
        desc.metallicFactor = data.metallicFactor;
        desc.roughnessFactor = data.roughnessFactor;
        desc.normalScale = data.normalScale;
        desc.occlusionStrength = data.occlusionStrength;
        // shortcut: blended materials draw opaque, as the deferred path has no translucency pass yet.
        desc.alphaCutoff = data.alphaMode == asset::MaterialAlphaMode::Mask ? data.alphaCutoff : 0.0f;
        desc.isDoubleSided = data.isDoubleSided != 0u;
        handle = m_resources->createMaterial(desc);
    }
    m_materials.insert(id, handle);
    return handle;
}

void RenderAssetBridge::releaseAll() noexcept
{
    if (m_resources != nullptr)
    {
        for (auto it = m_materials.begin(); it != m_materials.end(); ++it)
        {
            m_resources->release(it->second);
        }
        for (auto it = m_textures.begin(); it != m_textures.end(); ++it)
        {
            m_resources->release(it->second);
        }
        for (auto it = m_meshes.begin(); it != m_meshes.end(); ++it)
        {
            m_resources->release(it->second);
        }
    }
    m_materials.clear();
    m_textures.clear();
    m_meshes.clear();
}

}   // namespace gp::engine
