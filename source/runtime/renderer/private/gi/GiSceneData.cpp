// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "gi/GiSceneData.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "device/DynamicRHI.hpp"
#include "memory/Memory.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "resources/GpuResourceManager.hpp"
#include "scene/RenderScene.hpp"
#include "scene/RenderView.hpp"

namespace gp::renderer
{

GiSceneData::GiSceneData(const GiMethod method) noexcept
    : m_method(method)
{}

GiSceneData::~GiSceneData() noexcept
{
    release();
}

void GiSceneData::syncFromScene(
    const RenderScene& scene, [[maybe_unused]] const GpuResourceManager& resources, const GpuScene& gpuScene
) noexcept
{
    ensureGpuStateBuffer();

    const gp::ConstVectorView<RenderInstanceHandle> handles = scene.getInstanceHandles();
    const gp::ConstVectorView<RenderInstanceData> instanceData = scene.getInstanceData();
    const UInt32 instanceCount = scene.getInstanceCount();

    m_trackedInstances.clear();
    m_trackedInstances.reserve(instanceCount);
    for (UInt32 i = 0u; i < instanceCount; ++i)
    {
        GiInstanceRecord record{};
        record.handle = handles[i];
        record.mesh = instanceData[i].mesh;
        record.flags = instanceData[i].flags;

        UInt32 firstDraw = 0u;
        UInt32 drawCount = 0u;
        if (gpuScene.findDrawRange(i, firstDraw, drawCount))
        {
            record.firstDrawSlot = firstDraw;
            record.drawCount = drawCount;
            if (firstDraw < gpuScene.getInstanceCount())
            {
                const GpuSceneInstance& gpuInstance = gpuScene.getInstance(firstDraw);
                gp::memory::copyMemory(record.worldBounds, gpuInstance.bounds, sizeof(record.worldBounds));
            }
        }
        m_trackedInstances.pushBack(record);
    }

    const gp::ConstVectorView<GpuSceneDirtyBoundsRecord> dirtyRecords = gpuScene.getDirtyBoundsRecords();
    m_dirtyBounds.clear();
    m_dirtyBounds.reserve(dirtyRecords.size());
    for (const GpuSceneDirtyBoundsRecord& dirty: dirtyRecords)
    {
        m_dirtyBounds.pushBack(dirty);
    }
}

void GiSceneData::updateViews(const gp::ConstVectorView<RenderView> views, const UInt64 frameIndex) noexcept
{
    const UInt32 viewCount = static_cast<UInt32>(views.size());
    for (UInt32 i = 0u; i < viewCount; ++i)
    {
        const RenderView& view = views[i];
        GiViewState state{};
        state.lastUsedFrame = frameIndex;
        gp::memory::copyMemory(state.cameraPosition, view.cameraPosition, sizeof(state.cameraPosition));
        state.nearPlane = view.nearPlane;
        state.farPlane = view.farPlane;
        m_viewStates.insertOrAssign(static_cast<UInt64>(i), state);
    }
}

UInt32 GiSceneData::pruneStaleViews(const UInt64 currentFrameIndex) noexcept
{
    gp::Vector<UInt64> staleKeys{};
    for (auto it = m_viewStates.begin(); it != m_viewStates.end(); ++it)
    {
        const UInt64 lastUsed = it->second.lastUsedFrame;
        if (currentFrameIndex > lastUsed && (currentFrameIndex - lastUsed) > kMaxStaleViewFrames)
        {
            staleKeys.pushBack(it->first);
        }
    }

    UInt32 removedCount = 0u;
    for (const UInt64 key: staleKeys)
    {
        if (m_viewStates.erase(key) > 0u)
        {
            ++removedCount;
        }
    }
    return removedCount;
}

void GiSceneData::release() noexcept
{
    m_sceneStateBuffer.reset();
    m_trackedInstances.clear();
    m_trackedInstances.shrinkToFit();
    m_dirtyBounds.clear();
    m_dirtyBounds.shrinkToFit();
    m_viewStates.clear();
}

GiMethod GiSceneData::getMethod() const noexcept
{
    return m_method;
}

gp::rhi::resource::Buffer* GiSceneData::getSceneStateBuffer() const noexcept
{
    return m_sceneStateBuffer.get();
}

gp::ConstVectorView<GiInstanceRecord> GiSceneData::getTrackedInstances() const noexcept
{
    return gp::ConstVectorView<GiInstanceRecord>(m_trackedInstances.data(), m_trackedInstances.size());
}

gp::ConstVectorView<GpuSceneDirtyBoundsRecord> GiSceneData::getDirtyBounds() const noexcept
{
    return gp::ConstVectorView<GpuSceneDirtyBoundsRecord>(m_dirtyBounds.data(), m_dirtyBounds.size());
}

UInt32 GiSceneData::getViewStateCount() const noexcept
{
    return static_cast<UInt32>(m_viewStates.size());
}

const GiViewState* GiSceneData::findViewState(const UInt64 viewKey) const noexcept
{
    return m_viewStates.findPtr(viewKey);
}

void GiSceneData::ensureGpuStateBuffer() noexcept
{
    if (m_sceneStateBuffer.isValid() || !gp::rhi::hasValidDynamicRHI())
    {
        return;
    }

    using gp::rhi::resource::BufferUsageFlags;
    gp::rhi::command::CommandListImmediate& cmdList = gp::rhi::command::getImmediateCommandList();
    constexpr UInt32 kStride = static_cast<UInt32>(sizeof(GiSceneGpuState));
    m_sceneStateBuffer = cmdList.createBuffer(
        gp::rhi::resource::BufferCreateDesc::create(
            "GiSceneState",
            kStride,
            kStride,
            BufferUsageFlags::Static | BufferUsageFlags::StructuredBuffer | BufferUsageFlags::ShaderResource |
                BufferUsageFlags::UnorderedAccess
        )
    );
}

}   // namespace gp::renderer
