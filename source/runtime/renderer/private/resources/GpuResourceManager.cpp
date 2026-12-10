// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "resources/GpuResourceManager.hpp"
#include "commands/CommandEnums.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "memory/Memory.hpp"
#include "RDGBase.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "resources/TextureInitializer.hpp"
#include "sync/SyncEnums.hpp"
#include "virtualgeometry/ClusterDagTraversal.hpp"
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

/// @brief Returns true if `first + count <= limit`, without overflow.
[[nodiscard]] constexpr bool isRangeInside(const UInt32 first, const UInt32 count, const UInt32 limit) noexcept
{
    return static_cast<UInt64>(first) + count <= limit;
}

/// @brief Checks every size and range of a cooked mesh against its own header (trust boundary).
/// @param[in] desc Mesh to check.
/// @return True if every view matches `desc.layout` and every LOD and section lies inside the mesh.
[[nodiscard]] bool isValidMeshUpload(const MeshUploadDesc& desc) noexcept
{
    const rendercore::MeshLayoutHeader& layout = desc.layout;
    if (layout.vertexCount == 0u || layout.lodCount == 0u ||
        (layout.streams & rendercore::VertexStreamMask::Position) == rendercore::VertexStreamMask::None ||
        (layout.indexFormat != rendercore::IndexFormat::UInt16 &&
         layout.indexFormat != rendercore::IndexFormat::UInt32))
    {
        return false;
    }

    for (UInt32 s = 0u; s < rendercore::kVertexStreamCount; ++s)
    {
        const rendercore::VertexStream stream = static_cast<rendercore::VertexStream>(s);
        const bool isPresent =
            (layout.streams & rendercore::toVertexStreamMask(stream)) != rendercore::VertexStreamMask::None;
        const UInt64 expected =
            isPresent ? static_cast<UInt64>(layout.vertexCount) * rendercore::getVertexStreamStride(stream) : 0u;
        if (desc.vertexStreams[s].size() != expected)
        {
            return false;
        }
    }

    if (desc.indices.size() !=
            static_cast<UInt64>(layout.indexCount) * rendercore::getIndexStride(layout.indexFormat) ||
        desc.lods.size() != layout.lodCount || desc.sections.size() != layout.sectionCount ||
        desc.meshlets.size() != layout.meshletCount || desc.meshletBounds.size() != layout.meshletCount ||
        desc.meshletVertices.size() != layout.meshletVertexCount ||
        desc.meshletTriangles.size() != layout.meshletTriangleByteCount)
    {
        return false;
    }

    // shortcut: index and meshlet remap values are not scanned against their LOD's vertex count; a bad value reads a
    //           neighbor mesh's vertices (still inside the pool buffer). Scan here if cooked files ever come untrusted.
    for (const rendercore::MeshLod& lod: desc.lods)
    {
        if (!isRangeInside(lod.firstVertex, lod.vertexCount, layout.vertexCount) ||
            !isRangeInside(lod.firstIndex, lod.indexCount, layout.indexCount) ||
            !isRangeInside(lod.firstMeshlet, lod.meshletCount, layout.meshletCount) ||
            !isRangeInside(lod.firstSection, lod.sectionCount, layout.sectionCount))
        {
            return false;
        }
    }
    for (const rendercore::MeshSection& section: desc.sections)
    {
        if (!isRangeInside(section.firstIndex, section.indexCount, layout.indexCount) ||
            !isRangeInside(section.firstMeshlet, section.meshletCount, layout.meshletCount))
        {
            return false;
        }
    }

    const bool hasAnyDagField = desc.dagHeader.nodeCount > 0u || desc.dagHeader.groupCount > 0u ||
                                desc.dagHeader.clusterCount > 0u || !desc.dagNodes.isEmpty() ||
                                !desc.dagGroups.isEmpty() || !desc.dagClusters.isEmpty() ||
                                !desc.dagClusterBounds.isEmpty() || !desc.dagClusterSourceGroups.isEmpty() ||
                                !desc.dagClusterVertices.isEmpty() || !desc.dagClusterTriangles.isEmpty();
    if (hasAnyDagField)
    {
        if (desc.dagHeader.nodeCount == 0u || desc.dagHeader.groupCount == 0u || desc.dagHeader.clusterCount == 0u ||
            desc.dagHeader.rootNodeIndex >= desc.dagHeader.nodeCount ||
            desc.dagHeader.rootGroupIndex >= desc.dagHeader.groupCount ||
            desc.dagNodes.size() != desc.dagHeader.nodeCount || desc.dagGroups.size() != desc.dagHeader.groupCount ||
            desc.dagClusters.size() != desc.dagHeader.clusterCount ||
            desc.dagClusterBounds.size() != desc.dagHeader.clusterCount ||
            desc.dagClusterSourceGroups.size() != desc.dagHeader.clusterCount ||
            (!desc.dagClusterPageFixups.isEmpty() && desc.dagClusterPageFixups.size() != desc.dagHeader.clusterCount))
        {
            return false;
        }
    }
    return true;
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

/// @brief Checks a cooked texture's layout and every provided mip size (trust boundary).
/// @param[in] desc Texture to check.
/// @return True if the texture is well formed and supported.
[[nodiscard]] bool isValidTextureUpload(const TextureUploadDesc& desc) noexcept
{
    const rendercore::TextureLayoutHeader& layout = desc.layout;
    // shortcut: 2D textures only; add arrays, cubes and volumes when the cooker emits them (IBL, decals).
    if (layout.dimension != rendercore::TextureDimension::Texture2D || layout.depthOrArraySize != 1u ||
        layout.format == math::PixelFormat::Unknown || !math::isValidPixelFormat(layout.format))
    {
        return false;
    }

    const UInt32 fullMipCount =
        rendercore::computeFullMipCount(layout.dimension, layout.width, layout.height, layout.depthOrArraySize);
    if (layout.mipCount == 0u || layout.mipCount > fullMipCount || desc.mips.size() != layout.mipCount)
    {
        return false;
    }

    for (UInt32 mip = 0u; mip < layout.mipCount; ++mip)
    {
        const gp::USize size = desc.mips[mip].size();
        if (size != 0u && size != rendercore::computeMipByteSize(layout, mip))
        {
            return false;
        }
    }
    return true;
}

/// @brief Records the upload of one tightly packed 2D mip.
/// @param[in] texture Target texture.
/// @param[in] layout Its layout.
/// @param[in] mipIndex Mip to write.
/// @param[in] bytes Mip data, already size-checked.
void recordMipUpload(
    rhi::resource::Texture* const texture,
    const rendercore::TextureLayoutHeader& layout,
    const UInt32 mipIndex,
    const gp::ConstVectorView<UInt8> bytes
) noexcept
{
    const math::PixelFormatInfo& info = math::getPixelFormatInfo(layout.format);
    const UInt32 width = layout.width >> mipIndex > 0u ? layout.width >> mipIndex : 1u;
    const UInt32 height = layout.height >> mipIndex > 0u ? layout.height >> mipIndex : 1u;
    const UInt32 rowPitch = static_cast<UInt32>(info.getBlockCountForWidth(width) * info.blockBytes);
    rhi::command::getImmediateCommandList().updateTexture2D(
        texture, mipIndex, rhi::resource::UpdateTextureRegion2D(0u, 0u, 0, 0, width, height), rowPitch, bytes.data()
    );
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
    if (!isValidMeshUpload(desc))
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
    rhi::resource::TextureCreateFlags flags = rhi::resource::TextureCreateFlags::ShaderResource;
    if ((layout.flags & rendercore::TextureLayoutFlags::SRGB) != rendercore::TextureLayoutFlags::None)
    {
        flags = flags | rhi::resource::TextureCreateFlags::SRGB;
    }
    GpuTexture texture{};
    texture.layout = layout;
    texture.texture = rhi::command::getImmediateCommandList().createTexture(
        rhi::resource::TextureCreateDesc::create2D(
            desc.debugName, static_cast<Int32>(layout.width), static_cast<Int32>(layout.height), layout.format
        )
            .setNumMips(layout.mipCount)
            .setFlags(flags)
            .setInitialState(rhi::sync::ResourceAccess::SRVGraphics)
    );
    if (!texture.texture.isValid())
    {
        return TextureHandle::invalid();
    }

    // shortcut: mips not provided yet hold undefined texels until streamed in; clamp `MinLod` to the first resident
    //           mip once streaming lands.
    for (UInt32 mip = 0u; mip < layout.mipCount; ++mip)
    {
        if (desc.mips[mip].size() != 0u)
        {
            recordMipUpload(texture.texture.get(), layout, mip, desc.mips[mip]);
            if (mip < texture.minResidentMip)
            {
                texture.minResidentMip = mip;
            }
        }
    }
    flushUploads();
    rhi::resource::Texture* const rawTexture = texture.texture.get();
    const bool isResident = (texture.minResidentMip != kInvalidMipIndex);
    const TextureHandle handle = m_textures.insert(std::move(texture));
    if (handle.isValid() && isResident)
    {
        static_cast<void>(m_bindlessTable.registerTexture(handle, rawTexture));
    }
    return handle;
}

bool GpuResourceManager::uploadTextureMip(
    const TextureHandle handle, const UInt32 mipIndex, const gp::ConstVectorView<UInt8> bytes
) noexcept
{
    GpuTexture* const texture = m_textures.get(handle);
    if (texture == nullptr || isFallbackTexture(handle) || mipIndex >= texture->layout.mipCount ||
        bytes.size() != rendercore::computeMipByteSize(texture->layout, mipIndex))
    {
        return false;
    }
    recordMipUpload(texture->texture.get(), texture->layout, mipIndex, bytes);
    flushUploads();
    if (mipIndex < texture->minResidentMip)
    {
        texture->minResidentMip = mipIndex;
    }
    if (!m_bindlessTable.isRegistered(handle))
    {
        static_cast<void>(m_bindlessTable.registerTexture(handle, texture->texture.get()));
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
    if (mesh == nullptr || handle == m_emptyMesh || !isValidMeshUpload(desc))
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
    }
    else
    {
        mesh->dagRootNodeIndex = kInvalidDagNodeIndex;
        mesh->dagNodeCount = 0u;
        mesh->dagGroupCount = 0u;
        mesh->dagClusterOffset = rendercore::kInvalidStreamOffset;
        mesh->dagClusterCount = 0u;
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
    rhi::resource::TextureCreateFlags flags = rhi::resource::TextureCreateFlags::ShaderResource;
    if ((layout.flags & rendercore::TextureLayoutFlags::SRGB) != rendercore::TextureLayoutFlags::None)
    {
        flags = flags | rhi::resource::TextureCreateFlags::SRGB;
    }

    rhi::resource::TextureRef rhiTexture = rhi::command::getImmediateCommandList().createTexture(
        rhi::resource::TextureCreateDesc::create2D(
            desc.debugName, static_cast<Int32>(layout.width), static_cast<Int32>(layout.height), layout.format
        )
            .setNumMips(layout.mipCount)
            .setFlags(flags)
            .setInitialState(rhi::sync::ResourceAccess::SRVGraphics)
    );
    if (!rhiTexture.isValid())
    {
        return kInvalidUploadTicket;
    }

    if (texture->texture.isValid())
    {
        m_bindlessTable.unregisterTexture(handle);
        PendingRelease pending{};
        pending.retireFrame = m_frameIndex + rdg::kMaxFramesInFlight;
        pending.texture = std::move(texture->texture);
        m_pendingReleases.pushBack(std::move(pending));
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
    PendingRelease pending{};
    pending.retireFrame = m_frameIndex + rdg::kMaxFramesInFlight;
    pending.texture = std::move(texture->texture);
    m_pendingReleases.pushBack(std::move(pending));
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
        if (!m_bindlessTable.isRegistered(handle) && texture->texture.isValid())
        {
            static_cast<void>(m_bindlessTable.registerTexture(handle, texture->texture.get()));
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

    gpu.textures2AndFlags[0] =
        m_bindlessTable.getTextureIndex(desc.clearcoatNormalTexture, FallbackTexture::FlatNormal);
    gpu.textures2AndFlags[1] = static_cast<UInt32>(flags);
    gpu.textures2AndFlags[2] = 0u;
    gpu.textures2AndFlags[3] = 0u;
    return gpu;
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
