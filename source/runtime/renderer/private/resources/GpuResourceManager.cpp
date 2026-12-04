// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "resources/GpuResourceManager.hpp"
#include "commands/CommandEnums.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "RDGBase.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "resources/TextureInitializer.hpp"
#include "sync/SyncEnums.hpp"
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
    }

    m_emptyMesh = m_meshes.insert(GpuMesh{});
    m_defaultMaterial = m_materials.insert(MaterialDesc{});
}

GpuResourceManager::~GpuResourceManager() noexcept = default;

MeshHandle GpuResourceManager::createMesh(const MeshUploadDesc& desc) noexcept
{
    if (!isValidMeshUpload(desc))
    {
        return MeshHandle::invalid();
    }

    GpuMesh mesh{};
    mesh.layout = desc.layout;
    if (!m_geometryPool.allocate(desc.layout, mesh.geometry))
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
    if (!isUploaded)
    {
        m_geometryPool.free(mesh.geometry);
        return MeshHandle::invalid();
    }

    mesh.lods.assign(desc.lods.data(), desc.lods.size());
    mesh.sections.assign(desc.sections.data(), desc.sections.size());
    return m_meshes.insert(std::move(mesh));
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
        }
    }
    flushUploads();
    return m_textures.insert(std::move(texture));
}

bool GpuResourceManager::uploadTextureMip(
    const TextureHandle handle, const UInt32 mipIndex, const gp::ConstVectorView<UInt8> bytes
) noexcept
{
    const GpuTexture* const texture = m_textures.get(handle);
    if (texture == nullptr || isFallbackTexture(handle) || mipIndex >= texture->layout.mipCount ||
        bytes.size() != rendercore::computeMipByteSize(texture->layout, mipIndex))
    {
        return false;
    }
    recordMipUpload(texture->texture.get(), texture->layout, mipIndex, bytes);
    flushUploads();
    return true;
}

MaterialHandle GpuResourceManager::createMaterial(const MaterialDesc& desc) noexcept
{
    // shortcut: CPU table only; the 64-byte GPU material table with bindless texture indices lands with RHI-701.
    return m_materials.insert(desc);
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
}

void GpuResourceManager::release(const TextureHandle handle) noexcept
{
    GpuTexture* const texture = m_textures.get(handle);
    if (texture == nullptr || isFallbackTexture(handle))
    {
        return;
    }
    PendingRelease pending{};
    pending.retireFrame = m_frameIndex + rdg::kMaxFramesInFlight;
    pending.texture = std::move(texture->texture);
    m_pendingReleases.pushBack(std::move(pending));
    static_cast<void>(m_textures.erase(handle));
}

void GpuResourceManager::release(const MaterialHandle handle) noexcept
{
    // A material is CPU data read while recording: nothing on the GPU references it yet, so it goes at once.
    if (handle != m_defaultMaterial)
    {
        static_cast<void>(m_materials.erase(handle));
    }
}

void GpuResourceManager::advanceFrame() noexcept
{
    ++m_frameIndex;
    for (gp::USize i = 0u; i < m_pendingReleases.size();)
    {
        if (m_pendingReleases[i].retireFrame > m_frameIndex)
        {
            ++i;
            continue;
        }
        m_geometryPool.free(m_pendingReleases[i].geometry);
        m_pendingReleases[i] = std::move(m_pendingReleases.back());   // Order does not matter: swap-remove.
        m_pendingReleases.popBack();
    }
}

const GpuMesh& GpuResourceManager::getMesh(const MeshHandle handle) const noexcept
{
    const GpuMesh* const mesh = m_meshes.get(handle);
    return mesh != nullptr ? *mesh : *m_meshes.get(m_emptyMesh);
}

rhi::resource::Texture*
    GpuResourceManager::getTexture(const TextureHandle handle, const FallbackTexture fallback) const noexcept
{
    const GpuTexture* texture = m_textures.get(handle);
    if (texture == nullptr)
    {
        texture = m_textures.get(getFallbackTexture(fallback));
    }
    return texture != nullptr ? texture->texture.get() : nullptr;
}

const MaterialDesc& GpuResourceManager::getMaterial(const MaterialHandle handle) const noexcept
{
    const MaterialDesc* const material = m_materials.get(handle);
    return material != nullptr ? *material : *m_materials.get(m_defaultMaterial);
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

UInt32 GpuResourceManager::getPendingReleaseCount() const noexcept
{
    return static_cast<UInt32>(m_pendingReleases.size());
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
