// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "assets/RenderAssetBridge.hpp"
#include "format/MaterialBlob.hpp"
#include "geometry/ClusterDag.hpp"
#include "geometry/ClusterPageDependencies.hpp"
#include "geometry/ClusterPageValidation.hpp"
#include "geometry/MeshLayout.hpp"
#include "logging/LogMacros.hpp"
#include "memory/Memory.hpp"
#include "resources/GpuResourceManager.hpp"
#include "resources/MaterialDesc.hpp"
#include "resources/MeshUploadDesc.hpp"
#include "resources/MeshUploadValidation.hpp"
#include "resources/TextureUploadDesc.hpp"
#include "texture/TextureLayout.hpp"
#include "vfs/VirtualFileSystem.hpp"
#include "virtualgeometry/streaming/GeometryPagePool.hpp"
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

/// @brief Parses an optional `ChunkType::ClusterDag` chunk into zero-copy views on `outDesc`.
/// @param[in] dagBytes Raw bytes of `ChunkType::ClusterDag` (may be empty if the blob predates DAG cooking).
/// @param[out] outDesc Receives the Cluster DAG header and array views.
/// @return False if the chunk is present but truncated or malformed.
[[nodiscard]] bool
    readClusterDagChunk(const gp::ConstVectorView<UInt8> dagBytes, renderer::MeshUploadDesc& outDesc) noexcept
{
    if (dagBytes.isEmpty())
    {
        return true;
    }

    if (dagBytes.size() < sizeof(rendercore::ClusterDagHeader))
    {
        return false;
    }

    struct ClusterDagPoolCounts
    {
        UInt32 clusterVertexCount{ 0u };
        UInt32 clusterTriangleByteCount{ 0u };
    };

    USize cursor = 0u;
    gp::memory::copyMemory(&outDesc.dagHeader, dagBytes.data(), sizeof(rendercore::ClusterDagHeader));
    cursor += sizeof(rendercore::ClusterDagHeader);

    const USize nodeBytes = static_cast<USize>(outDesc.dagHeader.nodeCount) * sizeof(rendercore::ClusterHierarchyNode);
    const USize groupBytes = static_cast<USize>(outDesc.dagHeader.groupCount) * sizeof(rendercore::ClusterGroup);
    const USize clusterBytes = static_cast<USize>(outDesc.dagHeader.clusterCount) * sizeof(rendercore::Meshlet);
    const USize boundsBytes = static_cast<USize>(outDesc.dagHeader.clusterCount) * sizeof(rendercore::MeshletBounds);
    const USize sourceGroupBytes = static_cast<USize>(outDesc.dagHeader.clusterCount) * sizeof(UInt32);

    if (!viewElements(dagBytes, cursor, outDesc.dagHeader.nodeCount, outDesc.dagNodes))
    {
        return false;
    }
    cursor += nodeBytes;

    if (!viewElements(dagBytes, cursor, outDesc.dagHeader.groupCount, outDesc.dagGroups))
    {
        return false;
    }
    cursor += groupBytes;

    if (!viewElements(dagBytes, cursor, outDesc.dagHeader.clusterCount, outDesc.dagClusters))
    {
        return false;
    }
    cursor += clusterBytes;

    if (!viewElements(dagBytes, cursor, outDesc.dagHeader.clusterCount, outDesc.dagClusterBounds))
    {
        return false;
    }
    cursor += boundsBytes;

    if (!viewElements(dagBytes, cursor, outDesc.dagHeader.clusterCount, outDesc.dagClusterSourceGroups))
    {
        return false;
    }
    cursor += sourceGroupBytes;

    if (cursor > dagBytes.size() || sizeof(ClusterDagPoolCounts) > dagBytes.size() - cursor)
    {
        return false;
    }
    ClusterDagPoolCounts poolCounts{};
    gp::memory::copyMemory(&poolCounts, dagBytes.data() + cursor, sizeof(ClusterDagPoolCounts));
    cursor += sizeof(ClusterDagPoolCounts);

    const USize vertexBytes = static_cast<USize>(poolCounts.clusterVertexCount) * sizeof(UInt32);
    const USize triangleBytes = static_cast<USize>(poolCounts.clusterTriangleByteCount);
    if (!viewElements(dagBytes, cursor, poolCounts.clusterVertexCount, outDesc.dagClusterVertices))
    {
        return false;
    }
    cursor += vertexBytes;

    if (!viewElements(dagBytes, cursor, poolCounts.clusterTriangleByteCount, outDesc.dagClusterTriangles))
    {
        return false;
    }
    cursor += triangleBytes;

    return cursor == dagBytes.size();
}

