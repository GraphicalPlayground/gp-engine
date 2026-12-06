// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "scene/GpuScene.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "resources/GpuResourceManager.hpp"
#include "scene/RenderScene.hpp"
#include <cstring>

namespace gp::renderer
{

namespace
{

/// @brief Debug names of the GPU Scene buffers, in `GpuSceneBuffer` order.
constexpr const char* kBufferNames[static_cast<UInt32>(GpuSceneBuffer::Count)] = {
    "GpuSceneBounds", "GpuSceneWorldFromLocal", "GpuScenePrevWorldFromLocal", "GpuSceneInstanceData"
};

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
    GpuSceneInstance& outDraw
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
    outDraw.worldFromLocal = packTransform(world);
    outDraw.prevWorldFromLocal = packTransform(scene.getPrevWorldFromLocal()[instanceIndex]);

    GpuSceneInstanceData& instanceData = outDraw.instanceData;
    instanceData = GpuSceneInstanceData{};
    instanceData.flags = static_cast<UInt32>(data.flags);
    UInt32 materialSlot = 0u;
    const rendercore::MeshStreamTable& streams = mesh.geometry.streamTable;
    if (!mesh.lods.isEmpty() && localSectionIndex < mesh.lods[0].sectionCount &&
        streams.indexFormat == rendercore::IndexFormat::UInt32)
    {
        const rendercore::MeshSection& section = mesh.sections[mesh.lods[0].firstSection + localSectionIndex];
        instanceData.indexCount = section.indexCount;
        instanceData.firstIndex = streams.indexOffset + section.firstIndex;
        instanceData.vertexOffsets[0] = streams.vertexOffsets[static_cast<UInt32>(rendercore::VertexStream::Position)];
        instanceData.vertexOffsets[1] =
            streams.vertexOffsets[static_cast<UInt32>(rendercore::VertexStream::TangentFrame)];
        instanceData.vertexOffsets[2] = streams.vertexOffsets[static_cast<UInt32>(rendercore::VertexStream::UV0)];
        std::memcpy(instanceData.uv0ScaleBias, &section.uv0ScaleBias, sizeof(instanceData.uv0ScaleBias));
        if (section.meshletCount > 0u && streams.meshletOffset != rendercore::kInvalidStreamOffset)
        {
            instanceData.meshletRange[0] = streams.meshletOffset + section.firstMeshlet;
            instanceData.meshletRange[1] = section.meshletCount;
            instanceData.meshletRange[2] =
                (streams.meshletVertexOffset != rendercore::kInvalidStreamOffset) ? streams.meshletVertexOffset : 0u;
            instanceData.meshletRange[3] = (streams.meshletTriangleOffset != rendercore::kInvalidStreamOffset)
                                               ? streams.meshletTriangleOffset
                                               : 0u;
        }
        materialSlot = section.materialSlot;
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

bool GpuScene::initialize() noexcept
{
    if (isInitialized())
    {
        return true;
    }
    if (!allocateInstanceBuffers(m_capacity) || !allocateMaterialTableBuffer(m_materialCapacity))
    {
        release();
        return false;
    }
    return true;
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

void GpuScene::release() noexcept
{
    for (gp::rhi::resource::BufferRef& buffer: m_buffers)
    {
        buffer.reset();
    }
    m_uploadBuffer.reset();
    m_materialTableBuffer.reset();
    m_capacity = kInitialCapacity;
    m_materialCapacity = kInitialMaterialCapacity;
    m_instances.clear();
    m_instanceDrawRanges.clear();
    m_dirtyRangesScratch.clear();
    m_dirtyInstances.clearAll();
    m_dirtyInstances.resize(0u);
    m_dirtyCount = 0u;
    m_lastSyncEvaluatedCount = 0u;
    m_lastSyncedScene = nullptr;
    m_lastMeshRevision = 0u;
    m_lastRenderInstanceCount = 0u;
    m_hasMultiSection = false;
    m_materials.clear();
    m_materialTableRevision = 0u;
    m_hasDirtyMaterials = false;
    m_isNew = false;
    m_isMaterialTableNew = false;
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
    return m_uploadBuffer.isValid() && m_materialTableBuffer.isValid();
}

void GpuScene::sync(const RenderScene& scene, const GpuResourceManager& resources) noexcept
{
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
                for (UInt32 s = 0u; s < sectionCount; ++s)
                {
                    const UInt32 drawSlot = firstDraw + s;
                    packInstanceSection(scene, inst, s, resources, m_materialCapacity, packed);
                    if (drawSlot >= previousDrawCount ||
                        std::memcmp(&packed, &m_instances[drawSlot], sizeof(GpuSceneInstance)) != 0)
                    {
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
        grewCapacity = ensureInstanceCapacity(totalDraws) || grewCapacity;

        m_instances.resize(totalDraws);
        m_dirtyInstances.resize(totalDraws);
        m_lastSyncEvaluatedCount = sceneInstanceCount;

        GpuSceneInstance packed{};
        for (UInt32 inst = 0u; inst < sceneInstanceCount; ++inst)
        {
            const InstanceDrawRange& drawRange = m_instanceDrawRanges[inst];
            for (UInt32 s = 0u; s < drawRange.sectionCount; ++s)
            {
                const UInt32 drawSlot = drawRange.firstDraw + s;
                packInstanceSection(scene, inst, s, resources, m_materialCapacity, packed);
                if (grewCapacity || drawSlot >= previousDrawCount ||
                    std::memcmp(&packed, &m_instances[drawSlot], sizeof(GpuSceneInstance)) != 0)
                {
                    m_instances[drawSlot] = packed;
                    m_dirtyInstances.set(drawSlot);
                }
            }
        }
    }

    if (grewCapacity)
    {
        const UInt32 totalDraws = getInstanceCount();
        for (UInt32 i = 0u; i < totalDraws; ++i)
        {
            m_dirtyInstances.set(i);
        }
    }

    m_lastSyncedScene = &scene;
    m_lastMeshRevision = meshRevision;
    m_lastRenderInstanceCount = sceneInstanceCount;

    m_dirtyCount = 0u;
    for (gp::USize i = m_dirtyInstances.findFirstSet(); i != gp::BitArray<>::npos;
         i = m_dirtyInstances.findFirstSet(i + 1u))
    {
        ++m_dirtyCount;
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

UInt32 GpuScene::getDirtyCount() const noexcept
{
    return m_dirtyCount;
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
        std::memcpy(outMaterials, m_materials.data(), m_materials.size() * sizeof(GpuMaterial));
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
