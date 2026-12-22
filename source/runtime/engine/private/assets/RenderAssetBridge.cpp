// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "assets/RenderAssetBridge.hpp"
#include "format/MaterialBlob.hpp"
#include "geometry/ClusterDag.hpp"
#include "geometry/ClusterPageDependencies.hpp"
#include "geometry/ClusterPageValidation.hpp"
#include "geometry/MeshLayout.hpp"
#include "io/AssetCompression.hpp"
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
#include "virtualgeometry/streaming/PageReadCoalescer.hpp"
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

/// @brief Parses a `ChunkType::ClusterPages` chunk into views for root-page pinning and streaming.
/// @details Trust boundary: checks every directory range and fixup (`rendercore::isValidClusterPageTables`) so a
///          later ranged fetch never leaves the chunk, and decodes + validates Root Page 0
///          (`rendercore::isValidClusterPage`). Streaming pages `1..N-1` are decoded and validated on worker threads
///          when fetched, avoiding synchronous decompression of unstreamed pages during mesh load.
/// @param[in] pageChunkBytes Raw bytes of `ChunkType::ClusterPages`.
/// @param[out] outRootPageStorage Storage for decompressed Root Page 0 when stored with `CompressedZstd`.
/// @param[out] outView Receives the header, directory, fixups, dependency tables, and decoded Root Page 0 bytes.
/// @return True if parsed and valid, false if empty, malformed, or cooked before v6 per-page compression.
[[nodiscard]] bool parseClusterPagesChunk(
    const gp::ConstVectorView<UInt8> pageChunkBytes,
    gp::Vector<UInt8>& outRootPageStorage,
    ParsedClusterPagesView& outView
) noexcept
{
    outRootPageStorage.clear();
    outView = ParsedClusterPagesView{};
    if (pageChunkBytes.size() < sizeof(rendercore::ClusterPagesChunkHeader))
    {
        return false;
    }
    gp::memory::copyMemory(&outView.header, pageChunkBytes.data(), sizeof(outView.header));
    if (outView.header.pageCount == 0u || outView.header.rootPageCount == 0u ||
        outView.header.rootPageCount > outView.header.pageCount || outView.header.clusterCount == 0u ||
        outView.header.maxPageBytes > rendercore::kClusterPageMaxBytes ||
        outView.header.directoryByteOffset < sizeof(rendercore::ClusterPagesChunkHeader) ||
        outView.header.directoryEntrySize != sizeof(rendercore::ClusterPageDirectoryEntry))
    {
        // A directory inside the header or mismatched entry size means a pre-v6 chunk: re-cook the asset.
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

    // The table check put every stored page range inside the chunk, so Root Page 0's slice is in bounds.
    const rendercore::ClusterPageDirectoryEntry& rootEntry = outView.directory[rendercore::kClusterPageRootIndex];
    const gp::ConstVectorView<UInt8> rootStored = pageChunkBytes.slice(
        static_cast<USize>(outView.header.pagesByteOffset) + rootEntry.storedOffset, rootEntry.storedSize
    );
    const bool isRootCompressed =
        (rootEntry.flags & rendercore::ClusterPageFlags::CompressedZstd) != rendercore::ClusterPageFlags::None;
    if (isRootCompressed)
    {
        if (!asset::decompressZstd(rootStored, rootEntry.rawSize, outRootPageStorage))
        {
            return false;
        }
        outView.rootPageBytes = gp::ConstVectorView<UInt8>(outRootPageStorage.data(), outRootPageStorage.size());
    }
    else
    {
        outView.rootPageBytes = rootStored;
    }

    return rendercore::isValidClusterPage(rootEntry, outView.rootPageBytes);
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
            streamDesc.fetchBatchCallback = &RenderAssetBridge::onPageFetchBatchRequested;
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
    m_pageIoReadCount.store(0u, gp::MemoryOrder::Relaxed);
    m_pageIoBytesRead.store(0u, gp::MemoryOrder::Relaxed);
    m_pageDecodedBytes.store(0u, gp::MemoryOrder::Relaxed);
    m_pageFetchedCount.store(0u, gp::MemoryOrder::Relaxed);
    m_pageCoalescedCount.store(0u, gp::MemoryOrder::Relaxed);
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
    gp::Vector<UInt8> rootPageStorage{};
    ParsedClusterPagesView parsedPages{};
    if (hasPages && (!parseClusterPagesChunk(rawPagesBytes, rootPageStorage, parsedPages) ||
                     parsedPages.header.clusterCount != desc.dagHeader.clusterCount ||
                     parsedPages.header.groupCount != desc.dagHeader.groupCount))
    {
        GP_LOG_ERROR(
            LogRenderAssetBridge,
            "Mesh {:016x} rejected: corrupt cluster pages chunk (or cooked before mesh cooker v6; re-cook it).",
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
    desc.clearcoatFactor = data.clearcoatFactor;
    desc.clearcoatRoughnessFactor = data.clearcoatRoughnessFactor;
    for (UInt32 i = 0u; i < 3u; ++i)
    {
        desc.sheenColorFactor[i] = data.sheenColorFactor[i];
    }
    desc.sheenRoughnessFactor = data.sheenRoughnessFactor;
    desc.anisotropyStrength = data.anisotropyStrength;
    desc.anisotropyRotation = data.anisotropyRotation;
    desc.thinFilmFactor = data.iridescenceFactor;
    desc.thinFilmIor = data.iridescenceIor;
    desc.thinFilmThickness = data.iridescenceThickness;

    // A compiled material registers its parent shader (deduplicated by HLSL hash) and keeps only its own values.
    const gp::ConstVectorView<UInt8> shaderBytes = view.getRawChunkBytes(asset::ChunkType::MaterialShader);
    asset::MaterialShaderChunkView shaderChunk{};
    if (!shaderBytes.isEmpty() && !asset::readMaterialShaderChunk(shaderBytes, shaderChunk))
    {
        GP_LOG_WARNING(LogRenderAssetBridge, "Material {:016x}: bad shader chunk; fixed-function shading.", id);
    }
    else if (!shaderBytes.isEmpty())
    {
        const asset::MaterialShaderBlobHeader& header = shaderChunk.header;
        renderer::MaterialShaderDesc shader{};
        shader.key.shaderHash = header.shaderHash;
        shader.key.flags = static_cast<rendercore::MaterialPermutationFlags>(header.permutationFlags);
        shader.key.shadingModel = static_cast<rendercore::MaterialShadingModel>(header.shadingModel);
        shader.key.customInterpolatorCount = header.customInterpolatorCount;
        shader.key.parameterVectorCount = header.parameterVectorCount;
        shader.key.textureParameterCount = header.textureParameterCount;
        shader.hlsl = gp::String(shaderChunk.hlsl);
        desc.compiledVectors.resize(static_cast<UInt64>(header.parameterVectorCount) * 4u);
        desc.compiledTextures.resize(header.textureParameterCount);
        for (const asset::MaterialParameterBlobRecord& record: shaderChunk.parameters)
        {
            renderer::MaterialShaderParameter& parameter = shader.parameters.emplaceBack();
            parameter.name = gp::String(asset::getMaterialParameterName(shaderChunk.names, record));
            parameter.type = static_cast<renderer::MaterialShaderParameterType>(record.kind);
            parameter.slot = record.slot;
            parameter.fallback = record.textureFallback == asset::MaterialTextureFallback::FlatNormal
                                     ? renderer::FallbackTexture::FlatNormal
                                     : renderer::FallbackTexture::White;
            if (record.kind == asset::MaterialParameterKind::Texture)
            {
                desc.compiledTextures[record.slot] = self->getTexture(record.texture);
                continue;
            }
            const UInt32 componentCount = record.kind == asset::MaterialParameterKind::Scalar ? 1u : 4u;
            for (UInt32 i = 0u; i < componentCount; ++i)
            {
                desc.compiledVectors[record.slot * 4u + i] = record.value[i];
            }
        }
        desc.compiledShader = self->m_resources->getMaterialShaders().registerShader(shader);
    }

    outEstimatedBytes = sizeof(asset::MaterialBlobData) + shaderBytes.size();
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

void RenderAssetBridge::onPageFetchBatchRequested(
    const gp::ConstVectorView<renderer::PageFetchRequest> requests, void* const userData
) noexcept
{
    // Every early return must report `onFetchFailed`, or the page stays "in flight" and is never requested again.
    RenderAssetBridge* const self = static_cast<RenderAssetBridge*>(userData);
    if (self == nullptr || self->m_pageStreamer == nullptr)
    {
        return;
    }
    if (!self->m_ioThread.isRunning())
    {
        for (const renderer::PageFetchRequest& req: requests)
        {
            self->m_pageStreamer->onFetchFailed(req.virtualPageId);
        }
        return;
    }

    gp::Vector<renderer::PageReadItem> rangedItems{};
    rangedItems.reserve(requests.size());

    for (const renderer::PageFetchRequest& req: requests)
    {
        const PagedMeshRecord* const record = self->m_pagedMeshes.findPtr(req.key.meshId);
        if (record == nullptr || record->blobUri.isEmpty() || req.key.localPageIndex >= record->directory.size())
        {
            self->m_pageStreamer->onFetchFailed(req.virtualPageId);
            continue;
        }

        const rendercore::ClusterPageDirectoryEntry& dir = record->directory[req.key.localPageIndex];
        if (record->chunkCompression == asset::ChunkCompression::None)
        {
            renderer::PageReadItem item{};
            item.virtualPageId = req.virtualPageId;
            item.meshId = req.key.meshId;
            item.localPageIndex = req.key.localPageIndex;
            item.priority = req.priority;
            item.fileOffset = record->chunkFileOffset + static_cast<UInt64>(record->pagesByteOffset) + dir.storedOffset;
            item.storedSize = dir.storedSize;
            item.rawSize = dir.rawSize;
            item.isCompressed =
                (dir.flags & rendercore::ClusterPageFlags::CompressedZstd) != rendercore::ClusterPageFlags::None;
            rangedItems.pushBack(item);
        }
        else
        {
            // Fallback for whole-chunk compressed blobs: decompress chunk on a worker, then slice the target page.
            PageBatchFetchContext* const ctx = new PageBatchFetchContext{};
            ctx->bridge = self;
            ctx->ioBytesRead = record->chunkStoredSize;
            ctx->alreadyDecompressed = false;
            PageBatchFetchEntry entry{};
            entry.virtualPageId = req.virtualPageId;
            entry.sliceOffset = record->pagesByteOffset + dir.storedOffset;
            entry.directoryEntry = dir;
            ctx->pages.pushBack(entry);

            asset::AssetIORequest ioReq{};
            ioReq.assetId = record->assetId;
            ioReq.uri = record->blobUri;
            ioReq.chunkType = asset::ChunkType::ClusterPages;
            ioReq.priority = (req.priority >= 2000u) ? asset::StreamPriority::High : asset::StreamPriority::Normal;
            ioReq.compression = record->chunkCompression;
            ioReq.offset = record->chunkFileOffset;
            ioReq.storedSize = record->chunkStoredSize;
            ioReq.rawSize = record->chunkRawSize;
            ioReq.onComplete = &RenderAssetBridge::onPageReadComplete;
            ioReq.userData = ctx;

            if (self->m_ioThread.submit(std::move(ioReq)) == asset::kInvalidAssetIORequestHandle)
            {
                delete ctx;
                self->m_pageStreamer->onFetchFailed(req.virtualPageId);
            }
            else
            {
                self->m_pageIoReadCount.fetchAdd(1u, gp::MemoryOrder::Relaxed);
            }
        }
    }

    if (rangedItems.isEmpty())
    {
        return;
    }

    gp::Vector<renderer::CoalescedPageRead> batches{};
    renderer::coalescePageReads(rangedItems, renderer::PageReadCoalesceSettings{}, batches);

    for (const renderer::CoalescedPageRead& batch: batches)
    {
        const PagedMeshRecord* const record = self->m_pagedMeshes.findPtr(batch.meshId);
        if (record == nullptr)
        {
            for (UInt32 k = 0u; k < batch.itemCount; ++k)
            {
                self->m_pageStreamer->onFetchFailed(rangedItems[batch.firstItem + k].virtualPageId);
            }
            continue;
        }

        PageBatchFetchContext* const ctx = new PageBatchFetchContext{};
        ctx->bridge = self;
        ctx->ioBytesRead = batch.totalBytes;
        ctx->pages.reserve(batch.itemCount);
        for (UInt32 k = 0u; k < batch.itemCount; ++k)
        {
            const renderer::PageReadItem& item = rangedItems[batch.firstItem + k];
            PageBatchFetchEntry entry{};
            entry.virtualPageId = item.virtualPageId;
            entry.sliceOffset = static_cast<UInt32>(item.fileOffset - batch.fileOffset);
            entry.directoryEntry = record->directory[item.localPageIndex];
            ctx->pages.pushBack(entry);
        }

        asset::AssetIORequest ioReq{};
        ioReq.assetId = record->assetId;
        ioReq.uri = record->blobUri;
        ioReq.chunkType = asset::ChunkType::ClusterPages;
        ioReq.priority = (batch.maxPriority >= 2000u) ? asset::StreamPriority::High : asset::StreamPriority::Normal;
        ioReq.offset = batch.fileOffset;
        ioReq.storedSize = batch.totalBytes;
        ioReq.onComplete = &RenderAssetBridge::onPageReadComplete;
        ioReq.userData = ctx;

        if (batch.itemCount == 1u && rangedItems[batch.firstItem].isCompressed)
        {
            // Single compressed page: let `AssetIOThread` decode the zstd frame on a `JobSystem` worker.
            ioReq.compression = asset::ChunkCompression::Zstd;
            ioReq.rawSize = rangedItems[batch.firstItem].rawSize;
            ctx->alreadyDecompressed = true;
        }
        else
        {
            // Single uncompressed page or coalesced multi-page span: read raw bytes and decode each frame in callback.
            ioReq.compression = asset::ChunkCompression::None;
            ioReq.rawSize = batch.totalBytes;
            ctx->alreadyDecompressed = false;
        }

        if (self->m_ioThread.submit(std::move(ioReq)) == asset::kInvalidAssetIORequestHandle)
        {
            for (const PageBatchFetchEntry& entry: ctx->pages)
            {
                self->m_pageStreamer->onFetchFailed(entry.virtualPageId);
            }
            delete ctx;
        }
        else
        {
            self->m_pageIoReadCount.fetchAdd(1u, gp::MemoryOrder::Relaxed);
        }
    }
}

void RenderAssetBridge::onPageReadComplete(asset::AssetIOResult&& result, void* const userData) noexcept
{
    PageBatchFetchContext* const ctx = static_cast<PageBatchFetchContext*>(userData);
    if (ctx == nullptr)
    {
        return;
    }
    RenderAssetBridge* const bridge = ctx->bridge;
    const UInt64 ioBytesRead = ctx->ioBytesRead;
    const bool alreadyDecompressed = ctx->alreadyDecompressed;
    gp::Vector<PageBatchFetchEntry> pages = std::move(ctx->pages);
    delete ctx;

    if (bridge == nullptr || bridge->m_pageStreamer == nullptr)
    {
        return;
    }
    if (result.status != asset::AssetIOStatus::Ok || result.data.isEmpty())
    {
        for (const PageBatchFetchEntry& entry: pages)
        {
            bridge->m_pageStreamer->onFetchFailed(entry.virtualPageId);
        }
        return;
    }

    bridge->m_pageIoBytesRead.fetchAdd(ioBytesRead, gp::MemoryOrder::Relaxed);
    if (pages.size() > 1u)
    {
        bridge->m_pageCoalescedCount.fetchAdd(static_cast<UInt64>(pages.size()), gp::MemoryOrder::Relaxed);
    }

    for (USize i = 0u; i < pages.size(); ++i)
    {
        const PageBatchFetchEntry& entry = pages[i];
        gp::Vector<UInt8> decodedBytes{};

        if (alreadyDecompressed && pages.size() == 1u)
        {
            decodedBytes = std::move(result.data);
        }
        else
        {
            const USize sliceEnd = static_cast<USize>(entry.sliceOffset) + entry.directoryEntry.storedSize;
            if (sliceEnd > result.data.size())
            {
                bridge->m_pageStreamer->onFetchFailed(entry.virtualPageId);
                continue;
            }
            const gp::ConstVectorView<UInt8> storedSlice(
                result.data.data() + entry.sliceOffset, entry.directoryEntry.storedSize
            );
            const bool isCompressed = (entry.directoryEntry.flags & rendercore::ClusterPageFlags::CompressedZstd) !=
                                      rendercore::ClusterPageFlags::None;
            if (isCompressed)
            {
                if (!asset::decompressZstd(storedSlice, entry.directoryEntry.rawSize, decodedBytes))
                {
                    bridge->m_pageStreamer->onFetchFailed(entry.virtualPageId);
                    continue;
                }
            }
            else if (
                pages.size() == 1u && entry.sliceOffset == 0u && result.data.size() == entry.directoryEntry.rawSize
            )
            {
                decodedBytes = std::move(result.data);
            }
            else
            {
                decodedBytes.assign(storedSlice.data(), storedSlice.size());
            }
        }

        // Trust boundary: verify the decoded page header and every cluster stream before GPU upload.
        if (!rendercore::isValidClusterPage(
                entry.directoryEntry, gp::ConstVectorView<UInt8>(decodedBytes.data(), decodedBytes.size())
            ))
        {
            bridge->m_pageStreamer->onFetchFailed(entry.virtualPageId);
            continue;
        }

        bridge->m_pageDecodedBytes.fetchAdd(static_cast<UInt64>(decodedBytes.size()), gp::MemoryOrder::Relaxed);
        bridge->m_pageFetchedCount.fetchAdd(1u, gp::MemoryOrder::Relaxed);
        bridge->m_pageStreamer->submitDecodedPage(entry.virtualPageId, std::move(decodedBytes));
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
    m_stats.pageIoReadCount = m_pageIoReadCount.load(gp::MemoryOrder::Relaxed);
    m_stats.pageIoBytesRead = m_pageIoBytesRead.load(gp::MemoryOrder::Relaxed);
    m_stats.pageDecodedBytes = m_pageDecodedBytes.load(gp::MemoryOrder::Relaxed);
    m_stats.pageFetchedCount = m_pageFetchedCount.load(gp::MemoryOrder::Relaxed);
    m_stats.pageCoalescedCount = m_pageCoalescedCount.load(gp::MemoryOrder::Relaxed);
}

}   // namespace gp::engine