/// @brief Zero-copy view of a parsed `ChunkType::ClusterPages` chunk (header, directory, fixups, and Root Page 0).
struct ParsedClusterPagesView
{
    rendercore::ClusterPagesChunkHeader header{};
    gp::ConstVectorView<rendercore::ClusterPageDirectoryEntry> directory{};
    gp::ConstVectorView<rendercore::ClusterPageFixupEntry> fixups{};
    gp::ConstVectorView<rendercore::ClusterPageDependencyRange> dependencyRanges{};
    gp::ConstVectorView<UInt32> dependencyPages{};
    gp::ConstVectorView<UInt8> rootPageBytes{};
};

/// @brief Parses a `ChunkType::ClusterPages` chunk into zero-copy views for root-page pinning and streaming.
/// @details Trust boundary: besides the table views, checks every directory range and fixup
///          (`rendercore::isValidClusterPageTables`) and every page payload (`rendercore::isValidClusterPage`), so a
///          later ranged fetch never leaves the chunk and no installed page holds a cluster offset outside itself.
/// @param[in] pageChunkBytes Raw (decompressed) bytes of `ChunkType::ClusterPages`.
/// @param[out] outView Receives the header, directory, fixups, dependency tables, and Root Page 0 bytes.
/// @return True if parsed and valid, false if empty, malformed, or cooked before the dependency tables.
[[nodiscard]] bool
    parseClusterPagesChunk(const gp::ConstVectorView<UInt8> pageChunkBytes, ParsedClusterPagesView& outView) noexcept
{
    outView = ParsedClusterPagesView{};
    if (pageChunkBytes.size() < sizeof(rendercore::ClusterPagesChunkHeader))
    {
        return false;
    }
    gp::memory::copyMemory(&outView.header, pageChunkBytes.data(), sizeof(outView.header));
    if (outView.header.pageCount == 0u || outView.header.rootPageCount == 0u ||
        outView.header.rootPageCount > outView.header.pageCount || outView.header.clusterCount == 0u ||
        outView.header.maxPageBytes > rendercore::kClusterPageMaxBytes ||
        outView.header.directoryByteOffset < sizeof(rendercore::ClusterPagesChunkHeader))
    {
        // A directory inside the header means a chunk cooked before the dependency tables: re-cook the asset.
        return false;
    }
    if (!viewElements(
            pageChunkBytes, outView.header.directoryByteOffset, outView.header.pageCount, outView.directory
        ) ||
        !viewElements(pageChunkBytes, outView.header.fixupByteOffset, outView.header.clusterCount, outView.fixups) ||
        !viewElements(
            pageChunkBytes, outView.header.dependencyRangeByteOffset, outView.header.pageCount, outView.dependencyRanges
        ) ||
        !viewElements(
            pageChunkBytes,
            outView.header.dependencyPageByteOffset,
            outView.header.dependencyPageCount,
            outView.dependencyPages
        ))
    {
        return false;
    }
    if (!rendercore::isValidClusterPageTables(outView.header, outView.directory, outView.fixups, pageChunkBytes.size()))
    {
        return false;
    }
    // The table check put every page range inside the chunk, so each slice below is in bounds.
    for (UInt32 page = 0u; page < outView.header.pageCount; ++page)
    {
        const rendercore::ClusterPageDirectoryEntry& entry = outView.directory[page];
        const gp::ConstVectorView<UInt8> pageBytes =
            pageChunkBytes.slice(static_cast<USize>(outView.header.pagesByteOffset) + entry.byteOffset, entry.byteSize);
        if (!rendercore::isValidClusterPage(entry, pageBytes))
        {
            return false;
        }
        if (page == rendercore::kClusterPageRootIndex)
        {
            outView.rootPageBytes = pageBytes;
        }
    }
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
    gp::memory::copyMemory(&outDesc.layout, layout.data(), sizeof(rendercore::MeshLayoutHeader));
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
           viewElements(vertices, 0u, vertices.size() / sizeof(UInt32), outDesc.meshletVertices) &&
           readClusterDagChunk(blob.getRawChunkBytes(asset::ChunkType::ClusterDag), outDesc);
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
    gp::memory::copyMemory(&outDesc.layout, layout.data(), sizeof(rendercore::TextureLayoutHeader));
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

        if (m_resources->getPagePool().isValid() && m_uploader != nullptr)
        {
            renderer::PageStreamingManagerDesc streamDesc{};
            streamDesc.pagePool = &m_resources->getPagePool();
            streamDesc.uploader = m_uploader.get();
            streamDesc.fetchCallback = &RenderAssetBridge::onPageFetchRequested;
            streamDesc.fetchUserData = this;
            m_pageStreamer = gp::makeUnique<renderer::PageStreamingManager>(streamDesc);
            if (m_pageStreamer != nullptr && m_pageStreamer->isValid())
            {
                m_resources->setPageStreamingManager(m_pageStreamer.get());
            }
            else
            {
                m_pageStreamer.reset();
            }
        }
    }
}

