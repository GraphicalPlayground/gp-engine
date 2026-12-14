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
#include "scene/GpuMatrixPacking.hpp"
#include "scene/RenderScene.hpp"
#include <cmath>   // IWYU pragma: keep

namespace gp::renderer
{

namespace
{

/// @brief Debug names of the GPU Scene buffers, in `GpuSceneBuffer` order.
constexpr const char* kBufferNames[static_cast<UInt32>(GpuSceneBuffer::Count)] = {
    "GpuSceneBounds", "GpuSceneWorldFromLocal", "GpuScenePrevWorldFromLocal", "GpuSceneInstanceData"
};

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
/// @param[out] outDraw Entry to fill.
void packInstanceSection(
    const RenderScene& scene,
    const UInt32 instanceIndex,
    const UInt32 localSectionIndex,
    const GpuResourceManager& resources,
    const UInt32 materialCapacity,
    GpuSceneInstance& outDraw,
    const UInt32 requestedLodIndex = 0u
) noexcept
{
    const RenderInstanceData& data = scene.getInstanceData()[instanceIndex];
    const math::Matrix3x4F& world = scene.getWorldFromLocal()[instanceIndex];
    const GpuMesh& mesh = resources.getMesh(data.mesh);

    const math::Vector3<Float32> center = world.transformPoint(mesh.layout.bounds.center);
    const math::Vector3<Float32> scale = world.getScale();
    const Float32 maxScale =
        (scale.x > scale.y) ? ((scale.x > scale.z) ? scale.x : scale.z) : ((scale.y > scale.z) ? scale.y : scale.z);
    outDraw.bounds[0] = center.x;
    outDraw.bounds[1] = center.y;
    outDraw.bounds[2] = center.z;
    outDraw.bounds[3] = mesh.layout.bounds.sphereRadius * maxScale;
    outDraw.worldFromLocal = rendercore::toPackedTransform(world);
    outDraw.prevWorldFromLocal = rendercore::toPackedTransform(scene.getPrevWorldFromLocal()[instanceIndex]);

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
            const UInt32 posBase = streams.vertexOffsets[static_cast<UInt32>(rendercore::VertexStream::Position)];
            const UInt32 tanBase = streams.vertexOffsets[static_cast<UInt32>(rendercore::VertexStream::TangentFrame)];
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
        !allocateDagInstanceBuffer(m_dagInstanceCapacity))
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
    m_dagInstanceBuffer.reset();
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
    return m_uploadBuffer.isValid() && m_materialTableBuffer.isValid() && m_dagInstanceBuffer.isValid();
}

void GpuScene::sync(const RenderScene& scene, const GpuResourceManager& resources) noexcept
{
    // The last grow copy was executed by a previous frame: its sources are no longer read.
    if (m_growCopySlotCount == 0u)
    {
        for (gp::rhi::resource::BufferRef& source: m_growCopySources)
        {
            source.reset();
        }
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
                for (UInt32 s = 0u; s < sectionCount; ++s)
                {
                    const UInt32 drawSlot = firstDraw + s;
                    packInstanceSection(scene, inst, s, resources, m_materialCapacity, packed, currentLod);
                    if (drawSlot >= previousDrawCount ||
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

        m_instances.resize(totalDraws);
        m_dirtyInstances.resize(totalDraws);
        m_activeLods.clear();
        m_activeLods.resize(sceneInstanceCount, 0u);
        m_lastSyncEvaluatedCount = sceneInstanceCount;

        GpuSceneInstance packed{};
        for (UInt32 inst = 0u; inst < sceneInstanceCount; ++inst)
        {
            const InstanceDrawRange& drawRange = m_instanceDrawRanges[inst];
            for (UInt32 s = 0u; s < drawRange.sectionCount; ++s)
            {
                const UInt32 drawSlot = drawRange.firstDraw + s;
                packInstanceSection(scene, inst, s, resources, m_materialCapacity, packed);
                if (drawSlot >= previousDrawCount ||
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

    m_dirtyCount = 0u;
    for (gp::USize i = m_dirtyInstances.findFirstSet(); i != gp::BitArray<>::npos;
         i = m_dirtyInstances.findFirstSet(i + 1u))
    {
        ++m_dirtyCount;
    }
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
                packInstanceSection(scene, inst, s, resources, m_materialCapacity, packed, bestLod);
                m_instances[drawSlot] = packed;
                m_dirtyInstances.set(drawSlot);
            }
            anyChanged = true;
        }
    }

    if (anyChanged)
    {
        m_dirtyCount = 0u;
        for (gp::USize i = m_dirtyInstances.findFirstSet(); i != gp::BitArray<>::npos;
             i = m_dirtyInstances.findFirstSet(i + 1u))
        {
            ++m_dirtyCount;
        }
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
    packInstanceSection(scene, sceneInstanceIndex, localSectionIndex, resources, m_materialCapacity, packed, lodIndex);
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

UInt32 GpuScene::getLastSyncEvaluatedCount() const noexcept
{
    return m_lastSyncEvaluatedCount;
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

gp::rhi::resource::Buffer* GpuScene::getMaterialTableBuffer() const noexcept
{
    return m_materialTableBuffer.get();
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
    default:
        break;
    }
    return 16u;
}

}   // namespace gp::renderer
