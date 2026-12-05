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
#include <utility>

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

RenderAssetBridge::RenderAssetBridge(
    renderer::GpuResourceManager* const resources, gp::thread::JobSystem* const jobSystem
) noexcept
    : m_resources(resources)
    , m_jobSystem(jobSystem)
{
    if (m_resources != nullptr)
    {
        renderer::GpuUploaderDesc uploaderDesc{};
        uploaderDesc.resources = m_resources;
        m_uploader = gp::makeUnique<renderer::GpuUploader>(uploaderDesc);
    }
}

RenderAssetBridge::~RenderAssetBridge() noexcept
{
    releaseAll();
}

bool RenderAssetBridge::loadManifest(const gp::StringView uri) noexcept
{
    m_streamer.shutdown();
    m_ioThread.shutdown();

    gp::Vector<UInt8> bytes{};
    if (!vfs::VirtualFileSystem::isFile(uri) || !vfs::VirtualFileSystem::readAllBytes(uri, bytes).hasValue() ||
        !m_manifest.load(std::move(bytes)))
    {
        GP_LOG_ERROR(LogRenderAssetBridge, "Asset manifest '{}' is missing or invalid.", uri);
        return false;
    }

    if (m_resources != nullptr)
    {
        asset::AssetIOThreadDesc ioDesc{};
        ioDesc.jobSystem = m_jobSystem;
        if (!m_ioThread.initialize(ioDesc))
        {
            GP_LOG_ERROR(LogRenderAssetBridge, "Failed to start AssetIOThread.");
            return false;
        }

        asset::AssetStreamerDesc streamerDesc{};
        streamerDesc.ioThread = &m_ioThread;
        streamerDesc.manifest = &m_manifest;
        if (!m_streamer.initialize(streamerDesc))
        {
            GP_LOG_ERROR(LogRenderAssetBridge, "Failed to initialize AssetStreamer.");
            m_ioThread.shutdown();
            return false;
        }

        asset::AssetTypeHandler meshHandler{};
        meshHandler.type = asset::AssetType::Mesh;
        meshHandler.onLoad = &RenderAssetBridge::onMeshLoaded;
        meshHandler.userData = this;
        static_cast<void>(m_streamer.registerHandler(meshHandler));

        asset::AssetTypeHandler textureHandler{};
        textureHandler.type = asset::AssetType::Texture;
        textureHandler.onLoad = &RenderAssetBridge::onTextureLoaded;
        textureHandler.userData = this;
        static_cast<void>(m_streamer.registerHandler(textureHandler));

        asset::AssetTypeHandler materialHandler{};
        materialHandler.type = asset::AssetType::Material;
        materialHandler.onLoad = &RenderAssetBridge::onMaterialLoaded;
        materialHandler.userData = this;
        static_cast<void>(m_streamer.registerHandler(materialHandler));
    }

    refreshStats(0u);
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

void RenderAssetBridge::update() noexcept
{
    if (m_streamer.isInitialized())
    {
        static_cast<void>(m_streamer.pump());
    }

    UInt64 bytesUploaded = 0u;
    if (m_uploader != nullptr)
    {
        bytesUploaded = m_uploader->flushFrame();
        static_cast<void>(m_uploader->advanceFrame());
    }

    refreshStats(bytesUploaded);
}

renderer::MeshHandle RenderAssetBridge::getMesh(const asset::AssetId id) noexcept
{
    if (id == asset::kInvalidAssetId || m_resources == nullptr)
    {
        return renderer::MeshHandle::invalid();
    }
    if (const renderer::MeshHandle* const known = m_meshes.findPtr(id))
    {
        return *known;
    }

    const renderer::MeshHandle handle = m_resources->createPlaceholderMesh();
    m_meshes.insert(id, handle);
    if (m_streamer.isInitialized())
    {
        static_cast<void>(m_streamer.request(id, asset::StreamPriority::Normal));
    }
    return handle;
}

renderer::TextureHandle RenderAssetBridge::getTexture(const asset::AssetId id) noexcept
{
    if (id == asset::kInvalidAssetId || m_resources == nullptr)
    {
        return renderer::TextureHandle::invalid();
    }
    if (const renderer::TextureHandle* const known = m_textures.findPtr(id))
    {
        return *known;
    }

    const renderer::TextureHandle handle = m_resources->createPlaceholderTexture();
    m_textures.insert(id, handle);
    if (m_streamer.isInitialized())
    {
        static_cast<void>(m_streamer.request(id, asset::StreamPriority::Normal));
    }
    return handle;
}

renderer::MaterialHandle RenderAssetBridge::getMaterial(const asset::AssetId id) noexcept
{
    if (id == asset::kInvalidAssetId || m_resources == nullptr)
    {
        return renderer::MaterialHandle::invalid();
    }
    if (const renderer::MaterialHandle* const known = m_materials.findPtr(id))
    {
        return *known;
    }

    const renderer::MaterialHandle handle = m_resources->createPlaceholderMaterial();
    m_materials.insert(id, handle);
    if (m_streamer.isInitialized())
    {
        static_cast<void>(m_streamer.request(id, asset::StreamPriority::Normal));
    }
    return handle;
}

const RenderAssetStreamingStats& RenderAssetBridge::getStreamingStats() const noexcept
{
    return m_stats;
}

void RenderAssetBridge::releaseAll() noexcept
{
    m_streamer.shutdown();
    m_ioThread.shutdown();
    m_pendingMeshUploads.clear();

    if (m_resources != nullptr)
    {
        for (const auto& [id, handle]: m_materials)
        {
            m_resources->release(handle);
        }
        for (const auto& [id, handle]: m_textures)
        {
            m_resources->release(handle);
        }
        for (const auto& [id, handle]: m_meshes)
        {
            m_resources->release(handle);
        }
    }

    m_materials.clear();
    m_textures.clear();
    m_meshes.clear();
    m_stats = RenderAssetStreamingStats{};
}

bool RenderAssetBridge::onMeshLoaded(
    const asset::AssetId id, const asset::AssetBlobView& view, UInt64& outEstimatedBytes, void* const userData
) noexcept
{
    RenderAssetBridge* const self = static_cast<RenderAssetBridge*>(userData);
    if (self == nullptr || self->m_resources == nullptr || self->m_uploader == nullptr)
    {
        return false;
    }

    renderer::MeshHandle handle = renderer::MeshHandle::invalid();
    if (const renderer::MeshHandle* const existing = self->m_meshes.findPtr(id))
    {
        handle = *existing;
    }
    else
    {
        handle = self->m_resources->createPlaceholderMesh();
        self->m_meshes.insert(id, handle);
    }

    gp::Vector<UInt32> wideIndices{};
    renderer::MeshUploadDesc desc{};
    desc.debugName = "CookedMesh";
    if (!readMeshUploadDesc(view, wideIndices, desc))
    {
        GP_LOG_ERROR(LogRenderAssetBridge, "Mesh {:016x} failed to parse.", id);
        return false;
    }

    const renderer::UploadTicket ticket =
        self->m_resources->populateMesh(handle, desc, *self->m_uploader, &RenderAssetBridge::onMeshUploadRetired, self);
    if (ticket == renderer::kInvalidUploadTicket)
    {
        GP_LOG_ERROR(LogRenderAssetBridge, "Mesh {:016x} failed to enqueue GPU upload.", id);
        return false;
    }

    self->m_pendingMeshUploads.insert(ticket, handle);
    outEstimatedBytes = view.getHeader().totalSize;
    return true;
}

bool RenderAssetBridge::onTextureLoaded(
    const asset::AssetId id, const asset::AssetBlobView& view, UInt64& outEstimatedBytes, void* const userData
) noexcept
{
    RenderAssetBridge* const self = static_cast<RenderAssetBridge*>(userData);
    if (self == nullptr || self->m_resources == nullptr || self->m_uploader == nullptr)
    {
        return false;
    }

    renderer::TextureHandle handle = renderer::TextureHandle::invalid();
    if (const renderer::TextureHandle* const existing = self->m_textures.findPtr(id))
    {
        handle = *existing;
    }
    else
    {
        handle = self->m_resources->createPlaceholderTexture();
        self->m_textures.insert(id, handle);
    }

    gp::Vector<gp::ConstVectorView<UInt8>> mips{};
    renderer::TextureUploadDesc desc{};
    desc.debugName = "CookedTexture";
    if (!readTextureUploadDesc(view, mips, desc))
    {
        GP_LOG_ERROR(LogRenderAssetBridge, "Texture {:016x} failed to parse.", id);
        return false;
    }

    const renderer::UploadTicket ticket = self->m_resources->populateTexture(handle, desc, *self->m_uploader);
    if (ticket == renderer::kInvalidUploadTicket)
    {
        GP_LOG_ERROR(LogRenderAssetBridge, "Texture {:016x} failed to enqueue GPU upload.", id);
        return false;
    }

    outEstimatedBytes = view.getHeader().totalSize;
    return true;
}

bool RenderAssetBridge::onMaterialLoaded(
    const asset::AssetId id, const asset::AssetBlobView& view, UInt64& outEstimatedBytes, void* const userData
) noexcept
{
    RenderAssetBridge* const self = static_cast<RenderAssetBridge*>(userData);
    if (self == nullptr || self->m_resources == nullptr)
    {
        return false;
    }

    renderer::MaterialHandle handle = renderer::MaterialHandle::invalid();
    if (const renderer::MaterialHandle* const existing = self->m_materials.findPtr(id))
    {
        handle = *existing;
    }
    else
    {
        handle = self->m_resources->createPlaceholderMaterial();
        self->m_materials.insert(id, handle);
    }

    asset::MaterialBlobData data{};
    if (!asset::readMaterialChunk(view.getRawChunkBytes(asset::ChunkType::Material), data))
    {
        GP_LOG_ERROR(LogRenderAssetBridge, "Material {:016x} failed to parse.", id);
        return false;
    }

    renderer::MaterialDesc desc{};
    desc.baseColorTexture = self->getTexture(data.textures[static_cast<UInt32>(asset::MaterialTextureSlot::BaseColor)]);
    const renderer::TextureHandle orm =
        self->getTexture(data.textures[static_cast<UInt32>(asset::MaterialTextureSlot::OcclusionRoughnessMetallic)]);
    desc.metallicRoughnessTexture = orm;
    desc.occlusionTexture = orm;
    desc.normalTexture = self->getTexture(data.textures[static_cast<UInt32>(asset::MaterialTextureSlot::Normal)]);
    desc.emissiveTexture = self->getTexture(data.textures[static_cast<UInt32>(asset::MaterialTextureSlot::Emissive)]);
    for (UInt32 i = 0u; i < 4u; ++i)
    {
        desc.baseColorFactor[i] = data.baseColorFactor[i];
    }
    for (UInt32 i = 0u; i < 3u; ++i)
    {
        desc.emissiveFactor[i] = data.emissiveFactor[i];
    }
    desc.metallicFactor = data.metallicFactor;
    desc.roughnessFactor = data.roughnessFactor;
    desc.normalScale = data.normalScale;
    desc.occlusionStrength = data.occlusionStrength;
    desc.alphaCutoff = (data.alphaMode == asset::MaterialAlphaMode::Mask) ? data.alphaCutoff : 0.0f;
    desc.isDoubleSided = (data.isDoubleSided != 0u);

    outEstimatedBytes = sizeof(asset::MaterialBlobData);
    return self->m_resources->updateMaterial(handle, desc);
}

void RenderAssetBridge::onMeshUploadRetired(const renderer::UploadTicket ticket, void* const userData) noexcept
{
    RenderAssetBridge* const self = static_cast<RenderAssetBridge*>(userData);
    if (self == nullptr || self->m_resources == nullptr)
    {
        return;
    }

    const renderer::MeshHandle* const handlePtr = self->m_pendingMeshUploads.findPtr(ticket);
    if (handlePtr != nullptr)
    {
        self->m_resources->setMeshReady(*handlePtr, true);
        static_cast<void>(self->m_pendingMeshUploads.remove(ticket));
    }
}

void RenderAssetBridge::refreshStats(const UInt64 lastFrameUploadBytes) noexcept
{
    const asset::AssetStreamerStats streamerStats = m_streamer.getStats();
    m_stats.unloadedCount = streamerStats.unloadedCount;
    m_stats.loadingCount = streamerStats.loadingCount;
    m_stats.loadedCount = streamerStats.loadedCount;
    m_stats.failedCount = streamerStats.failedCount;
    m_stats.residentBytes = streamerStats.residentBytes;
    m_stats.lastFrameUploadBytes = lastFrameUploadBytes;
    if (lastFrameUploadBytes > m_stats.peakFrameUploadBytes)
    {
        m_stats.peakFrameUploadBytes = lastFrameUploadBytes;
    }
    if (m_uploader != nullptr)
    {
        m_stats.uploadBudgetBytes = m_uploader->getEffectiveBudgetBytes();
        m_stats.pendingUploadCount = m_uploader->getPendingUploadCount();
        m_stats.inFlightUploadCount = m_uploader->getInFlightUploadCount();
    }
}

}   // namespace gp::engine
