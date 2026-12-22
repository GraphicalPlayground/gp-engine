// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "resources/GpuResourceManager.hpp"
#include "commands/CommandEnums.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "maths/base/Arithmetic.hpp"
#include "memory/Memory.hpp"
#include "RDGBase.hpp"
#include "resources/MeshUploadValidation.hpp"
#include "resources/TextureUpload.hpp"
#include "sync/SyncEnums.hpp"
#include "views/ViewDesc.hpp"
#include "virtualgeometry/ClusterDagTraversal.hpp"
#include <bit>
#include <utility>

namespace gp::renderer
{

namespace
{

/// @brief Reinterprets a typed view as its bytes.
/// @tparam InElementType Trivially copyable element type.
/// @param[in] view Elements.
/// @return Byte view over the same memory.
template <typename InElementType>
[[nodiscard]] gp::ConstVectorView<UInt8> asBytes(const gp::ConstVectorView<InElementType> view) noexcept
{
    return gp::ConstVectorView<UInt8>(
        reinterpret_cast<const UInt8*>(view.data()), view.size() * static_cast<gp::USize>(sizeof(InElementType))
    );
}

/// @brief Rebased Cluster DAG arrays ready to upload into global `GeometryPool` arenas.
struct RebasedClusterDag
{
    gp::Vector<rendercore::ClusterHierarchyNode> nodes{};
    gp::Vector<rendercore::ClusterGroup> groups{};
    gp::Vector<rendercore::Meshlet> clusters{};
    gp::Vector<UInt32> sourceGroups{};
    gp::Vector<rendercore::ClusterPageFixupEntry> pageFixups{};
    UInt32 nodeOffset{ 0u };
    UInt32 groupOffset{ 0u };
    UInt32 clusterOffset{ 0u };
    UInt32 discreteTriangleUnits{ 0u };
};

/// @brief Builds global-offset rebased copies of a mesh's Cluster DAG arrays for upload into `GeometryPool`.
/// @param[in] desc Source mesh upload description with a validated DAG.
/// @param[in] allocation Pool allocation holding the mesh's discrete and DAG ranges.
/// @param[out] outRebased Receives rebased arrays and global offsets.
void rebaseClusterDag(
    const MeshUploadDesc& desc, const GeometryAllocation& allocation, RebasedClusterDag& outRebased
) noexcept
{
    const memory::OffsetAllocation* const ranges = allocation.ranges;
    const UInt32 nodeOffset = ranges[static_cast<UInt32>(GeometryArena::ClusterNode)].offset;
    const UInt32 groupOffset = ranges[static_cast<UInt32>(GeometryArena::ClusterGroup)].offset;
    const UInt32 clusterOffset = ranges[static_cast<UInt32>(GeometryArena::Meshlet)].offset + desc.layout.meshletCount;
    const UInt32 discreteTriangleUnits =
        (desc.layout.meshletTriangleByteCount / rendercore::kMeshletTriangleAlignment) +
        ((desc.layout.meshletTriangleByteCount % rendercore::kMeshletTriangleAlignment) != 0u ? 1u : 0u);
    const UInt32 discreteTriangleAlignedBytes = discreteTriangleUnits * rendercore::kMeshletTriangleAlignment;

    outRebased.nodeOffset = nodeOffset;
    outRebased.groupOffset = groupOffset;
    outRebased.clusterOffset = clusterOffset;
    outRebased.discreteTriangleUnits = discreteTriangleUnits;

    outRebased.nodes.resize(desc.dagNodes.size());
    for (gp::USize i = 0u; i < desc.dagNodes.size(); ++i)
    {
        rendercore::ClusterHierarchyNode node = desc.dagNodes[i];
        const bool isLeaf =
            (node.flags & rendercore::ClusterHierarchyNodeFlags::Leaf) != rendercore::ClusterHierarchyNodeFlags::None;
        node.childOffset += isLeaf ? groupOffset : nodeOffset;
        outRebased.nodes[i] = node;
    }

    outRebased.groups.resize(desc.dagGroups.size());
    for (gp::USize i = 0u; i < desc.dagGroups.size(); ++i)
    {
        rendercore::ClusterGroup group = desc.dagGroups[i];
        group.firstCluster += clusterOffset;
        outRebased.groups[i] = group;
    }

    outRebased.clusters.resize(desc.dagClusters.size());
    for (gp::USize i = 0u; i < desc.dagClusters.size(); ++i)
    {
        rendercore::Meshlet cluster = desc.dagClusters[i];
        cluster.vertexOffset += desc.layout.meshletVertexCount;
        cluster.triangleOffset += discreteTriangleAlignedBytes;
        outRebased.clusters[i] = cluster;
    }

    outRebased.sourceGroups.resize(desc.dagClusterSourceGroups.size());
    for (gp::USize i = 0u; i < desc.dagClusterSourceGroups.size(); ++i)
    {
        const UInt32 src = desc.dagClusterSourceGroups[i];
        outRebased.sourceGroups[i] =
            (src == kClusterDagLeafSourceGroup) ? kClusterDagLeafSourceGroup : (src + groupOffset);
    }

    outRebased.pageFixups.resize(desc.dagClusters.size());
    const bool hasFixups =
        !desc.dagClusterPageFixups.isEmpty() && desc.dagBaseVirtualPageId != rendercore::kClusterPageInvalidIndex;
    for (gp::USize i = 0u; i < desc.dagClusters.size(); ++i)
    {
        rendercore::ClusterPageFixupEntry fixup{};
        if (hasFixups)
        {
            fixup = desc.dagClusterPageFixups[i];
            if (fixup.pageIndex != rendercore::kClusterPageInvalidIndex)
            {
                fixup.pageIndex += desc.dagBaseVirtualPageId;
            }
            if (fixup.parentPageIndex != rendercore::kClusterPageInvalidIndex)
            {
                fixup.parentPageIndex += desc.dagBaseVirtualPageId;
            }
            fixup.groupIndex += groupOffset;
        }
        outRebased.pageFixups[i] = fixup;
    }
}

/// @brief Populates a `ClusterDagAllocationDesc` from `desc` when a Cluster DAG is present.
/// @param[in] desc Mesh upload description.
/// @param[out] outAllocDesc Receives DAG element counts.
/// @return True when `desc` contains a Cluster DAG.
[[nodiscard]] bool buildDagAllocationDesc(const MeshUploadDesc& desc, ClusterDagAllocationDesc& outAllocDesc) noexcept
{
    if (desc.dagHeader.nodeCount == 0u)
    {
        outAllocDesc = ClusterDagAllocationDesc{};
        return false;
    }
    outAllocDesc.nodeCount = desc.dagHeader.nodeCount;
    outAllocDesc.groupCount = desc.dagHeader.groupCount;
    outAllocDesc.clusterCount = desc.dagHeader.clusterCount;
    outAllocDesc.clusterVertexCount = static_cast<UInt32>(desc.dagClusterVertices.size());
    outAllocDesc.clusterTriangleByteCount = static_cast<UInt32>(desc.dagClusterTriangles.size());
    return true;
}

/// @brief Builds the CPU LOD table of a mesh's Cluster DAG clusters (`GpuMesh::dagClusters`).
/// @param[in] desc Mesh upload description with a validated DAG.
/// @param[out] outClusters Receives one record per DAG cluster.
void buildDagClusterLodTable(const MeshUploadDesc& desc, gp::Vector<GpuMeshDagCluster>& outClusters) noexcept
{
    outClusters.clear();
    outClusters.resize(desc.dagClusters.size());
    const rendercore::MeshLod* const lod0 = desc.lods.isEmpty() ? nullptr : &desc.lods[0];
    for (gp::USize c = 0u; c < desc.dagClusters.size(); ++c)
    {
        GpuMeshDagCluster& out = outClusters[c];
        out.triangleCount = desc.dagClusters[c].triangleCount;
        const UInt32 src =
            (c < desc.dagClusterSourceGroups.size()) ? desc.dagClusterSourceGroups[c] : kClusterDagLeafSourceGroup;
        out.selfError =
            (src != kClusterDagLeafSourceGroup && src < desc.dagGroups.size()) ? desc.dagGroups[src].parentError : 0.0f;
        for (UInt32 s = 0u; lod0 != nullptr && s < lod0->sectionCount; ++s)
        {
            if (desc.sections[lod0->firstSection + s].materialSlot == desc.dagClusters[c].materialSlot)
            {
                out.lod0Section = static_cast<UInt16>(s);
                break;
            }
        }
    }
    for (const rendercore::ClusterGroup& group: desc.dagGroups)
    {
        for (UInt32 c = group.firstCluster; c < group.firstCluster + group.clusterCount && c < outClusters.size(); ++c)
        {
            outClusters[c].parentError = group.parentError;
        }
    }
}

/// @brief Makes the RHI thread consume every recorded upload, so the caller's byte views can be freed.
void flushUploads() noexcept
{
    rhi::command::getImmediateCommandList().immediateFlush(rhi::command::ImmediateFlushType::FlushRHIThread);
}

}   // namespace

GpuResourceManager::GpuResourceManager(const GeometryPoolDesc& geometryPoolDesc) noexcept
    : m_geometryPool(geometryPoolDesc)
{
    constexpr UInt8 kPixels[static_cast<UInt32>(FallbackTexture::Count)][4]{
        { 255u, 255u, 255u, 255u },
        {   0u,   0u,   0u, 255u },
        { 128u, 128u, 255u, 255u },
    };
    constexpr const char* kNames[static_cast<UInt32>(FallbackTexture::Count)]{ "FallbackWhite",
                                                                               "FallbackBlack",
                                                                               "FallbackFlatNormal" };
    for (UInt32 i = 0u; i < static_cast<UInt32>(FallbackTexture::Count); ++i)
    {
        const gp::ConstVectorView<UInt8> mip(kPixels[i], 4u);
        TextureUploadDesc desc{};
        desc.debugName = kNames[i];
        desc.layout.width = 1u;
        desc.layout.height = 1u;
        desc.layout.format = math::PixelFormat::R8G8B8A8_UNorm;
        desc.layout.usage = rendercore::TextureUsage::UI;
        desc.mips = gp::ConstVectorView<gp::ConstVectorView<UInt8>>(&mip, 1u);
        m_fallbackTextures[i] = createTexture(desc);
        m_bindlessTable.setFallbackTexture(static_cast<FallbackTexture>(i), m_fallbackTextures[i]);
    }

    m_emptyMesh = m_meshes.insert(GpuMesh{});
    MaterialRecord defaultRecord{};
    defaultRecord.desc = MaterialDesc{};
    defaultRecord.gpuSlot = allocateMaterialSlot();
    m_defaultMaterial = m_materials.insert(defaultRecord);
    ++m_materialRevision;
}

GpuResourceManager::~GpuResourceManager() noexcept = default;

MeshHandle GpuResourceManager::createMesh(const MeshUploadDesc& desc) noexcept
{
    if (validateMeshUploadLayout(desc) != MeshUploadError::None)
    {
        return MeshHandle::invalid();
    }

    ClusterDagAllocationDesc dagAllocDesc{};
    const bool hasDag = buildDagAllocationDesc(desc, dagAllocDesc);

    GpuMesh mesh{};
    mesh.layout = desc.layout;
    if (!m_geometryPool.allocate(desc.layout, mesh.geometry, hasDag ? &dagAllocDesc : nullptr))
    {
        return MeshHandle::invalid();
    }

    const memory::OffsetAllocation* const ranges = mesh.geometry.ranges;
    const UInt32 indexArena = static_cast<UInt32>(
        desc.layout.indexFormat == rendercore::IndexFormat::UInt16 ? GeometryArena::Index16 : GeometryArena::Index32
    );
    const UInt32 meshletOffset = ranges[static_cast<UInt32>(GeometryArena::Meshlet)].offset;
    bool isUploaded = true;
    for (UInt32 s = 0u; s < rendercore::kVertexStreamCount; ++s)
    {
        isUploaded =
            isUploaded && m_geometryPool.write(static_cast<GeometryArena>(s), ranges[s].offset, desc.vertexStreams[s]);
    }
    isUploaded =
        isUploaded &&
        m_geometryPool.write(static_cast<GeometryArena>(indexArena), ranges[indexArena].offset, desc.indices) &&
        m_geometryPool.write(GeometryArena::Meshlet, meshletOffset, asBytes(desc.meshlets)) &&
        m_geometryPool.write(GeometryArena::MeshletBounds, meshletOffset, asBytes(desc.meshletBounds)) &&
        m_geometryPool.write(
            GeometryArena::MeshletVertex,
            ranges[static_cast<UInt32>(GeometryArena::MeshletVertex)].offset,
            asBytes(desc.meshletVertices)
        ) &&
        m_geometryPool.write(
            GeometryArena::MeshletTriangle,
            ranges[static_cast<UInt32>(GeometryArena::MeshletTriangle)].offset,
            desc.meshletTriangles
        );

    if (isUploaded && hasDag)
    {
        RebasedClusterDag rebased{};
        rebaseClusterDag(desc, mesh.geometry, rebased);
        const UInt32 meshletVertexOffset = ranges[static_cast<UInt32>(GeometryArena::MeshletVertex)].offset;
        const UInt32 meshletTriUnitOffset = ranges[static_cast<UInt32>(GeometryArena::MeshletTriangle)].offset;
        isUploaded =
            m_geometryPool.write(
                GeometryArena::ClusterNode,
                rebased.nodeOffset,
                asBytes(gp::ConstVectorView<rendercore::ClusterHierarchyNode>(rebased.nodes))
            ) &&
            m_geometryPool.write(
                GeometryArena::ClusterGroup,
                rebased.groupOffset,
                asBytes(gp::ConstVectorView<rendercore::ClusterGroup>(rebased.groups))
            ) &&
            m_geometryPool.write(
                GeometryArena::Meshlet,
                rebased.clusterOffset,
                asBytes(gp::ConstVectorView<rendercore::Meshlet>(rebased.clusters))
            ) &&
            m_geometryPool.write(GeometryArena::MeshletBounds, rebased.clusterOffset, asBytes(desc.dagClusterBounds)) &&
            m_geometryPool.write(
                GeometryArena::ClusterSourceGroup,
                rebased.clusterOffset,
                asBytes(gp::ConstVectorView<UInt32>(rebased.sourceGroups))
            ) &&
            m_geometryPool.write(
                GeometryArena::ClusterPageFixup,
                rebased.clusterOffset,
                asBytes(gp::ConstVectorView<rendercore::ClusterPageFixupEntry>(rebased.pageFixups))
            ) &&
            m_geometryPool.write(
                GeometryArena::MeshletVertex,
                meshletVertexOffset + desc.layout.meshletVertexCount,
                asBytes(desc.dagClusterVertices)
            ) &&
            m_geometryPool.write(
                GeometryArena::MeshletTriangle,
                meshletTriUnitOffset + rebased.discreteTriangleUnits,
                desc.dagClusterTriangles
            );
        if (isUploaded)
        {
            mesh.dagRootNodeIndex = rebased.nodeOffset + desc.dagHeader.rootNodeIndex;
            mesh.dagNodeCount = desc.dagHeader.nodeCount;
            mesh.dagGroupCount = desc.dagHeader.groupCount;
            mesh.dagClusterOffset = rebased.clusterOffset;
            mesh.dagClusterCount = desc.dagHeader.clusterCount;
            buildDagClusterLodTable(desc, mesh.dagClusters);
        }
    }
    if (!isUploaded)
    {
        m_geometryPool.free(mesh.geometry);
        return MeshHandle::invalid();
    }

    mesh.lods.assign(desc.lods.data(), desc.lods.size());
    mesh.sections.assign(desc.sections.data(), desc.sections.size());
    const MeshHandle handle = m_meshes.insert(std::move(mesh));
    if (handle.isValid())
    {
        ++m_meshRevision;
    }
    return handle;
}

TextureHandle GpuResourceManager::createTexture(const TextureUploadDesc& desc) noexcept
{
    if (!isValidTextureUpload(desc))
    {
        return TextureHandle::invalid();
    }

    const rendercore::TextureLayoutHeader& layout = desc.layout;
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    GpuTexture texture{};
    texture.layout = layout;
    texture.texture = cmdList.createTexture(makeTextureCreateDesc(desc.debugName, layout));
    if (!texture.texture.isValid())
    {
        return TextureHandle::invalid();
    }

    for (UInt32 mip = 0u; mip < layout.mipCount; ++mip)
    {
        const bool isUploaded = desc.mips[mip].size() != 0u &&
                                recordTextureMipUpload(cmdList, texture.texture.get(), layout, mip, desc.mips[mip]);
        if (isUploaded && mip < texture.minResidentMip)
        {
            texture.minResidentMip = mip;
        }
    }
    flushUploads();
    const bool isResident = (texture.minResidentMip != kInvalidMipIndex);
    const TextureHandle handle = m_textures.insert(std::move(texture));
    if (handle.isValid() && isResident)
    {
        updateResidentView(handle, *m_textures.get(handle));
    }
    return handle;
}

bool GpuResourceManager::uploadTextureMip(
    const TextureHandle handle, const UInt32 mipIndex, const gp::ConstVectorView<UInt8> bytes
) noexcept
{
    GpuTexture* const texture = m_textures.get(handle);
    if (texture == nullptr || isFallbackTexture(handle) ||
        !recordTextureMipUpload(
            rhi::command::getImmediateCommandList(), texture->texture.get(), texture->layout, mipIndex, bytes
        ))
    {
        return false;
    }
    flushUploads();
    if (mipIndex < texture->minResidentMip)
    {
        texture->minResidentMip = mipIndex;
        updateResidentView(handle, *texture);
    }
    return true;
}

MaterialHandle GpuResourceManager::createMaterial(const MaterialDesc& desc) noexcept
{
    MaterialRecord record{};
    record.desc = desc;
    record.gpuSlot = allocateMaterialSlot();
    const MaterialHandle handle = m_materials.insert(record);
    if (handle.isValid())
    {
        ++m_materialRevision;
    }
    return handle;
}

MeshHandle GpuResourceManager::createPlaceholderMesh() noexcept
{
    GpuMesh mesh{};
    mesh.ready = false;
    return m_meshes.insert(std::move(mesh));
}

UploadTicket GpuResourceManager::populateMesh(
    const MeshHandle handle,
    const MeshUploadDesc& desc,
    GpuUploader& uploader,
    const UploadCompleteFn onComplete,
    void* const userData
) noexcept
{
    GpuMesh* const mesh = m_meshes.get(handle);
    if (mesh == nullptr || handle == m_emptyMesh || validateMeshUploadLayout(desc) != MeshUploadError::None)
    {
        return kInvalidUploadTicket;
    }

    ClusterDagAllocationDesc dagAllocDesc{};
    const bool hasDag = buildDagAllocationDesc(desc, dagAllocDesc);

    GeometryAllocation allocation{};
    if (!m_geometryPool.allocate(desc.layout, allocation, hasDag ? &dagAllocDesc : nullptr))
    {
        return kInvalidUploadTicket;
    }

    gp::Vector<BufferUploadSlice> slices{};
    const auto pushSlice = [this, &slices](
                               const GeometryArena arena,
                               const UInt32 elementOffset,
                               const gp::ConstVectorView<UInt8> bytes,
                               const rhi::sync::ResourceAccess state
                           ) -> void
    {
        if (bytes.isEmpty())
        {
            return;
        }
        rhi::resource::Buffer* const buffer = m_geometryPool.getBuffer(arena);
        if (buffer == nullptr)
        {
            return;
        }
        BufferUploadSlice slice{};
        slice.dstBuffer = buffer;
        slice.dstOffset = static_cast<UInt64>(elementOffset) * GeometryPool::getArenaStride(arena);
        slice.bytes = bytes;
        slice.dstStateBefore = state;
        slice.dstStateAfter = state;
        slices.pushBack(slice);
    };

    const memory::OffsetAllocation* const ranges = allocation.ranges;
    for (UInt32 s = 0u; s < rendercore::kVertexStreamCount; ++s)
    {
        pushSlice(
            static_cast<GeometryArena>(s),
            ranges[s].offset,
            desc.vertexStreams[s],
            rhi::sync::ResourceAccess::SRVGraphicsNonPixel
        );
    }

    const GeometryArena indexArena =
        (desc.layout.indexFormat == rendercore::IndexFormat::UInt16) ? GeometryArena::Index16 : GeometryArena::Index32;
    pushSlice(
        indexArena,
        ranges[static_cast<UInt32>(indexArena)].offset,
        desc.indices,
        rhi::sync::ResourceAccess::VertexOrIndexBuffer
    );

    const UInt32 meshletOffset = ranges[static_cast<UInt32>(GeometryArena::Meshlet)].offset;
    pushSlice(
        GeometryArena::Meshlet, meshletOffset, asBytes(desc.meshlets), rhi::sync::ResourceAccess::SRVGraphicsNonPixel
    );
    pushSlice(
        GeometryArena::MeshletBounds,
        meshletOffset,
        asBytes(desc.meshletBounds),
        rhi::sync::ResourceAccess::SRVGraphicsNonPixel
    );
    pushSlice(
        GeometryArena::MeshletVertex,
        ranges[static_cast<UInt32>(GeometryArena::MeshletVertex)].offset,
        asBytes(desc.meshletVertices),
        rhi::sync::ResourceAccess::SRVGraphicsNonPixel
    );
    pushSlice(
        GeometryArena::MeshletTriangle,
        ranges[static_cast<UInt32>(GeometryArena::MeshletTriangle)].offset,
        desc.meshletTriangles,
        rhi::sync::ResourceAccess::SRVGraphicsNonPixel
    );

    RebasedClusterDag rebased{};
    if (hasDag)
    {
        rebaseClusterDag(desc, allocation, rebased);
        const UInt32 meshletVertexOffset = ranges[static_cast<UInt32>(GeometryArena::MeshletVertex)].offset;
        const UInt32 meshletTriUnitOffset = ranges[static_cast<UInt32>(GeometryArena::MeshletTriangle)].offset;
        pushSlice(
            GeometryArena::ClusterNode,
            rebased.nodeOffset,
            asBytes(gp::ConstVectorView<rendercore::ClusterHierarchyNode>(rebased.nodes)),
            rhi::sync::ResourceAccess::SRVGraphicsNonPixel
        );
        pushSlice(
            GeometryArena::ClusterGroup,
            rebased.groupOffset,
            asBytes(gp::ConstVectorView<rendercore::ClusterGroup>(rebased.groups)),
            rhi::sync::ResourceAccess::SRVGraphicsNonPixel
        );
        pushSlice(
            GeometryArena::Meshlet,
            rebased.clusterOffset,
            asBytes(gp::ConstVectorView<rendercore::Meshlet>(rebased.clusters)),
            rhi::sync::ResourceAccess::SRVGraphicsNonPixel
        );
        pushSlice(
            GeometryArena::MeshletBounds,
            rebased.clusterOffset,
            asBytes(desc.dagClusterBounds),
            rhi::sync::ResourceAccess::SRVGraphicsNonPixel
        );
        pushSlice(
            GeometryArena::ClusterSourceGroup,
            rebased.clusterOffset,
            asBytes(gp::ConstVectorView<UInt32>(rebased.sourceGroups)),
            rhi::sync::ResourceAccess::SRVGraphicsNonPixel
        );
        pushSlice(
            GeometryArena::ClusterPageFixup,
            rebased.clusterOffset,
            asBytes(gp::ConstVectorView<rendercore::ClusterPageFixupEntry>(rebased.pageFixups)),
            rhi::sync::ResourceAccess::SRVGraphicsNonPixel
        );
        pushSlice(
            GeometryArena::MeshletVertex,
            meshletVertexOffset + desc.layout.meshletVertexCount,
            asBytes(desc.dagClusterVertices),
            rhi::sync::ResourceAccess::SRVGraphicsNonPixel
        );
        pushSlice(
            GeometryArena::MeshletTriangle,
            meshletTriUnitOffset + rebased.discreteTriangleUnits,
            desc.dagClusterTriangles,
            rhi::sync::ResourceAccess::SRVGraphicsNonPixel
        );
    }

    const UploadTicket ticket = uploader.enqueueBufferBatch(
        gp::ConstVectorView<BufferUploadSlice>(slices.data(), slices.size()), onComplete, userData
    );
    if (ticket == kInvalidUploadTicket)
    {
        m_geometryPool.free(allocation);
        return kInvalidUploadTicket;
    }

    if (mesh->geometry.isValid())
    {
        PendingRelease pending{};
        pending.retireFrame = m_frameIndex + rdg::kMaxFramesInFlight;
        pending.geometry = mesh->geometry;
        m_pendingReleases.pushBack(std::move(pending));
    }

    mesh->layout = desc.layout;
    mesh->geometry = allocation;
    mesh->lods.assign(desc.lods.data(), desc.lods.size());
    mesh->sections.assign(desc.sections.data(), desc.sections.size());
    if (hasDag)
    {
        mesh->dagRootNodeIndex = rebased.nodeOffset + desc.dagHeader.rootNodeIndex;
        mesh->dagNodeCount = desc.dagHeader.nodeCount;
        mesh->dagGroupCount = desc.dagHeader.groupCount;
        mesh->dagClusterOffset = rebased.clusterOffset;
        mesh->dagClusterCount = desc.dagHeader.clusterCount;
        buildDagClusterLodTable(desc, mesh->dagClusters);
    }
    else
    {
        mesh->dagRootNodeIndex = kInvalidDagNodeIndex;
        mesh->dagNodeCount = 0u;
        mesh->dagGroupCount = 0u;
        mesh->dagClusterOffset = rendercore::kInvalidStreamOffset;
        mesh->dagClusterCount = 0u;
        mesh->dagClusters.clear();
    }
    mesh->ready = false;
    ++m_meshRevision;
    return ticket;
}

void GpuResourceManager::setMeshReady(const MeshHandle handle, const bool ready) noexcept
{
    GpuMesh* const mesh = m_meshes.get(handle);
    if (mesh != nullptr && handle != m_emptyMesh && mesh->ready != ready)
    {
        mesh->ready = ready;
        ++m_meshRevision;
    }
}

TextureHandle GpuResourceManager::createPlaceholderTexture() noexcept
{
    GpuTexture texture{};
    texture.minResidentMip = kInvalidMipIndex;
    return m_textures.insert(std::move(texture));
}

UploadTicket GpuResourceManager::populateTexture(
    const TextureHandle handle,
    const TextureUploadDesc& desc,
    GpuUploader& uploader,
    const UploadCompleteFn onComplete,
    void* const userData
) noexcept
{
    GpuTexture* const texture = m_textures.get(handle);
    if (texture == nullptr || isFallbackTexture(handle) || !isValidTextureUpload(desc))
    {
        return kInvalidUploadTicket;
    }

    const rendercore::TextureLayoutHeader& layout = desc.layout;
    rhi::resource::TextureRef rhiTexture =
        rhi::command::getImmediateCommandList().createTexture(makeTextureCreateDesc(desc.debugName, layout));
    if (!rhiTexture.isValid())
    {
        return kInvalidUploadTicket;
    }

    if (texture->texture.isValid())
    {
        m_bindlessTable.unregisterTexture(handle);
        deferTextureRelease(*texture);
    }

    texture->layout = layout;
    texture->texture = std::move(rhiTexture);
    texture->minResidentMip = kInvalidMipIndex;

    return uploader.enqueueTextureMips(handle, desc, onComplete, userData);
}

MaterialHandle GpuResourceManager::createPlaceholderMaterial() noexcept
{
    return createMaterial(MaterialDesc{});
}

bool GpuResourceManager::updateMaterial(const MaterialHandle handle, const MaterialDesc& desc) noexcept
{
    MaterialRecord* const record = m_materials.get(handle);
    if (record == nullptr || handle == m_defaultMaterial)
    {
        return false;
    }
    record->desc = desc;
    ++m_materialRevision;
    return true;
}

void GpuResourceManager::release(const MeshHandle handle) noexcept
{
    GpuMesh* const mesh = m_meshes.get(handle);
    if (mesh == nullptr || handle == m_emptyMesh)
    {
        return;
    }
    PendingRelease pending{};
    pending.retireFrame = m_frameIndex + rdg::kMaxFramesInFlight;
    pending.geometry = mesh->geometry;
    m_pendingReleases.pushBack(std::move(pending));
    static_cast<void>(m_meshes.erase(handle));
    ++m_meshRevision;
}

void GpuResourceManager::release(const TextureHandle handle) noexcept
{
    GpuTexture* const texture = m_textures.get(handle);
    if (texture == nullptr || isFallbackTexture(handle))
    {
        return;
    }
    m_bindlessTable.unregisterTexture(handle);
    deferTextureRelease(*texture);
    static_cast<void>(m_textures.erase(handle));
}

void GpuResourceManager::release(const MaterialHandle handle) noexcept
{
    MaterialRecord* const record = m_materials.get(handle);
    if (record == nullptr || handle == m_defaultMaterial)
    {
        return;
    }
    PendingRelease pending{};
    pending.retireFrame = m_frameIndex + rdg::kMaxFramesInFlight;
    pending.materialSlot = record->gpuSlot;
    m_pendingReleases.pushBack(std::move(pending));
    static_cast<void>(m_materials.erase(handle));
    ++m_materialRevision;
}

void GpuResourceManager::advanceFrame() noexcept
{
    ++m_frameIndex;
    m_bindlessTable.advanceFrame();
    for (gp::USize i = 0u; i < m_pendingReleases.size();)
    {
        if (m_pendingReleases[i].retireFrame > m_frameIndex)
        {
            ++i;
            continue;
        }
        m_geometryPool.free(m_pendingReleases[i].geometry);
        if (m_pendingReleases[i].materialSlot != kInvalidMaterialSlot)
        {
            m_freeMaterialSlots.pushBack(m_pendingReleases[i].materialSlot);
        }
        m_pendingReleases[i] = std::move(m_pendingReleases.back());   // Order does not matter: swap-remove.
        m_pendingReleases.popBack();
    }
}

const GpuMesh& GpuResourceManager::getMesh(const MeshHandle handle) const noexcept
{
    const GpuMesh* const mesh = m_meshes.get(handle);
    return (mesh != nullptr && mesh->ready) ? *mesh : *m_meshes.get(m_emptyMesh);
}

rhi::resource::Texture*
    GpuResourceManager::getTexture(const TextureHandle handle, const FallbackTexture fallback) const noexcept
{
    const GpuTexture* texture = m_textures.get(handle);
    if (texture == nullptr || !texture->texture.isValid() || texture->minResidentMip == kInvalidMipIndex)
    {
        texture = m_textures.get(getFallbackTexture(fallback));
    }
    return texture != nullptr ? texture->texture.get() : nullptr;
}

const GpuTexture* GpuResourceManager::getTextureRecord(const TextureHandle handle) const noexcept
{
    return m_textures.get(handle);
}

UInt32 GpuResourceManager::getTextureMinResidentMip(const TextureHandle handle) const noexcept
{
    const GpuTexture* const texture = m_textures.get(handle);
    return (texture != nullptr) ? texture->minResidentMip : kInvalidMipIndex;
}

void GpuResourceManager::setTextureMinResidentMip(const TextureHandle handle, const UInt32 minResidentMip) noexcept
{
    GpuTexture* const texture = m_textures.get(handle);
    if (texture == nullptr || isFallbackTexture(handle) || minResidentMip >= texture->layout.mipCount)
    {
        return;
    }
    if (minResidentMip < texture->minResidentMip)
    {
        texture->minResidentMip = minResidentMip;
        if (texture->texture.isValid())
        {
            updateResidentView(handle, *texture);
        }
    }
}

const MaterialDesc& GpuResourceManager::getMaterial(const MaterialHandle handle) const noexcept
{
    const MaterialRecord* const record = m_materials.get(handle);
    return (record != nullptr) ? record->desc : m_materials.get(m_defaultMaterial)->desc;
}

UInt32 GpuResourceManager::getMaterialIndex(const MaterialHandle handle) const noexcept
{
    const MaterialRecord* const record = m_materials.get(handle);
    return (record != nullptr) ? record->gpuSlot : m_materials.get(m_defaultMaterial)->gpuSlot;
}

UInt32 GpuResourceManager::getMaterialSlotCount() const noexcept
{
    return m_nextMaterialSlot;
}

UInt64 GpuResourceManager::getMeshRevision() const noexcept
{
    return m_meshRevision;
}

UInt64 GpuResourceManager::getMaterialTableRevision() const noexcept
{
    return m_materialRevision + m_bindlessTable.getRevision();
}

GpuMaterial GpuResourceManager::packMaterial(const MaterialDesc& desc) const noexcept
{
    GpuMaterial gpu{};
    gp::memory::copyMemory(gpu.baseColorFactor, desc.baseColorFactor, sizeof(gpu.baseColorFactor));
    gpu.emissiveOcclusion[0] = desc.emissiveFactor[0];
    gpu.emissiveOcclusion[1] = desc.emissiveFactor[1];
    gpu.emissiveOcclusion[2] = desc.emissiveFactor[2];
    gpu.emissiveOcclusion[3] = desc.occlusionStrength;
    gpu.materialParams[0] = desc.metallicFactor;
    gpu.materialParams[1] = desc.roughnessFactor;
    gpu.materialParams[2] = desc.alphaCutoff;
    gpu.materialParams[3] = desc.normalScale;
    gpu.transmissionClearcoat[0] = desc.transmissionFactor;
    gpu.transmissionClearcoat[1] = desc.ior;
    gpu.transmissionClearcoat[2] = desc.clearcoatFactor;
    gpu.transmissionClearcoat[3] = desc.clearcoatRoughnessFactor;

    gpu.textures0[0] = m_bindlessTable.getTextureIndex(desc.baseColorTexture, FallbackTexture::White);
    gpu.textures0[1] = m_bindlessTable.getTextureIndex(desc.metallicRoughnessTexture, FallbackTexture::White);
    gpu.textures0[2] = m_bindlessTable.getTextureIndex(desc.normalTexture, FallbackTexture::FlatNormal);
    gpu.textures0[3] = m_bindlessTable.getTextureIndex(desc.occlusionTexture, FallbackTexture::White);

    gpu.reserved[1] = desc.compiledShader;

    gpu.textures1[0] = m_bindlessTable.getTextureIndex(desc.emissiveTexture, FallbackTexture::White);
    gpu.textures1[1] = m_bindlessTable.getTextureIndex(desc.transmissionTexture, FallbackTexture::White);
    gpu.textures1[2] = m_bindlessTable.getTextureIndex(desc.clearcoatTexture, FallbackTexture::White);
    gpu.textures1[3] = m_bindlessTable.getTextureIndex(desc.clearcoatRoughnessTexture, FallbackTexture::White);

    GpuMaterialFlags flags = GpuMaterialFlags::None;
    if (desc.isDoubleSided)
    {
        flags = flags | GpuMaterialFlags::DoubleSided;
    }
    if (desc.alphaCutoff > 0.0f)
    {
        flags = flags | GpuMaterialFlags::AlphaMasked;
    }
    if (desc.emissiveFactor[0] > 0.0f || desc.emissiveFactor[1] > 0.0f || desc.emissiveFactor[2] > 0.0f)
    {
        flags = flags | GpuMaterialFlags::HasEmissive;
    }
    if (desc.transmissionFactor > 0.0f)
    {
        flags = flags | GpuMaterialFlags::HasTransmission;
    }
    if (desc.clearcoatFactor > 0.0f)
    {
        flags = flags | GpuMaterialFlags::HasClearcoat;
    }

    // Layered BSDF closures (cache line 2): each sets the flag that moves the material to the multi-closure tier.
    gp::memory::copyMemory(gpu.closureSheen, desc.sheenColorFactor, sizeof(desc.sheenColorFactor));
    gpu.closureSheen[3] = desc.sheenRoughnessFactor;
    gpu.closureSpecular[0] = gp::math::clamp(desc.anisotropyStrength, -1.0f, 1.0f);
    gpu.closureSpecular[1] = desc.anisotropyRotation;
    gpu.closureSpecular[2] = desc.secondSpecularRoughness;
    gpu.closureSpecular[3] = gp::math::clamp(desc.secondSpecularWeight, 0.0f, 1.0f);
    gpu.closureThinFilm[0] = gp::math::clamp(desc.thinFilmFactor, 0.0f, 1.0f);
    gpu.closureThinFilm[1] = desc.thinFilmThickness;
    gpu.closureThinFilm[2] = desc.thinFilmIor;
    gpu.closureThinFilm[3] = 0.0f;
    gp::memory::copyMemory(gpu.closureSubsurface, desc.subsurfaceMeanFreePath, sizeof(desc.subsurfaceMeanFreePath));
    gpu.closureSubsurface[3] = static_cast<Float32>(desc.subsurfaceProfileId);
    if (desc.sheenColorFactor[0] > 0.0f || desc.sheenColorFactor[1] > 0.0f || desc.sheenColorFactor[2] > 0.0f)
    {
        flags = flags | GpuMaterialFlags::HasSheen;
    }
    if (gpu.closureSpecular[0] != 0.0f)
    {
        flags = flags | GpuMaterialFlags::HasAnisotropy;
    }
    if (gpu.closureThinFilm[0] > 0.0f && desc.thinFilmThickness > 0.0f)
    {
        flags = flags | GpuMaterialFlags::HasThinFilm;
    }
    if (gpu.closureSpecular[3] > 0.0f)
    {
        flags = flags | GpuMaterialFlags::HasDualSpecular;
    }
    if (desc.subsurfaceMeanFreePath[0] > 0.0f || desc.subsurfaceMeanFreePath[1] > 0.0f ||
        desc.subsurfaceMeanFreePath[2] > 0.0f)
    {
        flags = flags | GpuMaterialFlags::HasSubsurface;
    }

    gpu.textures2AndFlags[0] =
        m_bindlessTable.getTextureIndex(desc.clearcoatNormalTexture, FallbackTexture::FlatNormal);
    gpu.textures2AndFlags[1] = static_cast<UInt32>(flags);
    gpu.textures2AndFlags[2] = 0u;
    gpu.textures2AndFlags[3] = 0u;
    return gpu;
}

void GpuResourceManager::packMaterialParameters(
    GpuMaterial* const materials, const UInt32 count, gp::Vector<UInt32>& outWords
) const noexcept
{
    constexpr UInt32 kWordsPerVector = rendercore::kMaterialParameterVectorBytes / 4u;
    outWords.clear();
    outWords.resize(rendercore::kMaterialCollectionVectorCount * kWordsPerVector);
    for (UInt32 i = 0u; i < rendercore::kMaterialCollectionVectorCount * kWordsPerVector; ++i)
    {
        outWords[i] = std::bit_cast<UInt32>(m_materialCollection[i / kWordsPerVector][i % kWordsPerVector]);
    }

    for (const MaterialRecord& record: m_materials)
    {
        const MaterialShaderDesc* const shader = m_materialShaders.getDesc(record.desc.compiledShader);
        if (materials == nullptr || record.gpuSlot >= count || shader == nullptr)
        {
            continue;
        }

        const UInt32 vectorCount = shader->key.parameterVectorCount;
        const UInt32 base = static_cast<UInt32>(outWords.size());
        materials[record.gpuSlot].reserved[0] = base * 4u;
        outWords.resize(
            base + rendercore::getMaterialParameterBlockBytes(vectorCount, shader->key.textureParameterCount) / 4u
        );

        const UInt64 valueCount = record.desc.compiledVectors.size();
        for (UInt32 i = 0u; i < vectorCount * kWordsPerVector && i < valueCount; ++i)
        {
            outWords[base + i] = std::bit_cast<UInt32>(record.desc.compiledVectors[i]);
        }
        for (const MaterialShaderParameter& parameter: shader->parameters)
        {
            if (parameter.type != MaterialShaderParameterType::Texture)
            {
                continue;
            }
            const TextureHandle texture = parameter.slot < record.desc.compiledTextures.size()
                                              ? record.desc.compiledTextures[parameter.slot]
                                              : TextureHandle{};
            outWords[base + vectorCount * kWordsPerVector + parameter.slot] =
                m_bindlessTable.getTextureIndex(texture, parameter.fallback);
        }
    }
}

bool GpuResourceManager::setMaterialParameter(
    const MaterialHandle handle, const gp::StringView name, const Float32 (&value)[4]
) noexcept
{
    MaterialRecord* const record = m_materials.get(handle);
    const MaterialShaderParameter* const parameter =
        record != nullptr ? m_materialShaders.findParameter(record->desc.compiledShader, name) : nullptr;
    if (parameter == nullptr || parameter->type == MaterialShaderParameterType::Texture)
    {
        return false;
    }

    gp::Vector<Float32>& vectors = record->desc.compiledVectors;
    const UInt32 first = parameter->slot * 4u;
    if (vectors.size() < first + 4u)
    {
        vectors.resize(first + 4u);
    }
    const UInt32 componentCount = parameter->type == MaterialShaderParameterType::Scalar ? 1u : 4u;
    for (UInt32 i = 0u; i < componentCount; ++i)
    {
        vectors[first + i] = value[i];
    }
    ++m_materialRevision;
    return true;
}

bool GpuResourceManager::setMaterialTextureParameter(
    const MaterialHandle handle, const gp::StringView name, const TextureHandle texture
) noexcept
{
    MaterialRecord* const record = m_materials.get(handle);
    const MaterialShaderParameter* const parameter =
        record != nullptr ? m_materialShaders.findParameter(record->desc.compiledShader, name) : nullptr;
    if (parameter == nullptr || parameter->type != MaterialShaderParameterType::Texture)
    {
        return false;
    }

    gp::Vector<TextureHandle>& textures = record->desc.compiledTextures;
    if (textures.size() <= parameter->slot)
    {
        textures.resize(parameter->slot + 1u);
    }
    textures[parameter->slot] = texture;
    ++m_materialRevision;
    return true;
}

bool GpuResourceManager::setMaterialCollectionVector(const UInt32 slot, const Float32 (&value)[4]) noexcept
{
    if (slot >= rendercore::kMaterialCollectionVectorCount)
    {
        return false;
    }

    gp::memory::copyMemory(m_materialCollection[slot], value, sizeof(m_materialCollection[slot]));
    ++m_materialRevision;
    return true;
}

MaterialShaderManager& GpuResourceManager::getMaterialShaders() noexcept
{
    return m_materialShaders;
}

const MaterialShaderManager& GpuResourceManager::getMaterialShaders() const noexcept
{
    return m_materialShaders;
}

UInt32 GpuResourceManager::copyGpuMaterials(GpuMaterial* const outMaterials, const UInt32 maxCount) const noexcept
{
    if (outMaterials == nullptr || maxCount == 0u)
    {
        return 0u;
    }

    const UInt32 count = (m_nextMaterialSlot < maxCount) ? m_nextMaterialSlot : maxCount;
    const GpuMaterial defaultGpu = packMaterial(m_materials.get(m_defaultMaterial)->desc);
    for (UInt32 i = 0u; i < count; ++i)
    {
        outMaterials[i] = defaultGpu;
    }

    for (const MaterialRecord& record: m_materials)
    {
        if (record.gpuSlot < count)
        {
            outMaterials[record.gpuSlot] = packMaterial(record.desc);
        }
    }
    return count;
}

const BindlessTable& GpuResourceManager::getBindlessTable() const noexcept
{
    return m_bindlessTable;
}

UInt32 GpuResourceManager::getTextureBindlessIndex(
    const TextureHandle handle, const FallbackTexture fallback
) const noexcept
{
    return m_bindlessTable.getTextureIndex(handle, fallback);
}

TextureHandle GpuResourceManager::getFallbackTexture(const FallbackTexture fallback) const noexcept
{
    return fallback < FallbackTexture::Count ? m_fallbackTextures[static_cast<UInt32>(fallback)]
                                             : m_fallbackTextures[static_cast<UInt32>(FallbackTexture::White)];
}

MeshHandle GpuResourceManager::getEmptyMesh() const noexcept
{
    return m_emptyMesh;
}

MaterialHandle GpuResourceManager::getDefaultMaterial() const noexcept
{
    return m_defaultMaterial;
}

const GeometryPool& GpuResourceManager::getGeometryPool() const noexcept
{
    return m_geometryPool;
}

GeometryPool& GpuResourceManager::getGeometryPool() noexcept
{
    return m_geometryPool;
}

GeometryPagePool& GpuResourceManager::getPagePool() noexcept
{
    return m_pagePool;
}

const GeometryPagePool& GpuResourceManager::getPagePool() const noexcept
{
    return m_pagePool;
}

void GpuResourceManager::setPageStreamingManager(PageStreamingManager* const manager) noexcept
{
    m_pageStreamingManager = manager;
}

PageStreamingManager* GpuResourceManager::getPageStreamingManager() const noexcept
{
    return m_pageStreamingManager;
}

UInt32 GpuResourceManager::getPendingReleaseCount() const noexcept
{
    return static_cast<UInt32>(m_pendingReleases.size());
}

UInt32 GpuResourceManager::allocateMaterialSlot() noexcept
{
    if (!m_freeMaterialSlots.isEmpty())
    {
        const UInt32 slot = m_freeMaterialSlots.back();
        m_freeMaterialSlots.popBack();
        return slot;
    }
    return m_nextMaterialSlot++;
}

void GpuResourceManager::updateResidentView(const TextureHandle handle, GpuTexture& texture) noexcept
{
    rhi::resource::Texture* const rhiTexture = texture.texture.get();
    const UInt32 residentMipCount = texture.layout.mipCount - texture.minResidentMip;
    const rhi::view::ViewDesc viewDesc =
        rhi::view::ViewDesc::createTextureSRV()
            .setDimensionFromTexture(rhiTexture)
            .setMipRange(static_cast<UInt8>(texture.minResidentMip), static_cast<UInt8>(residentMipCount))
            .asViewDesc();
    rhi::view::ShaderResourceViewRef view =
        rhi::command::getImmediateCommandList().createShaderResourceView(rhiTexture, viewDesc);
    if (!view.isValid())
    {
        return;   // Keep sampling through the previous (coarser, still valid) view.
    }

    if (texture.residentView.isValid())
    {
        PendingRelease pending{};
        pending.retireFrame = m_frameIndex + rdg::kMaxFramesInFlight;
        pending.view = std::move(texture.residentView);
        m_pendingReleases.pushBack(std::move(pending));
    }
    texture.residentView = std::move(view);
    static_cast<void>(m_bindlessTable.registerTexture(handle, texture.residentView.get()));
}

void GpuResourceManager::deferTextureRelease(GpuTexture& texture) noexcept
{
    PendingRelease pending{};
    pending.retireFrame = m_frameIndex + rdg::kMaxFramesInFlight;
    pending.texture = std::move(texture.texture);
    pending.view = std::move(texture.residentView);
    m_pendingReleases.pushBack(std::move(pending));
}

bool GpuResourceManager::isFallbackTexture(const TextureHandle handle) const noexcept
{
    for (const TextureHandle fallback: m_fallbackTextures)
    {
        if (handle == fallback)
        {
            return true;
        }
    }
    return false;
}

}   // namespace gp::renderer