RenderAssetBridge::~RenderAssetBridge() noexcept
{
    releaseAll();
    if (m_resources != nullptr)
    {
        m_resources->setPageStreamingManager(nullptr);
    }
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

    if (m_pageStreamer != nullptr && m_pageStreamer->isValid())
    {
        // Drain GPU feedback ring & decoded streaming pages into `m_uploader`; we flush/advance `m_uploader` below.
        m_pageStreamer->update(false, false);
    }

    UInt64 bytesUploaded = 0u;
    if (m_uploader != nullptr)
    {
        bytesUploaded = m_uploader->flushFrame();
        static_cast<void>(m_uploader->advanceFrame());
    }

    if (m_resources != nullptr && m_resources->getPagePool().isValid())
    {
        static_cast<void>(m_resources->getPagePool().syncResidencyTableToGpu());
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

renderer::PageStreamingManager* RenderAssetBridge::getPageStreamingManager() const noexcept
{
    return m_pageStreamer.get();
}

void RenderAssetBridge::releaseAll() noexcept
{
    m_streamer.shutdown();
    m_ioThread.shutdown();
    m_pendingMeshUploads.clear();

    if (m_pageStreamer != nullptr)
    {
        for (auto& [meshId, record]: m_pagedMeshes)
        {
            m_pageStreamer->unregisterMesh(record.pageRange);
        }
    }
    m_pagedMeshes.clear();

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

    // Trust boundary: a cooked file is untrusted, and the GPU indexes with these values unchecked. A rejected mesh
    // keeps its placeholder handle, which draws nothing.
    const renderer::MeshUploadError meshError = renderer::validateMeshUpload(desc);
    if (meshError != renderer::MeshUploadError::None)
    {
        GP_LOG_ERROR(LogRenderAssetBridge, "Mesh {:016x} rejected: {}.", id, renderer::toString(meshError));
        return false;
    }

    const asset::AssetBlobChunk* const pagesChunk = view.findChunk(asset::ChunkType::ClusterPages);
    const gp::ConstVectorView<UInt8> rawPagesBytes = view.getRawChunkBytes(asset::ChunkType::ClusterPages);
    const bool hasPages = pagesChunk != nullptr && !rawPagesBytes.isEmpty();
    ParsedClusterPagesView parsedPages{};
    if (hasPages && (!parseClusterPagesChunk(rawPagesBytes, parsedPages) ||
                     parsedPages.header.clusterCount != desc.dagHeader.clusterCount ||
                     parsedPages.header.groupCount != desc.dagHeader.groupCount))
    {
        GP_LOG_ERROR(
            LogRenderAssetBridge,
            "Mesh {:016x} rejected: corrupt cluster pages chunk (or cooked before mesh cooker v5; re-cook it).",
            id
        );
        return false;
    }

    // NG-303: If `ChunkType::ClusterPages` holds more than the root page, pin Root Page 0 immediately (zero startup
    // hitch) and register streaming pages 1..N-1 for on-demand async `AssetIOThread` ranged reads. A mesh whose root
    // page is its only page has nothing to stream: it draws from the resident `GeometryPool` copy and keeps its pool
    // slot free for the pages of meshes that do stream.
    UInt32 registeredPagedMeshId = 0u;
    if (hasPages && parsedPages.header.pageCount > 1u && self->m_pageStreamer != nullptr &&
        self->m_pageStreamer->isValid())
    {
        renderer::VirtualPageRange pageRange{};
        const UInt32 streamingMeshId = self->m_nextPagedMeshId++;
        renderer::PageDependencyDesc dependencies{};
        dependencies.ranges = parsedPages.dependencyRanges;
        dependencies.pages = parsedPages.dependencyPages;
        dependencies.fixups = parsedPages.fixups;
        if (self->m_pageStreamer->registerMesh(streamingMeshId, parsedPages.header.pageCount, pageRange, dependencies))
        {
            if (self->m_pageStreamer->installRootPage(pageRange.baseVirtualPageId, parsedPages.rootPageBytes))
            {
                PagedMeshRecord record{};
                record.assetId = id;
                if (const asset::AssetManifestEntry* const manifestEntry = self->m_manifest.find(id))
                {
                    const gp::StringView uri = self->m_manifest.getPath(*manifestEntry);
                    record.blobUri = gp::String(uri.data(), uri.size());
                }
                record.pageRange = pageRange;
                record.chunkFileOffset = pagesChunk->offset;
                record.chunkStoredSize = pagesChunk->storedSize;
                record.chunkRawSize = pagesChunk->rawSize;
                record.chunkCompression = pagesChunk->compression;
                record.pagesByteOffset = parsedPages.header.pagesByteOffset;
                record.directory.assign(parsedPages.directory.data(), parsedPages.directory.size());
                self->m_pagedMeshes.insert(streamingMeshId, std::move(record));
                registeredPagedMeshId = streamingMeshId;

                desc.dagClusterPageFixups = parsedPages.fixups;
                desc.dagBaseVirtualPageId = pageRange.baseVirtualPageId;
            }
            else
            {
                self->m_pageStreamer->unregisterMesh(pageRange);
            }
        }
        if (registeredPagedMeshId == 0u)
        {
            // The mesh still draws, from its resident copy, but at full cost and without streaming: say so.
            const renderer::PagePoolStats poolStats = self->m_resources->getPagePool().getStats();
            GP_LOG_WARNING(
                LogRenderAssetBridge,
                "Mesh {:016x} does not stream: no page pool room for its root page ({} / {} slots used, {} pinned).",
                id,
                poolStats.usedPhysicalPages,
                poolStats.maxPhysicalPages,
                poolStats.pinnedPhysicalPages
            );
        }
    }

    const renderer::UploadTicket ticket =
        self->m_resources->populateMesh(handle, desc, *self->m_uploader, &RenderAssetBridge::onMeshUploadRetired, self);
    if (ticket == renderer::kInvalidUploadTicket)
    {
        if (registeredPagedMeshId != 0u)
        {
            if (PagedMeshRecord* const rec = self->m_pagedMeshes.findPtr(registeredPagedMeshId))
            {
                self->m_pageStreamer->unregisterMesh(rec->pageRange);
                static_cast<void>(self->m_pagedMeshes.remove(registeredPagedMeshId));
            }
        }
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

void RenderAssetBridge::onPageFetchRequested(
    const UInt32 virtualPageId, const renderer::PageKey key, const UInt32 priority, void* const userData
) noexcept
{
    // Every early return must report `onFetchFailed`, or the page stays "in flight" and is never requested again.
    RenderAssetBridge* const self = static_cast<RenderAssetBridge*>(userData);
    if (self == nullptr || self->m_pageStreamer == nullptr)
    {
        return;
    }
    const PagedMeshRecord* const record = self->m_pagedMeshes.findPtr(key.meshId);
    if (!self->m_ioThread.isRunning() || record == nullptr || record->blobUri.isEmpty() ||
        key.localPageIndex >= record->directory.size())
    {
        self->m_pageStreamer->onFetchFailed(virtualPageId);
        return;
    }

    const rendercore::ClusterPageDirectoryEntry& dir = record->directory[key.localPageIndex];
    PageFetchContext* const ctx = new PageFetchContext{};
    ctx->bridge = self;
    ctx->virtualPageId = virtualPageId;

    asset::AssetIORequest req{};
    req.assetId = record->assetId;
    req.uri = record->blobUri;
    req.chunkType = asset::ChunkType::ClusterPages;
    req.priority = (priority >= 2000u) ? asset::StreamPriority::High : asset::StreamPriority::Normal;
    req.onComplete = &RenderAssetBridge::onPageReadComplete;
    req.userData = ctx;

    if (record->chunkCompression == asset::ChunkCompression::None)
    {
        // Direct zero-waste ranged disk read of the exact <= 128 KiB page payload.
        req.compression = asset::ChunkCompression::None;
        req.offset = record->chunkFileOffset + static_cast<UInt64>(record->pagesByteOffset) + dir.byteOffset;
        req.storedSize = dir.byteSize;
        req.rawSize = dir.byteSize;
        ctx->sliceFromChunk = false;
    }
    else
    {
        // Compressed chunk: let `AssetIOThread` decompress on a `JobSystem` worker, then slice out the target page.
        req.compression = record->chunkCompression;
        req.offset = record->chunkFileOffset;
        req.storedSize = record->chunkStoredSize;
        req.rawSize = record->chunkRawSize;
        ctx->sliceOffset = record->pagesByteOffset + dir.byteOffset;
        ctx->sliceSize = dir.byteSize;
        ctx->sliceFromChunk = true;
    }

    if (self->m_ioThread.submit(std::move(req)) == asset::kInvalidAssetIORequestHandle)
    {
        delete ctx;
        self->m_pageStreamer->onFetchFailed(virtualPageId);
    }
}

void RenderAssetBridge::onPageReadComplete(asset::AssetIOResult&& result, void* const userData) noexcept
{
    PageFetchContext* const ctx = static_cast<PageFetchContext*>(userData);
    if (ctx == nullptr)
    {
        return;
    }
    RenderAssetBridge* const bridge = ctx->bridge;
    const UInt32 virtualPageId = ctx->virtualPageId;
    const UInt32 sliceOffset = ctx->sliceOffset;
    const UInt32 sliceSize = ctx->sliceSize;
    const bool sliceFromChunk = ctx->sliceFromChunk;
    delete ctx;

    if (bridge == nullptr || bridge->m_pageStreamer == nullptr)
    {
        return;
    }
    if (result.status != asset::AssetIOStatus::Ok || result.data.isEmpty())
    {
        bridge->m_pageStreamer->onFetchFailed(virtualPageId);
        return;
    }

    if (!sliceFromChunk)
    {
        bridge->m_pageStreamer->submitDecodedPage(virtualPageId, std::move(result.data));
        return;
    }

    if (static_cast<USize>(sliceOffset) + sliceSize > result.data.size())
    {
        bridge->m_pageStreamer->onFetchFailed(virtualPageId);
        return;
    }
    gp::Vector<UInt8> pageBytes{};
    pageBytes.assign(result.data.data() + sliceOffset, sliceSize);
    bridge->m_pageStreamer->submitDecodedPage(virtualPageId, std::move(pageBytes));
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
