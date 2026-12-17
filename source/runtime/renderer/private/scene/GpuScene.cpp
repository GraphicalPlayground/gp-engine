// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "scene/GpuScene.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "maths/base/Arithmetic.hpp"
#include "memory/Memory.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "resources/GpuResourceManager.hpp"
#include "resources/GpuTlsfCopyPass.hpp"
#include "scene/GpuMatrixPacking.hpp"
#include "scene/RenderScene.hpp"
#include "skinning/SkinningSceneExtension.hpp"
#include <cmath>   // IWYU pragma: keep

namespace gp::renderer
{

namespace
{

/// @brief Debug names of the GPU Scene buffers, in `GpuSceneBuffer` order.
constexpr const char* kBufferNames[static_cast<UInt32>(GpuSceneBuffer::Count)] = { "GpuSceneBounds",
                                                                                   "GpuSceneWorldFromLocal",
                                                                                   "GpuSceneInstanceData" };

static_assert(
    sizeof(rendercore::PackedTransform3x4) ==
        rendercore::kInstancePayloadPrevTransformSize * sizeof(GpuSceneInstancePayloadElement),
    "The HasPrevTransform payload block is one PackedTransform3x4."
);

/// @brief Returns the number of LOD-0 draw sections emitted for one `RenderScene` instance (always at least `1`).
/// @param[in] scene Source render scene.
/// @param[in] instanceIndex Dense `RenderScene` instance index.
/// @param[in] resources Resource manager resolving the instance's mesh.
/// @return Number of GPU draw slots (`>= 1`).
[[nodiscard]] UInt32 getInstanceSectionCount(
    const RenderScene& scene, const UInt32 instanceIndex, const GpuResourceManager& resources
) noexcept
{
    const RenderInstanceData& data = scene.getInstanceData()[instanceIndex];
    const GpuMesh& mesh = resources.getMesh(data.mesh);
    const rendercore::MeshStreamTable& streams = mesh.geometry.streamTable;
    if (!mesh.lods.isEmpty() && mesh.lods[0].sectionCount > 0u &&
        streams.indexFormat == rendercore::IndexFormat::UInt32)
    {
        return mesh.lods[0].sectionCount;
    }
    return 1u;
}

/// @brief Packs one `(instanceIndex, localSectionIndex)` draw entry of `scene`.
/// @param[in] scene Scene holding the instance.
/// @param[in] instanceIndex Dense `RenderScene` instance index.
/// @param[in] localSectionIndex Zero-based section index within LOD 0.
/// @param[in] resources Resolves the instance's mesh and material table index.
/// @param[in] materialCapacity Current material table capacity for bounds clamping.
/// @param[in] skinned Posed skinned copy of the instance (`SkinningSceneExtension`), or null for its mesh streams.
/// @param[out] outDraw Entry to fill.
void packInstanceSection(
    const RenderScene& scene,
    const UInt32 instanceIndex,
    const UInt32 localSectionIndex,
    const GpuResourceManager& resources,
    const UInt32 materialCapacity,
    const SkinnedInstance* const skinned,
    GpuSceneInstance& outDraw,
    const UInt32 requestedLodIndex = 0u
) noexcept
{
    const RenderInstanceData& data = scene.getInstanceData()[instanceIndex];
    const math::Matrix3x4F& world = scene.getWorldFromLocal()[instanceIndex];
    const GpuMesh& mesh = resources.getMesh(data.mesh);

    // A posed instance culls with the box of its mesh under every bone, not the bind pose.
    const math::Vector3<Float32>& localCenter = (skinned != nullptr) ? skinned->localCenter : mesh.layout.bounds.center;
    const Float32 localRadius = (skinned != nullptr) ? gp::math::sqrt(
                                                           skinned->localExtent.x * skinned->localExtent.x +
                                                           skinned->localExtent.y * skinned->localExtent.y +
                                                           skinned->localExtent.z * skinned->localExtent.z
                                                       )
                                                     : mesh.layout.bounds.sphereRadius;
    const math::Vector3<Float32> center = world.transformPoint(localCenter);
    const math::Vector3<Float32> scale = world.getScale();
    const Float32 maxScale =
        (scale.x > scale.y) ? ((scale.x > scale.z) ? scale.x : scale.z) : ((scale.y > scale.z) ? scale.y : scale.z);
    outDraw.bounds[0] = center.x;
    outDraw.bounds[1] = center.y;
    outDraw.bounds[2] = center.z;
    outDraw.bounds[3] = localRadius * maxScale;
    outDraw.worldFromLocal = rendercore::toPackedTransform(world);

    GpuSceneInstanceData& instanceData = outDraw.instanceData;
    instanceData = GpuSceneInstanceData{};
    instanceData.flags = static_cast<UInt32>(data.flags);
    UInt32 materialSlot = 0u;
    const rendercore::MeshStreamTable& streams = mesh.geometry.streamTable;
    if (!mesh.lods.isEmpty() && streams.indexFormat == rendercore::IndexFormat::UInt32)
    {
        UInt32 lodIndex = (requestedLodIndex < mesh.lods.size()) ? requestedLodIndex : 0u;
        if (localSectionIndex >= mesh.lods[lodIndex].sectionCount)
        {
            lodIndex = 0u;
        }
        // Encode active LOD index in bits [8..11] of `instanceData.flags` for `ClusterCull.hlsl` & LOD visualization.
        instanceData.flags = (instanceData.flags & ~0xF00u) | ((lodIndex & 0xFu) << 8u);
        const rendercore::MeshLod& lod = mesh.lods[lodIndex];
        if (localSectionIndex < lod.sectionCount)
        {
            const rendercore::MeshSection& section = mesh.sections[lod.firstSection + localSectionIndex];
            instanceData.indexCount = section.indexCount;
            instanceData.firstIndex = streams.indexOffset + section.firstIndex;
            // A skinned copy mirrors the mesh's whole vertex range, so every LOD keeps its `firstVertex`.
            const UInt32 posBase = (skinned != nullptr)
                                       ? skinned->positionBase
                                       : streams.vertexOffsets[static_cast<UInt32>(rendercore::VertexStream::Position)];
            const UInt32 tanBase =
                (skinned != nullptr)
                    ? skinned->tangentFrameBase
                    : streams.vertexOffsets[static_cast<UInt32>(rendercore::VertexStream::TangentFrame)];
            const UInt32 uv0Base = streams.vertexOffsets[static_cast<UInt32>(rendercore::VertexStream::UV0)];
            instanceData.vertexOffsets[0] =
                (posBase != rendercore::kInvalidStreamOffset) ? (posBase + lod.firstVertex) : posBase;
            instanceData.vertexOffsets[1] =
                (tanBase != rendercore::kInvalidStreamOffset) ? (tanBase + lod.firstVertex) : tanBase;
            instanceData.vertexOffsets[2] =
                (uv0Base != rendercore::kInvalidStreamOffset) ? (uv0Base + lod.firstVertex) : uv0Base;
            gp::memory::copyMemory(instanceData.uv0ScaleBias, &section.uv0ScaleBias, sizeof(instanceData.uv0ScaleBias));
            if (section.meshletCount > 0u && streams.meshletOffset != rendercore::kInvalidStreamOffset)
            {
                instanceData.meshletRange[0] = streams.meshletOffset + section.firstMeshlet;
                instanceData.meshletRange[1] = section.meshletCount;
                instanceData.meshletRange[2] = (streams.meshletVertexOffset != rendercore::kInvalidStreamOffset)
                                                   ? streams.meshletVertexOffset
                                                   : 0u;
                instanceData.meshletRange[3] = (streams.meshletTriangleOffset != rendercore::kInvalidStreamOffset)
                                                   ? streams.meshletTriangleOffset
                                                   : 0u;
            }
            materialSlot = section.materialSlot;
        }
    }

    // A slot outside the table resolves to the default material (slot 0), like a stale handle.
    const gp::ConstVectorView<MaterialHandle> slots = scene.getMaterialSlots();
    const USize slotIndex = static_cast<USize>(data.materialOffset) + materialSlot;
    const MaterialHandle materialHandle = (slotIndex < slots.size()) ? slots[slotIndex] : MaterialHandle{};
    const UInt32 gpuMaterialIndex = resources.getMaterialIndex(materialHandle);
    instanceData.materialIndex = (gpuMaterialIndex < materialCapacity) ? gpuMaterialIndex : 0u;
}

/// @brief Computes the smallest doubled capacity `>= required` starting from `current`.
[[nodiscard]] constexpr UInt32 computeGrownCapacity(const UInt32 current, const UInt32 required) noexcept
{
    UInt32 grown = (current > 0u) ? current : 1u;
    while (grown < required)
    {
        grown *= 2u;
    }
    return grown;
}

}   // namespace

bool GpuScene::allocateInstanceBuffers(const UInt32 capacity) noexcept
{
    using gp::rhi::resource::BufferUsageFlags;
    gp::rhi::command::CommandListImmediate& cmdList = gp::rhi::command::getImmediateCommandList();

    gp::rhi::resource::BufferRef nextBuffers[static_cast<UInt32>(GpuSceneBuffer::Count)]{};
    for (UInt32 i = 0u; i < static_cast<UInt32>(GpuSceneBuffer::Count); ++i)
    {
        const UInt32 stride = getStride(static_cast<GpuSceneBuffer>(i));
        nextBuffers[i] = cmdList.createBuffer(
            gp::rhi::resource::BufferCreateDesc::create(
                kBufferNames[i],
                capacity * stride,
                stride,
                BufferUsageFlags::Static | BufferUsageFlags::StructuredBuffer | BufferUsageFlags::ShaderResource |
                    BufferUsageFlags::UnorderedAccess
            )
        );
        if (!nextBuffers[i].isValid())
        {
            return false;
        }
    }

    constexpr UInt32 kRecordStride = static_cast<UInt32>(sizeof(GpuSceneUploadRecord));
    gp::rhi::resource::BufferRef nextUpload = cmdList.createBuffer(
        gp::rhi::resource::BufferCreateDesc::create(
            "GpuSceneUpload",
            capacity * kRecordStride,
            kRecordStride,
            BufferUsageFlags::Static | BufferUsageFlags::StructuredBuffer | BufferUsageFlags::ShaderResource
        )
    );
    if (!nextUpload.isValid())
    {
        return false;
    }

    // Grow by copy: the replaced buffers hold every live slot the GPU already has. A copy still pending reads older
    // buffers that remain the only source of that data, so those stay and the never-filled ones are dropped.
    const UInt32 liveSlots = static_cast<UInt32>(m_instances.size());
    if (m_growCopySlotCount == 0u && liveSlots > 0u && m_buffers[0].isValid())
    {
        for (UInt32 i = 0u; i < static_cast<UInt32>(GpuSceneBuffer::Count); ++i)
        {
            m_growCopySources[i] = std::move(m_buffers[i]);
        }
        m_growCopySlotCount = (liveSlots < m_capacity) ? liveSlots : m_capacity;
    }
    for (UInt32 i = 0u; i < static_cast<UInt32>(GpuSceneBuffer::Count); ++i)
    {
        m_buffers[i] = std::move(nextBuffers[i]);
    }
    m_uploadBuffer = std::move(nextUpload);
    m_isNew = true;
    return true;
}

bool GpuScene::allocateMaterialTableBuffer(const UInt32 capacity) noexcept
{
    using gp::rhi::resource::BufferUsageFlags;
    gp::rhi::command::CommandListImmediate& cmdList = gp::rhi::command::getImmediateCommandList();

    constexpr UInt32 kMaterialStride = static_cast<UInt32>(sizeof(GpuMaterial));
    gp::rhi::resource::BufferRef nextMaterialTable = cmdList.createBuffer(
        gp::rhi::resource::BufferCreateDesc::create(
            "GpuMaterialTable",
            capacity * kMaterialStride,
            kMaterialStride,
            BufferUsageFlags::Static | BufferUsageFlags::StructuredBuffer | BufferUsageFlags::ShaderResource
        )
    );
    if (!nextMaterialTable.isValid())
    {
        return false;
    }

    m_materialTableBuffer = std::move(nextMaterialTable);
    m_isMaterialTableNew = true;
    return true;
}

bool GpuScene::allocateDagInstanceBuffer(const UInt32 capacity) noexcept
{
    using gp::rhi::resource::BufferUsageFlags;
    gp::rhi::command::CommandListImmediate& cmdList = gp::rhi::command::getImmediateCommandList();

    constexpr UInt32 kDagRecordStride = static_cast<UInt32>(sizeof(rendercore::ClusterDagInstanceRecord));
    gp::rhi::resource::BufferRef nextDagBuffer = cmdList.createBuffer(
        gp::rhi::resource::BufferCreateDesc::create(
            "GpuSceneDagInstances",
            capacity * kDagRecordStride,
            kDagRecordStride,
            BufferUsageFlags::Static | BufferUsageFlags::StructuredBuffer | BufferUsageFlags::ShaderResource
        )
    );
    if (!nextDagBuffer.isValid())
    {
        return false;
    }

    m_dagInstanceBuffer = std::move(nextDagBuffer);
    m_isDagInstanceBufferNew = true;
    return true;
}

bool GpuScene::allocatePayloadBuffers() noexcept
{
    using gp::rhi::resource::BufferUsageFlags;
    constexpr UInt32 kElementStride = static_cast<UInt32>(sizeof(GpuSceneInstancePayloadElement));
    if (!m_payloadStore.initialize(
            "GpuSceneInstancePayload",
            kElementStride,
            BufferUsageFlags::Static | BufferUsageFlags::StructuredBuffer | BufferUsageFlags::ShaderResource |
                BufferUsageFlags::UnorderedAccess,
            m_payloadCapacity * kElementStride,
            kMaxPayloadCapacity * kElementStride
        ))
    {
        return false;
    }
    // Sparse backing reserves the whole range up front: the allocator can use all of it, memory follows the extent.
    if (m_payloadStore.isSparse())
    {
        static_cast<void>(growPayload(kMaxPayloadCapacity));
    }
    m_payloadUploadBuffer.reset();
    return ensurePayloadUploadCapacity(m_payloadUploadCapacity);
}

bool GpuScene::ensurePayloadUploadCapacity(const UInt32 requiredSize) noexcept
{
    if (m_payloadUploadBuffer.isValid() && requiredSize <= m_payloadUploadCapacity)
    {
        return true;
    }
    using gp::rhi::resource::BufferUsageFlags;
    constexpr UInt32 kElementStride = static_cast<UInt32>(sizeof(GpuSceneInstancePayloadElement));
    const UInt32 capacity = m_payloadUploadBuffer.isValid()
                                ? computeGrownCapacity(m_payloadUploadCapacity * 2u, requiredSize)
                                : computeGrownCapacity(m_payloadUploadCapacity, requiredSize);
    // Rewritten whole every frame, so growth needs no copy.
    gp::rhi::resource::BufferRef nextUpload = gp::rhi::command::getImmediateCommandList().createBuffer(
        gp::rhi::resource::BufferCreateDesc::create(
            "GpuSceneInstancePayloadUpload",
            capacity * kElementStride,
            kElementStride,
            BufferUsageFlags::Static | BufferUsageFlags::StructuredBuffer | BufferUsageFlags::ShaderResource
        )
    );
    if (!nextUpload.isValid())
    {
        return false;
    }
    m_payloadUploadBuffer = std::move(nextUpload);
    m_payloadUploadCapacity = capacity;
    return true;
}

GpuTlsfHandle GpuScene::allocatePayload(const UInt32 size) noexcept
{
    constexpr UInt32 kElementStride = static_cast<UInt32>(sizeof(GpuSceneInstancePayloadElement));
    const GpuTlsfHandle handle = m_payloadAllocator->allocate(size * kElementStride);
    if (handle != kInvalidGpuTlsfHandle)
    {
        return handle;
    }
    // A fragmented allocator can fail with enough total space, hence at least one doubling; live slices stay put.
    if (!growPayload(computeGrownCapacity(m_payloadCapacity * 2u, m_allocatedPayloadSize + size)))
    {
        return kInvalidGpuTlsfHandle;
    }
    return m_payloadAllocator->allocate(size * kElementStride);
}

bool GpuScene::growPayload(const UInt32 newCapacity) noexcept
{
    const UInt32 capacity = (newCapacity < kMaxPayloadCapacity) ? newCapacity : kMaxPayloadCapacity;
    if (capacity <= m_payloadCapacity)
    {
        return false;
    }
    if (m_payloadAllocator != nullptr)
    {
        m_payloadAllocator->grow(capacity * static_cast<UInt32>(sizeof(GpuSceneInstancePayloadElement)));
    }
    m_payload.resize(capacity);
    m_payloadCapacity = capacity;
    return true;
}

void GpuScene::resizePayloadSlots(const UInt32 drawCount) noexcept
{
    for (UInt32 i = drawCount; i < static_cast<UInt32>(m_payloadSlots.size()); ++i)
    {
        if (m_payloadSlots[i].size > 0u)
        {
            m_payloadAllocator->free(m_payloadSlots[i].handle);
            m_allocatedPayloadSize -= m_payloadSlots[i].size;
        }
    }
    m_payloadSlots.resize(drawCount);
}

bool GpuScene::assignPayload(
    const UInt32 drawSlot,
    const rendercore::PackedTransform3x4& prevWorldFromLocal,
    const SkinnedInstance* const skinned,
    GpuSceneInstance& inOutPacked
) noexcept
{
    // Only motion this frame needs a previous transform; a draw at rest reads `worldFromLocal` instead.
    const bool hasMoved =
        gp::memory::compareMemory(&prevWorldFromLocal, &inOutPacked.worldFromLocal, sizeof(prevWorldFromLocal)) != 0;
    UInt32 flags = hasMoved ? static_cast<UInt32>(rendercore::InstancePayloadFlags::HasPrevTransform) : 0u;
    // A posed instance carries its skinned box (replaces every cooked cluster sphere) and the distance to its
    // previous pose in the position stream (velocity).
    flags |= (skinned != nullptr) ? static_cast<UInt32>(rendercore::InstancePayloadFlags::HasLocalBounds) |
                                        static_cast<UInt32>(rendercore::InstancePayloadFlags::HasSkinningOffset)
                                  : 0u;
    const UInt32 size = rendercore::computeInstancePayloadSize(flags);

    PayloadSlot& slot = m_payloadSlots[drawSlot];
    if (slot.size != size)
    {
        if (slot.size > 0u)
        {
            m_payloadAllocator->free(slot.handle);
            m_allocatedPayloadSize -= slot.size;
        }
        slot = PayloadSlot{};
        if (size > 0u)
        {
            const GpuTlsfHandle handle = allocatePayload(size);
            if (handle != kInvalidGpuTlsfHandle)
            {
                slot = PayloadSlot{ handle, size };
                m_allocatedPayloadSize += size;
            }
        }
    }

    rendercore::InstancePayloadHeader& header = inOutPacked.instanceData.payload;
    header = rendercore::InstancePayloadHeader{};
    if (slot.size == 0u)
    {
        // At rest, or the payload could not grow: no slice, so the readers fall back to zero object motion.
        return false;
    }
    header.payloadOffset =
        m_payloadAllocator->getOffset(slot.handle) / static_cast<UInt32>(sizeof(GpuSceneInstancePayloadElement));
    header.payloadFlags = flags;
    header.lastUpdateFrame = m_frameIndex;

    const rendercore::InstancePayloadOffsets offsets = rendercore::getInstancePayloadOffsets(header);
    bool hasChanged = false;
    const auto writeBlock = [this,
                             &hasChanged](const UInt32 offset, const void* const source, const USize bytes) -> void
    {
        GpuSceneInstancePayloadElement* const block = &m_payload[offset];
        hasChanged = hasChanged || gp::memory::compareMemory(block, source, bytes) != 0;
        gp::memory::copyMemory(block, source, bytes);
    };
    if (hasMoved)
    {
        writeBlock(offsets.prevTransform, &prevWorldFromLocal, sizeof(prevWorldFromLocal));
    }
    if (skinned != nullptr)
    {
        const Float32 bounds[8] = { skinned->localCenter.x, skinned->localCenter.y, skinned->localCenter.z, 0.0f,
                                    skinned->localExtent.x, skinned->localExtent.y, skinned->localExtent.z, 0.0f };
        writeBlock(offsets.localBounds, bounds, sizeof(bounds));
        const UInt32 skinningOffset[4] = { skinned->previousPoseOffset, 0u, 0u, 0u };
        writeBlock(offsets.skinningOffset, skinningOffset, sizeof(skinningOffset));
    }
    return hasChanged;
}

void GpuScene::recountDirty() noexcept
{
    m_dirtyCount = 0u;
    m_dirtyPayloadSize = 0u;
    for (gp::USize i = m_dirtyInstances.findFirstSet(); i != gp::BitArray<>::npos;
         i = m_dirtyInstances.findFirstSet(i + 1u))
    {
        ++m_dirtyCount;
        if (i < m_headerOnlyInstances.size() && m_headerOnlyInstances[i])
        {
            continue;
        }
        const rendercore::InstancePayloadHeader header =
            rendercore::applyUploadHeaderClamping(m_instances[i].instanceData.payload, m_payloadCapacity);
        m_dirtyPayloadSize += rendercore::computeInstancePayloadSize(header.payloadFlags);
    }
    // The upload buffer only has to hold this frame's dirty slices.
    if (m_payloadUploadBuffer.isValid() && !ensurePayloadUploadCapacity(m_dirtyPayloadSize))
    {
        GP_LOG_ERROR(LogRenderer, "GpuScene: payload upload buffer could not grow to {} float4s.", m_dirtyPayloadSize);
    }
}

bool GpuScene::ensureInstanceCapacity(const UInt32 requiredDraws) noexcept
{
    if (requiredDraws <= m_capacity)
    {
        return false;
    }

    const UInt32 newCapacity = computeGrownCapacity(m_capacity, requiredDraws);
    if (isInitialized())
    {
        if (!allocateInstanceBuffers(newCapacity))
        {
            return false;
        }
    }
    m_capacity = newCapacity;
    return true;
}

void GpuScene::ensureMaterialCapacity(const UInt32 requiredMaterials) noexcept
{
    if (requiredMaterials <= m_materialCapacity)
    {
        return;
    }

    const UInt32 newCapacity = computeGrownCapacity(m_materialCapacity, requiredMaterials);
    if (isInitialized())
    {
        if (!allocateMaterialTableBuffer(newCapacity))
        {
            return;
        }
    }
    m_materialCapacity = newCapacity;
    m_hasDirtyMaterials = true;
}

void GpuScene::ensureDagInstanceCapacity(const UInt32 requiredInstances) noexcept
{
    if (requiredInstances <= m_dagInstanceCapacity)
    {
        return;
    }

    const UInt32 newCapacity = computeGrownCapacity(m_dagInstanceCapacity, requiredInstances);
    if (isInitialized())
    {
        if (!allocateDagInstanceBuffer(newCapacity))
        {
            return;
        }
    }
    m_dagInstanceCapacity = newCapacity;
    m_hasDirtyDagInstances = true;
}

void GpuScene::rebuildDagInstances(const RenderScene& scene, const GpuResourceManager& resources) noexcept
{
    m_dagInstancesScratch.clear();
    const UInt32 sceneInstanceCount = scene.getInstanceCount();
    UInt32 renderableInstanceCount = 0u;
    UInt32 dagRenderableCount = 0u;

    for (UInt32 inst = 0u; inst < sceneInstanceCount; ++inst)
    {
        if (inst >= m_instanceDrawRanges.size())
        {
            continue;
        }
        const UInt32 firstDraw = m_instanceDrawRanges[inst].firstDraw;
        if (firstDraw >= m_instances.size())
        {
            continue;
        }

        const RenderInstanceData& data = scene.getInstanceData()[inst];
        const GpuMesh& mesh = resources.getMesh(data.mesh);
        const bool isRenderable = m_instances[firstDraw].instanceData.indexCount >= 3u;
        if (isRenderable)
        {
            ++renderableInstanceCount;
        }
        if (!mesh.hasClusterDag())
        {
            continue;
        }
        if (isRenderable)
        {
            ++dagRenderableCount;
        }

        rendercore::ClusterDagInstanceRecord record{};
        record.instanceIndex = firstDraw;
        record.rootNodeIndex = mesh.dagRootNodeIndex;
        record.materialIndex = m_instances[firstDraw].instanceData.materialIndex;
        record.reserved = m_instanceDrawRanges[inst].sectionCount;
        m_dagInstancesScratch.pushBack(record);
    }

    m_allRenderableHaveDag = (renderableInstanceCount > 0u) && (dagRenderableCount == renderableInstanceCount);

    const UInt32 dagCount = static_cast<UInt32>(m_dagInstancesScratch.size());
    ensureDagInstanceCapacity(dagCount);
    const bool changed = (dagCount != static_cast<UInt32>(m_dagInstances.size())) ||
                         (dagCount > 0u && gp::memory::compareMemory(
                                               m_dagInstancesScratch.data(),
                                               m_dagInstances.data(),
                                               dagCount * sizeof(rendercore::ClusterDagInstanceRecord)
                                           ) != 0);
    if (changed)
    {
        m_dagInstances.assign(m_dagInstancesScratch.data(), m_dagInstancesScratch.size());
        m_hasDirtyDagInstances = true;
    }
}

bool GpuScene::initialize() noexcept
{
    if (isInitialized())
    {
        return true;
    }
    if (!allocateInstanceBuffers(m_capacity) || !allocateMaterialTableBuffer(m_materialCapacity) ||
        !allocateMaterialParameterBuffer(m_materialParameterCapacity) ||
        !allocateDagInstanceBuffer(m_dagInstanceCapacity) || !allocatePayloadBuffers())
    {
        release();
        return false;
    }
    return true;
}

UInt32 GpuScene::getPendingGrowCopySlotCount() const noexcept
{
    return m_growCopySlotCount;
}

gp::rhi::resource::Buffer* GpuScene::getGrowCopySource(const GpuSceneBuffer buffer) const noexcept
{
    return m_growCopySources[static_cast<UInt32>(buffer)].get();
}

void GpuScene::completeGrowCopy() noexcept
{
    m_growCopySlotCount = 0u;
}

bool GpuScene::consumeIsNew() noexcept
{
    const bool isNew = m_isNew;
    m_isNew = false;
    return isNew;
}

bool GpuScene::consumeIsMaterialTableNew() noexcept
{
    const bool isNew = m_isMaterialTableNew;
    m_isMaterialTableNew = false;
    return isNew;
}

bool GpuScene::consumeIsDagInstanceBufferNew() noexcept
{
    const bool isNew = m_isDagInstanceBufferNew;
    m_isDagInstanceBufferNew = false;
    return isNew;
}

void GpuScene::release() noexcept
{
    for (gp::rhi::resource::BufferRef& buffer: m_buffers)
    {
        buffer.reset();
    }
    m_uploadBuffer.reset();
    for (gp::rhi::resource::BufferRef& source: m_growCopySources)
    {
        source.reset();
    }
    m_growCopySlotCount = 0u;
    m_materialTableBuffer.reset();
    m_materialParameterBuffer.reset();
    m_materialParameterWords.clear();
    m_dagInstanceBuffer.reset();
    m_payloadStore.release();
    m_payloadUploadBuffer.reset();
    m_payloadUploadCapacity = kInitialPayloadCapacity;
    m_payloadAllocator.reset();
    m_payloadSlots.clear();
    m_payload.clear();
    m_headerOnlyInstances.resize(0u);
    m_payloadMoves.clear();
    m_payloadCopyPlan = GpuTlsfCopyPlan{};
    m_payloadExtentBeforeCompaction = 0u;
    m_payloadStats = GpuScenePayloadStats{};
    m_payloadCapacity = kInitialPayloadCapacity;
    m_allocatedPayloadSize = 0u;
    m_dirtyPayloadSize = 0u;
    m_frameIndex = 0u;
    m_capacity = kInitialCapacity;
    m_materialCapacity = kInitialMaterialCapacity;
    m_dagInstanceCapacity = kInitialCapacity;
    m_instances.clear();
    m_instanceDrawRanges.clear();
    m_dagInstances.clear();
    m_dagInstancesScratch.clear();
    m_dirtyRangesScratch.clear();
    m_dirtyBoundsRecords.clear();
    m_dirtyInstances.clearAll();
    m_dirtyInstances.resize(0u);
    m_dirtyCount = 0u;
    m_lastSyncEvaluatedCount = 0u;
    m_lastSyncedScene = nullptr;
    m_lastMeshRevision = 0u;
    m_lastRenderInstanceCount = 0u;
    m_hasMultiSection = false;
    m_allRenderableHaveDag = false;
    m_materials.clear();
    m_materialTableRevision = 0u;
    m_hasDirtyMaterials = false;
    m_hasDirtyDagInstances = false;
    m_isNew = false;
    m_isMaterialTableNew = false;
    m_isDagInstanceBufferNew = false;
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
    return m_uploadBuffer.isValid() && m_materialTableBuffer.isValid() && m_dagInstanceBuffer.isValid() &&
           m_payloadStore.isInitialized() && m_payloadUploadBuffer.isValid();
}

const SkinnedInstance* GpuScene::findSkinnedInstance(const UInt32 sceneInstanceIndex) const noexcept
{
    return (m_skinning != nullptr) ? m_skinning->findInstance(sceneInstanceIndex) : nullptr;
}

void GpuScene::sync(
    const RenderScene& scene, const GpuResourceManager& resources, const SkinningSceneExtension* const skinning
) noexcept
{
    m_skinning = skinning;
    // The last grow copy was executed by a previous frame: its sources are no longer read.
    if (m_growCopySlotCount == 0u)
    {
        for (gp::rhi::resource::BufferRef& source: m_growCopySources)
        {
            source.reset();
        }
    }

    ++m_frameIndex;
    // Header-only uploads are a same-frame optimization of `compactPayload()`; a full upload from the mirror is always
    // correct, so any left over (no upload ran) fall back to it.
    m_headerOnlyInstances.clearAll();
    if (m_payloadAllocator == nullptr)
    {
        // The live slice budget starts at the initial draw capacity and doubles on demand.
        m_payloadAllocator = gp::makeUnique<GpuTlsfAllocator>(
            m_payloadCapacity * static_cast<UInt32>(sizeof(GpuSceneInstancePayloadElement)), kInitialCapacity, 16u
        );
        m_payload.resize(m_payloadCapacity);
    }

    // Sync the global GPU material table first so `m_materialCapacity` is up to date for instance packing.
    const UInt32 materialSlotCount = resources.getMaterialSlotCount();
    ensureMaterialCapacity(materialSlotCount);
    const UInt64 materialRevision = resources.getMaterialTableRevision();
    if (materialRevision != m_materialTableRevision || m_materials.isEmpty())
    {
        const UInt32 clampedCount = (materialSlotCount <= m_materialCapacity) ? materialSlotCount : m_materialCapacity;
        m_materials.resize(clampedCount);
        static_cast<void>(resources.copyGpuMaterials(m_materials.data(), clampedCount));
        resources.packMaterialParameters(m_materials.data(), clampedCount, m_materialParameterWords);
        const UInt32 parameterBytes = static_cast<UInt32>(m_materialParameterWords.size() * sizeof(UInt32));
        if (parameterBytes > m_materialParameterCapacity)
        {
            const UInt32 grown = computeGrownCapacity(m_materialParameterCapacity, parameterBytes);
            if (!isInitialized() || allocateMaterialParameterBuffer(grown))
            {
                m_materialParameterCapacity = grown;
            }
        }
        m_materialTableRevision = materialRevision;
        m_hasDirtyMaterials = true;
    }

    const UInt32 sceneInstanceCount = scene.getInstanceCount();
    const UInt64 meshRevision = resources.getMeshRevision();
    const UInt32 previousDrawCount = getInstanceCount();
    m_lastSyncEvaluatedCount = 0u;
    m_dirtyBoundsRecords.clear();

    const auto recordDirtyBounds = [&](const UInt32 drawSlot,
                                       const bool hadPrevious,
                                       const GpuSceneInstance& oldInst,
                                       const GpuSceneInstance& newInst) -> void
    {
        const bool transformOrBoundsChanged =
            !hadPrevious || (gp::memory::compareMemory(oldInst.bounds, newInst.bounds, sizeof(newInst.bounds)) != 0) ||
            (gp::memory::compareMemory(
                 &oldInst.worldFromLocal, &newInst.worldFromLocal, sizeof(newInst.worldFromLocal)
             ) != 0) ||
            (oldInst.instanceData.flags != newInst.instanceData.flags);
        if (!transformOrBoundsChanged)
        {
            return;
        }
        GpuSceneDirtyBoundsRecord rec{};
        rec.drawSlot = drawSlot;
        rec.flags =
            hadPrevious ? (oldInst.instanceData.flags | newInst.instanceData.flags) : newInst.instanceData.flags;
        if (hadPrevious)
        {
            gp::memory::copyMemory(rec.prevBounds, oldInst.bounds, sizeof(rec.prevBounds));
        }
        gp::memory::copyMemory(rec.currBounds, newInst.bounds, sizeof(rec.currBounds));
        m_dirtyBoundsRecords.pushBack(rec);
    };

    bool needsFullRebuild = (m_lastSyncedScene != &scene) || (m_lastMeshRevision != meshRevision) ||
                            (m_hasMultiSection && sceneInstanceCount != m_lastRenderInstanceCount);

    bool grewCapacity = false;
    if (!needsFullRebuild)
    {
        m_dirtyRangesScratch.clear();
        scene.collectDirtyRanges(m_dirtyRangesScratch);

        // Single-section scenes map 1:1 to draw slots, so append/shrink stays O(dirty).
        if (!m_hasMultiSection && sceneInstanceCount != m_lastRenderInstanceCount)
        {
            if (sceneInstanceCount < previousDrawCount)
            {
                for (UInt32 slot = sceneInstanceCount; slot < previousDrawCount; ++slot)
                {
                    GpuSceneDirtyBoundsRecord rec{};
                    rec.drawSlot = slot;
                    rec.flags = m_instances[slot].instanceData.flags;
                    gp::memory::copyMemory(rec.prevBounds, m_instances[slot].bounds, sizeof(rec.prevBounds));
                    m_dirtyBoundsRecords.pushBack(rec);
                }
            }
            grewCapacity = ensureInstanceCapacity(sceneInstanceCount);
            resizePayloadSlots(sceneInstanceCount);
            m_instances.resize(sceneInstanceCount);
            m_dirtyInstances.resize(sceneInstanceCount);
            m_instanceDrawRanges.resize(sceneInstanceCount);
            for (UInt32 inst = m_lastRenderInstanceCount; inst < sceneInstanceCount; ++inst)
            {
                m_instanceDrawRanges[inst] = InstanceDrawRange{ inst, 1u };
            }
        }

        GpuSceneInstance packed{};
        for (const RenderSceneRange& range: m_dirtyRangesScratch)
        {
            const UInt32 rangeEnd =
                (range.first + range.count <= sceneInstanceCount) ? (range.first + range.count) : sceneInstanceCount;
            for (UInt32 inst = range.first; inst < rangeEnd; ++inst)
            {
                const UInt32 sectionCount = getInstanceSectionCount(scene, inst, resources);
                if (inst >= static_cast<UInt32>(m_instanceDrawRanges.size()) ||
                    m_instanceDrawRanges[inst].sectionCount != sectionCount)
                {
                    needsFullRebuild = true;
                    break;
                }
                ++m_lastSyncEvaluatedCount;
                const UInt32 firstDraw = m_instanceDrawRanges[inst].firstDraw;
                const UInt32 currentLod = (inst < m_activeLods.size()) ? m_activeLods[inst] : 0u;
                const rendercore::PackedTransform3x4 prevWorld =
                    rendercore::toPackedTransform(scene.getPrevWorldFromLocal()[inst]);
                const SkinnedInstance* const skinned = findSkinnedInstance(inst);
                for (UInt32 s = 0u; s < sectionCount; ++s)
                {
                    const UInt32 drawSlot = firstDraw + s;
                    packInstanceSection(scene, inst, s, resources, m_materialCapacity, skinned, packed, currentLod);
                    const bool payloadChanged = assignPayload(drawSlot, prevWorld, skinned, packed);
                    if (payloadChanged || drawSlot >= previousDrawCount ||
                        gp::memory::compareMemory(&packed, &m_instances[drawSlot], sizeof(GpuSceneInstance)) != 0)
                    {
                        recordDirtyBounds(drawSlot, drawSlot < previousDrawCount, m_instances[drawSlot], packed);
                        m_instances[drawSlot] = packed;
                        m_dirtyInstances.set(drawSlot);
                    }
                }
            }
            if (needsFullRebuild)
            {
                break;
            }
        }
    }

    if (needsFullRebuild)
    {
        m_dirtyBoundsRecords.clear();
        m_instanceDrawRanges.resize(sceneInstanceCount);
        UInt32 totalDraws = 0u;
        bool hasMultiSection = false;
        for (UInt32 inst = 0u; inst < sceneInstanceCount; ++inst)
        {
            const UInt32 sectionCount = getInstanceSectionCount(scene, inst, resources);
            m_instanceDrawRanges[inst] = InstanceDrawRange{ totalDraws, sectionCount };
            totalDraws += sectionCount;
            if (sectionCount > 1u)
            {
                hasMultiSection = true;
            }
        }
        m_hasMultiSection = hasMultiSection;
        if (totalDraws < previousDrawCount)
        {
            for (UInt32 slot = totalDraws; slot < previousDrawCount; ++slot)
            {
                GpuSceneDirtyBoundsRecord rec{};
                rec.drawSlot = slot;
                rec.flags = m_instances[slot].instanceData.flags;
                gp::memory::copyMemory(rec.prevBounds, m_instances[slot].bounds, sizeof(rec.prevBounds));
                m_dirtyBoundsRecords.pushBack(rec);
            }
        }
        grewCapacity = ensureInstanceCapacity(totalDraws) || grewCapacity;

        resizePayloadSlots(totalDraws);
        m_instances.resize(totalDraws);
        m_dirtyInstances.resize(totalDraws);
        m_activeLods.clear();
        m_activeLods.resize(sceneInstanceCount, 0u);
        m_lastSyncEvaluatedCount = sceneInstanceCount;

        GpuSceneInstance packed{};
        for (UInt32 inst = 0u; inst < sceneInstanceCount; ++inst)
        {
            const InstanceDrawRange& drawRange = m_instanceDrawRanges[inst];
            const rendercore::PackedTransform3x4 prevWorld =
                rendercore::toPackedTransform(scene.getPrevWorldFromLocal()[inst]);
            const SkinnedInstance* const skinned = findSkinnedInstance(inst);
            for (UInt32 s = 0u; s < drawRange.sectionCount; ++s)
            {
                const UInt32 drawSlot = drawRange.firstDraw + s;
                packInstanceSection(scene, inst, s, resources, m_materialCapacity, skinned, packed);
                const bool payloadChanged = assignPayload(drawSlot, prevWorld, skinned, packed);
                if (payloadChanged || drawSlot >= previousDrawCount ||
                    gp::memory::compareMemory(&packed, &m_instances[drawSlot], sizeof(GpuSceneInstance)) != 0)
                {
                    recordDirtyBounds(drawSlot, drawSlot < previousDrawCount, m_instances[drawSlot], packed);
                    m_instances[drawSlot] = packed;
                    m_dirtyInstances.set(drawSlot);
                }
            }
        }
    }

    if (needsFullRebuild || grewCapacity || !m_dirtyRangesScratch.isEmpty() ||
        sceneInstanceCount != m_lastRenderInstanceCount)
    {
        rebuildDagInstances(scene, resources);
    }

    m_lastSyncedScene = &scene;
    m_lastMeshRevision = meshRevision;
    m_lastRenderInstanceCount = sceneInstanceCount;
    if (m_activeLods.size() != sceneInstanceCount)
    {
        m_activeLods.resize(sceneInstanceCount, 0u);
    }

    recountDirty();
}

void GpuScene::updateLodSelection(
    const RenderScene& scene,
    const GpuResourceManager& resources,
    const Float32 cameraPosition[3],
    const Float32 tanHalfFov,
    const UInt32 viewportHeight,
    const Float32 lodErrorThresholdPx,
    const bool enableLod,
    const Int32 forcedLod
) noexcept
{
    m_lodStats = GpuSceneLodStats{};
    const UInt32 sceneInstanceCount = scene.getInstanceCount();
    if (sceneInstanceCount == 0u || sceneInstanceCount != m_instanceDrawRanges.size() || cameraPosition == nullptr)
    {
        return;
    }
    if (m_activeLods.size() != sceneInstanceCount)
    {
        m_activeLods.resize(sceneInstanceCount, 0u);
    }

    m_lodStats.instanceCount = sceneInstanceCount;
    const Float32 projScale = (tanHalfFov > 1e-4f && viewportHeight > 0u)
                                  ? (static_cast<Float32>(viewportHeight) / (2.0f * tanHalfFov))
                                  : 500.0f;
    const Float32 threshold = (lodErrorThresholdPx > 0.05f) ? lodErrorThresholdPx : 0.05f;

    bool anyChanged = false;
    GpuSceneInstance packed{};
    for (UInt32 inst = 0u; inst < sceneInstanceCount; ++inst)
    {
        const RenderInstanceData& data = scene.getInstanceData()[inst];
        const GpuMesh& mesh = resources.getMesh(data.mesh);
        UInt32 bestLod = 0u;

        if (forcedLod >= 0 && !mesh.lods.isEmpty())
        {
            const UInt32 maxLod = static_cast<UInt32>(mesh.lods.size() - 1u);
            const UInt32 clampedLod =
                (static_cast<UInt32>(forcedLod) <= maxLod) ? static_cast<UInt32>(forcedLod) : maxLod;
            // Walk down from `clampedLod` until we find one whose section count matches LOD 0.
            for (UInt32 candidate = clampedLod; candidate > 0u; --candidate)
            {
                if (mesh.lods[candidate].sectionCount == mesh.lods[0].sectionCount)
                {
                    bestLod = candidate;
                    break;
                }
            }
        }
        else if (enableLod && mesh.lods.size() > 1u)
        {
            const math::Matrix3x4F& world = scene.getWorldFromLocal()[inst];
            const math::Vector3<Float32> center = world.transformPoint(mesh.layout.bounds.center);
            const math::Vector3<Float32> scale = world.getScale();
            const Float32 maxScale = (scale.x > scale.y) ? ((scale.x > scale.z) ? scale.x : scale.z)
                                                         : ((scale.y > scale.z) ? scale.y : scale.z);
            const Float32 worldRadius = mesh.layout.bounds.sphereRadius * maxScale;
            const Float32 dx = center.x - cameraPosition[0];
            const Float32 dy = center.y - cameraPosition[1];
            const Float32 dz = center.z - cameraPosition[2];
            const Float32 dist = gp::math::sqrt(dx * dx + dy * dy + dz * dz);
            const Float32 effDist = (dist - worldRadius > 0.05f) ? (dist - worldRadius) : 0.05f;

            for (UInt32 l = 1u; l < static_cast<UInt32>(mesh.lods.size()); ++l)
            {
                const rendercore::MeshLod& lod = mesh.lods[l];
                if (lod.sectionCount != mesh.lods[0].sectionCount)
                {
                    continue;
                }
                const Float32 objErr = (lod.geometricError > 1e-6f)
                                           ? lod.geometricError
                                           : (mesh.layout.bounds.sphereRadius * 0.004f * static_cast<Float32>(1u << l));
                const Float32 projectedErrPx = (objErr * maxScale * projScale) / effDist;
                if (projectedErrPx <= threshold)
                {
                    bestLod = l;
                }
            }
        }

        const UInt32 bucket =
            (bestLod < GpuSceneLodStats::kMaxTrackedLods) ? bestLod : (GpuSceneLodStats::kMaxTrackedLods - 1u);
        ++m_lodStats.instancesPerLod[bucket];
        if (!mesh.lods.isEmpty())
        {
            m_lodStats.lod0MeshletCount += mesh.lods[0].meshletCount;
            m_lodStats.lod0TriangleCount += mesh.lods[0].indexCount / 3u;
            m_lodStats.activeMeshletCount += mesh.lods[bestLod].meshletCount;
            m_lodStats.activeTriangleCount += mesh.lods[bestLod].indexCount / 3u;
        }

        if (bestLod != m_activeLods[inst])
        {
            m_activeLods[inst] = bestLod;
            const InstanceDrawRange& drawRange = m_instanceDrawRanges[inst];
            for (UInt32 s = 0u; s < drawRange.sectionCount; ++s)
            {
                const UInt32 drawSlot = drawRange.firstDraw + s;
                packInstanceSection(
                    scene, inst, s, resources, m_materialCapacity, findSkinnedInstance(inst), packed, bestLod
                );
                // A LOD switch keeps the draw's payload slice: only the draw range changes.
                packed.instanceData.payload = m_instances[drawSlot].instanceData.payload;
                m_instances[drawSlot] = packed;
                m_dirtyInstances.set(drawSlot);
            }
            anyChanged = true;
        }
    }

    if (anyChanged)
    {
        recountDirty();
    }
}

UInt32 GpuScene::getCapacity() const noexcept
{
    return m_capacity;
}

UInt32 GpuScene::getMaterialCapacity() const noexcept
{
    return m_materialCapacity;
}

UInt32 GpuScene::getInstanceCount() const noexcept
{
    return static_cast<UInt32>(m_instances.size());
}

bool GpuScene::findDrawRange(const UInt32 sceneInstanceIndex, UInt32& outFirstDraw, UInt32& outDrawCount) const noexcept
{
    if (sceneInstanceIndex >= m_instanceDrawRanges.size())
    {
        return false;
    }
    outFirstDraw = m_instanceDrawRanges[sceneInstanceIndex].firstDraw;
    outDrawCount = m_instanceDrawRanges[sceneInstanceIndex].sectionCount;
    return true;
}

void GpuScene::packLod0InstanceData(
    const RenderScene& scene,
    const UInt32 sceneInstanceIndex,
    const UInt32 localSectionIndex,
    const GpuResourceManager& resources,
    GpuSceneInstanceData& outInstanceData
) const noexcept
{
    packLodInstanceData(scene, sceneInstanceIndex, localSectionIndex, 0u, resources, outInstanceData);
}

void GpuScene::packLodInstanceData(
    const RenderScene& scene,
    const UInt32 sceneInstanceIndex,
    const UInt32 localSectionIndex,
    const UInt32 lodIndex,
    const GpuResourceManager& resources,
    GpuSceneInstanceData& outInstanceData
) const noexcept
{
    GpuSceneInstance packed{};
    packInstanceSection(
        scene,
        sceneInstanceIndex,
        localSectionIndex,
        resources,
        m_materialCapacity,
        findSkinnedInstance(sceneInstanceIndex),
        packed,
        lodIndex
    );
    outInstanceData = packed.instanceData;
}

UInt32 GpuScene::getDirtyCount() const noexcept
{
    return m_dirtyCount;
}

gp::ConstVectorView<GpuSceneDirtyBoundsRecord> GpuScene::getDirtyBoundsRecords() const noexcept
{
    return gp::ConstVectorView<GpuSceneDirtyBoundsRecord>(m_dirtyBoundsRecords.data(), m_dirtyBoundsRecords.size());
}

UInt32 GpuScene::getDirtyPayloadSize() const noexcept
{
    return m_dirtyPayloadSize;
}

UInt32 GpuScene::getPayloadCapacity() const noexcept
{
    return m_payloadCapacity;
}

UInt32 GpuScene::getAllocatedPayloadSize() const noexcept
{
    return m_allocatedPayloadSize;
}

UInt32 GpuScene::getFrameIndex() const noexcept
{
    return m_frameIndex;
}

rendercore::PackedTransform3x4 GpuScene::getInstancePrevTransform(const UInt32 index) const noexcept
{
    const GpuSceneInstance& instance = m_instances[index];
    const rendercore::InstancePayloadHeader& header = instance.instanceData.payload;
    const UInt32 offset = rendercore::getInstancePayloadOffsets(header).prevTransform;
    if (offset == rendercore::kInvalidInstancePayloadOffset || header.lastUpdateFrame != m_frameIndex)
    {
        return instance.worldFromLocal;
    }
    rendercore::PackedTransform3x4 prev{};
    gp::memory::copyMemory(&prev, &m_payload[offset], sizeof(prev));
    return prev;
}

UInt32 GpuScene::getLastSyncEvaluatedCount() const noexcept
{
    return m_lastSyncEvaluatedCount;
}

void GpuScene::writeUploadRecords(
    GpuSceneUploadRecord* const outRecords, GpuSceneInstancePayloadElement* const outPayload
) noexcept
{
    UInt32 record = 0u;
    UInt32 payloadCursor = 0u;
    for (gp::USize i = m_dirtyInstances.findFirstSet(); i != gp::BitArray<>::npos;
         i = m_dirtyInstances.findFirstSet(i + 1u))
    {
        GpuSceneUploadRecord& out = outRecords[record];
        out = GpuSceneUploadRecord{};
        out.instanceIndex = static_cast<UInt32>(i);
        out.instance = m_instances[i];
        rendercore::InstancePayloadHeader& header = out.instance.instanceData.payload;
        header = rendercore::applyUploadHeaderClamping(header, m_payloadCapacity);
        const bool isHeaderOnly = i < m_headerOnlyInstances.size() && m_headerOnlyInstances[i];
        const UInt32 size = isHeaderOnly ? 0u : rendercore::computeInstancePayloadSize(header.payloadFlags);
        if (size > 0u && outPayload != nullptr)
        {
            gp::memory::copyMemory(
                outPayload + payloadCursor,
                &m_payload[header.payloadOffset],
                size * sizeof(GpuSceneInstancePayloadElement)
            );
            out.payloadUploadOffset = payloadCursor;
            out.payloadSize = size;
            payloadCursor += size;
        }
        ++record;
    }
    m_dirtyInstances.clearAll();
    m_headerOnlyInstances.clearAll();
    m_dirtyCount = 0u;
    m_dirtyPayloadSize = 0u;
}

UInt32 GpuScene::compactPayload(const UInt32 maxBytesToMove) noexcept
{
    m_payloadCopyPlan.ops.clear();
    m_payloadCopyPlan.groupCount = 0u;
    if (m_payloadAllocator == nullptr)
    {
        return 0u;
    }
    // The copy sources lie past the packed extent: this frame's commit must still cover them.
    m_payloadExtentBeforeCompaction = m_payloadAllocator->getUsedExtent();
    const UInt32 movedBytes = m_payloadAllocator->compact(maxBytesToMove, m_payloadMoves);
    if (m_payloadMoves.isEmpty())
    {
        refreshPayloadStats(0u);
        return 0u;
    }

    // The CPU mirror follows the same moves, in order (each is a left overlap-safe memmove).
    constexpr UInt32 kElementStride = static_cast<UInt32>(sizeof(GpuSceneInstancePayloadElement));
    for (const GpuTlsfMove& move: m_payloadMoves)
    {
        gp::memory::moveMemory(
            &m_payload[move.dstOffset / kElementStride], &m_payload[move.srcOffset / kElementStride], move.size
        );
    }
    buildGpuTlsfCopyPlan(
        gp::ConstVectorView<GpuTlsfMove>(m_payloadMoves.data(), m_payloadMoves.size()), m_payloadCopyPlan
    );

    // Repoint moved draws. A draw that is not dirty yet uploads its header only: its slice already moved on the GPU.
    if (m_headerOnlyInstances.size() < m_dirtyInstances.size())
    {
        m_headerOnlyInstances.resize(m_dirtyInstances.size());
    }
    const UInt32 slotCount = static_cast<UInt32>(gp::math::min(m_payloadSlots.size(), m_instances.size()));
    for (UInt32 i = 0u; i < slotCount; ++i)
    {
        const PayloadSlot& slot = m_payloadSlots[i];
        if (slot.size == 0u)
        {
            continue;
        }
        const UInt32 offset = m_payloadAllocator->getOffset(slot.handle) / kElementStride;
        rendercore::InstancePayloadHeader& header = m_instances[i].instanceData.payload;
        if (header.payloadOffset == offset)
        {
            continue;
        }
        header.payloadOffset = offset;
        if (!m_dirtyInstances[i])
        {
            m_dirtyInstances.set(i);
            m_headerOnlyInstances.set(i);
        }
    }
    recountDirty();
    refreshPayloadStats(movedBytes);
    return movedBytes;
}

void GpuScene::refreshPayloadStats(const UInt32 movedBytes) noexcept
{
    m_payloadStats.isSparse = m_payloadStore.isSparse();
    m_payloadStats.reservedBytes = m_payloadStore.getCapacity();
    m_payloadStats.committedBytes = m_payloadStore.getCommittedSize();
    m_payloadStats.lastDefragMovedBytes = movedBytes;
    if (m_payloadAllocator != nullptr)
    {
        m_payloadStats.allocatedBytes = m_payloadAllocator->getAllocatedBytes();
        m_payloadStats.usedExtentBytes = m_payloadAllocator->getUsedExtent();
        m_payloadStats.fragmentation = m_payloadAllocator->getFragmentation();
    }
}

gp::rdg::RDGBufferHandle GpuScene::registerPayloadBuffer(gp::rdg::RDGBuilder& builder) noexcept
{
    constexpr UInt32 kElementStride = static_cast<UInt32>(sizeof(GpuSceneInstancePayloadElement));
    // Sparse: commit what live slices span. Grow-by-copy: the buffer must cover the whole capacity the views address.
    const UInt32 usedExtent = (m_payloadAllocator != nullptr) ? m_payloadAllocator->getUsedExtent() : 0u;
    const UInt32 sparseBytes =
        (usedExtent > m_payloadExtentBeforeCompaction) ? usedExtent : m_payloadExtentBeforeCompaction;
    const UInt32 requiredBytes = m_payloadStore.isSparse() ? sparseBytes : m_payloadCapacity * kElementStride;
    m_payloadExtentBeforeCompaction = 0u;
    const gp::rdg::RDGBufferHandle handle =
        m_payloadStore.registerBuffer(builder, requiredBytes, gp::rhi::sync::ResourceAccess::SRVGraphicsNonPixel);
    refreshPayloadStats(m_payloadStats.lastDefragMovedBytes);
    return handle;
}

const GpuSceneInstance& GpuScene::getInstance(const UInt32 index) const noexcept
{
    return m_instances[index];
}

bool GpuScene::hasAllMeshlets() const noexcept
{
    if (m_instances.isEmpty())
    {
        return false;
    }
    for (gp::USize i = 0u; i < m_instances.size(); ++i)
    {
        if (m_instances[i].instanceData.indexCount >= 3u && m_instances[i].instanceData.meshletRange[1] == 0u)
        {
            return false;
        }
    }
    return true;
}

bool GpuScene::hasAllClusterDags() const noexcept
{
    return m_allRenderableHaveDag && !m_dagInstances.isEmpty();
}

UInt32 GpuScene::getDagInstanceCount() const noexcept
{
    return static_cast<UInt32>(m_dagInstances.size());
}

bool GpuScene::hasDirtyDagInstances() const noexcept
{
    return m_hasDirtyDagInstances && !m_dagInstances.isEmpty();
}

void GpuScene::writeDagInstances(rendercore::ClusterDagInstanceRecord* const outRecords) noexcept
{
    if (outRecords != nullptr && !m_dagInstances.isEmpty())
    {
        gp::memory::copyMemory(
            outRecords, m_dagInstances.data(), m_dagInstances.size() * sizeof(rendercore::ClusterDagInstanceRecord)
        );
    }
    m_hasDirtyDagInstances = false;
}

const rendercore::ClusterDagInstanceRecord& GpuScene::getDagInstance(const UInt32 index) const noexcept
{
    return m_dagInstances[index];
}

gp::rhi::resource::Buffer* GpuScene::getDagInstanceBuffer() const noexcept
{
    return m_dagInstanceBuffer.get();
}

UInt32 GpuScene::getMaterialCount() const noexcept
{
    return static_cast<UInt32>(m_materials.size());
}

bool GpuScene::hasDirtyMaterials() const noexcept
{
    return m_hasDirtyMaterials && !m_materials.isEmpty();
}

void GpuScene::writeMaterialTable(GpuMaterial* const outMaterials) noexcept
{
    if (outMaterials != nullptr && !m_materials.isEmpty())
    {
        gp::memory::copyMemory(outMaterials, m_materials.data(), m_materials.size() * sizeof(GpuMaterial));
    }
    m_hasDirtyMaterials = false;
}

const GpuMaterial& GpuScene::getMaterial(const UInt32 index) const noexcept
{
    return m_materials[index];
}

gp::rhi::resource::Buffer* GpuScene::getBuffer(const GpuSceneBuffer buffer) const noexcept
{
    return m_buffers[static_cast<UInt32>(buffer)].get();
}

gp::rhi::resource::Buffer* GpuScene::getUploadBuffer() const noexcept
{
    return m_uploadBuffer.get();
}

gp::rhi::resource::Buffer* GpuScene::getPayloadBuffer() const noexcept
{
    return m_payloadStore.getBuffer();
}

gp::rhi::resource::Buffer* GpuScene::getPayloadUploadBuffer() const noexcept
{
    return m_payloadUploadBuffer.get();
}

gp::rhi::resource::Buffer* GpuScene::getMaterialTableBuffer() const noexcept
{
    return m_materialTableBuffer.get();
}

gp::rhi::resource::Buffer* GpuScene::getMaterialParameterBuffer() const noexcept
{
    return m_materialParameterBuffer.get();
}

UInt32 GpuScene::getMaterialParameterByteCount() const noexcept
{
    const UInt32 bytes = static_cast<UInt32>(m_materialParameterWords.size() * sizeof(UInt32));
    return bytes <= m_materialParameterCapacity ? bytes : 0u;
}

void GpuScene::writeMaterialParameters(void* const outBytes) const noexcept
{
    if (outBytes != nullptr)
    {
        gp::memory::copyMemory(outBytes, m_materialParameterWords.data(), getMaterialParameterByteCount());
    }
}

bool GpuScene::consumeIsMaterialParameterBufferNew() noexcept
{
    const bool isNew = m_isMaterialParameterBufferNew;
    m_isMaterialParameterBufferNew = false;
    return isNew;
}

bool GpuScene::allocateMaterialParameterBuffer(const UInt32 byteCapacity) noexcept
{
    using gp::rhi::resource::BufferUsageFlags;
    gp::rhi::command::CommandListImmediate& cmdList = gp::rhi::command::getImmediateCommandList();
    gp::rhi::resource::BufferRef next = cmdList.createBuffer(
        gp::rhi::resource::BufferCreateDesc::create(
            "GpuMaterialParameters",
            byteCapacity,
            4u,
            BufferUsageFlags::Static | BufferUsageFlags::ByteAddressBuffer | BufferUsageFlags::ShaderResource
        )
    );
    if (!next.isValid())
    {
        return false;
    }

    m_materialParameterBuffer = std::move(next);
    m_isMaterialParameterBufferNew = true;
    m_hasDirtyMaterials = true;
    return true;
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
        return static_cast<UInt32>(sizeof(rendercore::PackedTransform3x4));
    case GpuSceneBuffer::InstanceData:
        return static_cast<UInt32>(sizeof(GpuSceneInstanceData));
    default:
        break;
    }
    return 16u;
}

}   // namespace gp::renderer
