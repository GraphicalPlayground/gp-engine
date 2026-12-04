// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "scene/GpuScene.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "resources/GpuResourceManager.hpp"
#include "resources/Texture.hpp"
#include "scene/RenderScene.hpp"
#include "views/DescriptorHandle.hpp"
#include <cstring>

namespace gp::renderer
{

namespace
{

/// @brief Debug names of the GPU Scene buffers, in `GpuSceneBuffer` order.
constexpr const char* kBufferNames[static_cast<UInt32>(GpuSceneBuffer::Count)] = { "GpuSceneBounds",
                                                                                   "GpuSceneWorldFromLocal",
                                                                                   "GpuScenePrevWorldFromLocal",
                                                                                   "GpuSceneInstanceData",
                                                                                   "GpuSceneMaterials" };

/// @brief Returns the bindless heap slot of `texture`.
/// @param[in] texture Material texture; may be null.
/// @return Heap slot of its default view.
[[nodiscard]] UInt32 getBindlessSlot(const gp::rhi::resource::Texture* const texture) noexcept
{
    // shortcut: a missing texture reads slot 0 (whichever texture owns it); reserve a default slot if that shows.
    if (texture == nullptr)
    {
        return 0u;
    }
    const gp::rhi::view::DescriptorHandle handle = texture->getDefaultBindlessHandle();
    return handle.isValid() ? handle.getIndex() : 0u;
}

/// @brief Copies a row-major affine transform into the GPU row layout.
/// @param[in] matrix Object-to-world transform.
/// @return The same rows.
[[nodiscard]] rendercore::PackedTransform3x4 packTransform(const math::Matrix3x4F& matrix) noexcept
{
    rendercore::PackedTransform3x4 packed{};
    for (UInt32 row = 0u; row < 3u; ++row)
    {
        for (UInt32 column = 0u; column < 4u; ++column)
        {
            packed.rows[row][column] = matrix(row, column);
        }
    }
    return packed;
}

/// @brief Packs the GPU Scene entry of one `RenderScene` instance.
/// @param[in] scene Scene holding the instance.
/// @param[in] index Dense instance index.
/// @param[in] resources Resolves the instance's mesh, material and textures.
/// @param[out] outInstance Entry to fill.
void packInstance(
    const RenderScene& scene, const UInt32 index, const GpuResourceManager& resources, GpuSceneInstance& outInstance
) noexcept
{
    const RenderInstanceData& data = scene.getInstanceData()[index];
    const math::Matrix3x4F& world = scene.getWorldFromLocal()[index];
    const GpuMesh& mesh = resources.getMesh(data.mesh);

    const math::Vector3<Float32> center = world.transformPoint(mesh.layout.bounds.center);
    const math::Vector3<Float32> scale = world.getScale();
    const Float32 maxScale =
        (scale.x > scale.y) ? ((scale.x > scale.z) ? scale.x : scale.z) : ((scale.y > scale.z) ? scale.y : scale.z);
    outInstance.bounds[0] = center.x;
    outInstance.bounds[1] = center.y;
    outInstance.bounds[2] = center.z;
    outInstance.bounds[3] = mesh.layout.bounds.sphereRadius * maxScale;
    outInstance.worldFromLocal = packTransform(world);
    outInstance.prevWorldFromLocal = packTransform(scene.getPrevWorldFromLocal()[index]);

    GpuSceneInstanceData& instanceData = outInstance.instanceData;
    instanceData = GpuSceneInstanceData{};
    instanceData.flags = static_cast<UInt32>(data.flags);
    GpuSceneMaterial& material = outInstance.material;
    material = GpuSceneMaterial{};
    UInt32 materialSlot = 0u;
    const rendercore::MeshStreamTable& streams = mesh.geometry.streamTable;
    if (!mesh.lods.isEmpty() && mesh.lods[0].sectionCount > 0u &&
        streams.indexFormat == rendercore::IndexFormat::UInt32)
    {
        const rendercore::MeshSection& section = mesh.sections[mesh.lods[0].firstSection];
        instanceData.indexCount = section.indexCount;
        instanceData.firstIndex = streams.indexOffset + section.firstIndex;
        instanceData.vertexOffsets[0] = streams.vertexOffsets[static_cast<UInt32>(rendercore::VertexStream::Position)];
        instanceData.vertexOffsets[1] =
            streams.vertexOffsets[static_cast<UInt32>(rendercore::VertexStream::TangentFrame)];
        instanceData.vertexOffsets[2] = streams.vertexOffsets[static_cast<UInt32>(rendercore::VertexStream::UV0)];
        std::memcpy(material.uv0ScaleBias, &section.uv0ScaleBias, sizeof(material.uv0ScaleBias));
        materialSlot = section.materialSlot;
    }

    // A slot outside the table resolves to the default material, like a stale handle.
    const gp::ConstVectorView<MaterialHandle> slots = scene.getMaterialSlots();
    const USize slotIndex = static_cast<USize>(data.materialOffset) + materialSlot;
    const MaterialDesc& desc = resources.getMaterial((slotIndex < slots.size()) ? slots[slotIndex] : MaterialHandle{});
    std::memcpy(material.baseColorFactor, desc.baseColorFactor, sizeof(material.baseColorFactor));
    material.materialParams[0] = desc.metallicFactor;
    material.materialParams[1] = desc.roughnessFactor;
    material.materialParams[2] = desc.alphaCutoff;
    material.materialParams[3] = desc.normalScale;
    material.emissiveOcclusion[0] = desc.emissiveFactor[0];
    material.emissiveOcclusion[1] = desc.emissiveFactor[1];
    material.emissiveOcclusion[2] = desc.emissiveFactor[2];
    material.emissiveOcclusion[3] = desc.occlusionStrength;
    material.textures[0] = getBindlessSlot(resources.getTexture(desc.baseColorTexture, FallbackTexture::White));
    material.textures[1] = getBindlessSlot(resources.getTexture(desc.metallicRoughnessTexture, FallbackTexture::White));
    material.textures[2] = getBindlessSlot(resources.getTexture(desc.normalTexture, FallbackTexture::FlatNormal));
    material.textures[3] = getBindlessSlot(resources.getTexture(desc.occlusionTexture, FallbackTexture::White));
    material.emissiveTexture[0] = getBindlessSlot(resources.getTexture(desc.emissiveTexture, FallbackTexture::White));
}

}   // namespace

bool GpuScene::initialize() noexcept
{
    if (isInitialized())
    {
        return true;
    }
    using gp::rhi::resource::BufferUsageFlags;
    gp::rhi::command::CommandListImmediate& cmdList = gp::rhi::command::getImmediateCommandList();
    for (UInt32 i = 0u; i < static_cast<UInt32>(GpuSceneBuffer::Count); ++i)
    {
        const UInt32 stride = getStride(static_cast<GpuSceneBuffer>(i));
        m_buffers[i] = cmdList.createBuffer(
            gp::rhi::resource::BufferCreateDesc::create(
                kBufferNames[i],
                kCapacity * stride,
                stride,
                BufferUsageFlags::Static | BufferUsageFlags::StructuredBuffer | BufferUsageFlags::ShaderResource |
                    BufferUsageFlags::UnorderedAccess
            )
        );
    }
    constexpr UInt32 kRecordStride = static_cast<UInt32>(sizeof(GpuSceneUploadRecord));
    m_uploadBuffer = cmdList.createBuffer(
        gp::rhi::resource::BufferCreateDesc::create(
            "GpuSceneUpload",
            kCapacity * kRecordStride,
            kRecordStride,
            BufferUsageFlags::Static | BufferUsageFlags::StructuredBuffer | BufferUsageFlags::ShaderResource
        )
    );
    if (!isInitialized())
    {
        release();
        return false;
    }
    m_isNew = true;
    return true;
}

bool GpuScene::consumeIsNew() noexcept
{
    const bool isNew = m_isNew;
    m_isNew = false;
    return isNew;
}

void GpuScene::release() noexcept
{
    for (gp::rhi::resource::BufferRef& buffer: m_buffers)
    {
        buffer.reset();
    }
    m_uploadBuffer.reset();
    m_instances.clear();
    m_dirtyInstances.clearAll();
    m_dirtyInstances.resize(0u);
    m_dirtyCount = 0u;
}

bool GpuScene::isInitialized() const noexcept
{
    for (const gp::rhi::resource::BufferRef& buffer: m_buffers)
    {
        if (!buffer.isValid())
        {
            return false;
        }
    }
    return m_uploadBuffer.isValid();
}

void GpuScene::sync(const RenderScene& scene, const GpuResourceManager& resources) noexcept
{
    const UInt32 count = (scene.getInstanceCount() < kCapacity) ? scene.getInstanceCount() : kCapacity;
    const UInt32 previousCount = getInstanceCount();
    m_instances.resize(count);
    m_dirtyInstances.resize(count);

    GpuSceneInstance packed{};
    for (UInt32 i = 0u; i < count; ++i)
    {
        packInstance(scene, i, resources, packed);
        if (i >= previousCount || std::memcmp(&packed, &m_instances[i], sizeof(GpuSceneInstance)) != 0)
        {
            m_instances[i] = packed;
            m_dirtyInstances.set(i);
        }
    }

    m_dirtyCount = 0u;
    for (gp::USize i = m_dirtyInstances.findFirstSet(); i != gp::BitArray<>::npos;
         i = m_dirtyInstances.findFirstSet(i + 1u))
    {
        ++m_dirtyCount;
    }
}

UInt32 GpuScene::getInstanceCount() const noexcept
{
    return static_cast<UInt32>(m_instances.size());
}

UInt32 GpuScene::getDirtyCount() const noexcept
{
    return m_dirtyCount;
}

void GpuScene::writeUploadRecords(GpuSceneUploadRecord* const outRecords) noexcept
{
    UInt32 record = 0u;
    for (gp::USize i = m_dirtyInstances.findFirstSet(); i != gp::BitArray<>::npos;
         i = m_dirtyInstances.findFirstSet(i + 1u))
    {
        outRecords[record].instanceIndex = static_cast<UInt32>(i);
        outRecords[record].instance = m_instances[i];
        ++record;
    }
    m_dirtyInstances.clearAll();
    m_dirtyCount = 0u;
}

const GpuSceneInstance& GpuScene::getInstance(const UInt32 index) const noexcept
{
    return m_instances[index];
}

gp::rhi::resource::Buffer* GpuScene::getBuffer(const GpuSceneBuffer buffer) const noexcept
{
    return m_buffers[static_cast<UInt32>(buffer)].get();
}

gp::rhi::resource::Buffer* GpuScene::getUploadBuffer() const noexcept
{
    return m_uploadBuffer.get();
}

const char* GpuScene::getName(const GpuSceneBuffer buffer) noexcept
{
    return kBufferNames[static_cast<UInt32>(buffer)];
}

UInt32 GpuScene::getStride(const GpuSceneBuffer buffer) noexcept
{
    switch (buffer)
    {
    case GpuSceneBuffer::Bounds:
        return 16u;
    case GpuSceneBuffer::WorldFromLocal:
    case GpuSceneBuffer::PrevWorldFromLocal:
        return static_cast<UInt32>(sizeof(rendercore::PackedTransform3x4));
    case GpuSceneBuffer::InstanceData:
        return static_cast<UInt32>(sizeof(GpuSceneInstanceData));
    case GpuSceneBuffer::Materials:
        return static_cast<UInt32>(sizeof(GpuSceneMaterial));
    default:
        break;
    }
    return 16u;
}

}   // namespace gp::renderer
