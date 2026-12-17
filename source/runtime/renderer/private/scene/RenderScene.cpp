// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "scene/RenderScene.hpp"
#include <utility>

namespace gp::renderer
{

RenderScene::RenderScene(const RenderSceneDesc& desc) noexcept
    : m_materialAllocator(desc.materialSlotCapacity, desc.maxMaterialRuns)
{
    m_materialSlots.resize(desc.materialSlotCapacity);
}

void RenderScene::beginFrame() noexcept
{
    for (gp::USize i = m_movedInstances.findFirstSet(); i != gp::BitArray<>::npos;
         i = m_movedInstances.findFirstSet(i + 1u))
    {
        m_prevWorldFromLocal[i] = m_worldFromLocal[i];
        m_dirtyInstances.set(i);
    }
    m_movedInstances.clearAll();
}

RenderInstanceHandle RenderScene::addInstance(const RenderInstanceDesc& desc) noexcept
{
    const UInt32 materialCount = static_cast<UInt32>(desc.materials.size());
    memory::OffsetAllocation run{};
    if (materialCount != 0u)
    {
        run = m_materialAllocator.allocate(materialCount);
        if (!run.isValid())
        {
            return RenderInstanceHandle::invalid();
        }
        for (UInt32 i = 0u; i < materialCount; ++i)
        {
            m_materialSlots[run.offset + i] = desc.materials[i];
        }
    }

    const UInt32 index = getInstanceCount();
    RenderInstanceData data{};
    data.mesh = desc.mesh;
    data.materialOffset = run.isValid() ? run.offset : 0u;
    data.flags = desc.flags;

    m_worldFromLocal.pushBack(desc.worldFromLocal);
    m_prevWorldFromLocal.pushBack(desc.worldFromLocal);
    m_instanceData.pushBack(data);
    m_materialRuns.pushBack(run);
    m_bones.pushBack(gp::Vector<math::Matrix3x4F>{});
    m_dirtyInstances.pushBack(true);
    m_movedInstances.pushBack(false);

    const RenderInstanceHandle handle = m_instanceIndices.insert(index);
    m_instanceHandles.pushBack(handle);
    return handle;
}

void RenderScene::updateInstanceTransforms(
    const gp::ConstVectorView<RenderInstanceHandle> handles, const gp::ConstVectorView<math::Matrix3x4F> worldFromLocal
) noexcept
{
    const gp::USize count = handles.size() < worldFromLocal.size() ? handles.size() : worldFromLocal.size();
    for (gp::USize i = 0u; i < count; ++i)
    {
        const UInt32* const index = m_instanceIndices.get(handles[i]);
        // ECS change tracking is per chunk: rows that did not actually move are dropped here, not uploaded.
        if (index == nullptr || m_worldFromLocal[*index] == worldFromLocal[i])
        {
            continue;
        }
        // Only the frame's first move saves the previous transform: velocity spans the whole frame.
        if (!m_movedInstances.testAndSet(*index))
        {
            m_prevWorldFromLocal[*index] = m_worldFromLocal[*index];
        }
        m_worldFromLocal[*index] = worldFromLocal[i];
        m_dirtyInstances.set(*index);
    }
}

void RenderScene::setInstanceBones(
    const RenderInstanceHandle handle, const gp::ConstVectorView<math::Matrix3x4F> bones
) noexcept
{
    const UInt32* const index = m_instanceIndices.get(handle);
    if (index == nullptr)
    {
        return;
    }
    gp::Vector<math::Matrix3x4F>& palette = m_bones[*index];
    palette.resize(bones.size());
    for (gp::USize i = 0u; i < bones.size(); ++i)
    {
        palette[i] = bones[i];
    }
    m_dirtyInstances.set(*index);
}

gp::ConstVectorView<math::Matrix3x4F> RenderScene::getInstanceBones(const UInt32 index) const noexcept
{
    if (index >= m_bones.size())
    {
        return {};
    }
    return gp::ConstVectorView<math::Matrix3x4F>(m_bones[index].data(), m_bones[index].size());
}

void RenderScene::removeInstance(const RenderInstanceHandle handle) noexcept
{
    const UInt32* const found = m_instanceIndices.get(handle);
    if (found == nullptr)
    {
        return;
    }
    const UInt32 index = *found;
    const UInt32 last = getInstanceCount() - 1u;

    if (m_materialRuns[index].isValid())
    {
        const memory::OffsetAllocation run = m_materialRuns[index];
        m_materialAllocator.free(run);
    }

    if (index != last)
    {
        // The last instance fills the hole: its handle now points here, and its data must be re-uploaded here.
        *m_instanceIndices.get(m_instanceHandles[last]) = index;
        m_dirtyInstances.set(index);
        m_movedInstances.set(index, m_movedInstances.test(last));
    }
    swapRemove(m_worldFromLocal, index);
    swapRemove(m_prevWorldFromLocal, index);
    swapRemove(m_instanceData, index);
    swapRemove(m_instanceHandles, index);
    swapRemove(m_materialRuns, index);
    swapRemove(m_bones, index);
    m_dirtyInstances.popBack();
    m_movedInstances.popBack();
    static_cast<void>(m_instanceIndices.erase(handle));
}

LightHandle RenderScene::addLight(const GpuLight& light) noexcept
{
    const LightHandle handle = m_lightIndices.insert(static_cast<UInt32>(m_lights.size()));
    m_lights.pushBack(light);
    m_lightHandles.pushBack(handle);
    m_areLightsDirty = true;
    return handle;
}

void RenderScene::updateLight(const LightHandle handle, const GpuLight& light) noexcept
{
    const UInt32* const index = m_lightIndices.get(handle);
    if (index != nullptr)
    {
        m_lights[*index] = light;
        m_areLightsDirty = true;
    }
}

void RenderScene::removeLight(const LightHandle handle) noexcept
{
    const UInt32* const found = m_lightIndices.get(handle);
    if (found == nullptr)
    {
        return;
    }
    const UInt32 index = *found;
    const UInt32 last = static_cast<UInt32>(m_lights.size()) - 1u;
    if (index != last)
    {
        *m_lightIndices.get(m_lightHandles[last]) = index;
    }
    swapRemove(m_lights, index);
    swapRemove(m_lightHandles, index);
    static_cast<void>(m_lightIndices.erase(handle));
    m_areLightsDirty = true;
}

void RenderScene::collectDirtyRanges(gp::Vector<RenderSceneRange>& outRanges) const noexcept
{
    const gp::USize count = m_dirtyInstances.size();
    gp::USize first = m_dirtyInstances.findFirstSet();
    while (first != gp::BitArray<>::npos)
    {
        gp::USize end = m_dirtyInstances.findFirstZero(first);
        end = end == gp::BitArray<>::npos ? count : end;
        outRanges.pushBack(RenderSceneRange{ static_cast<UInt32>(first), static_cast<UInt32>(end - first) });
        first = end < count ? m_dirtyInstances.findFirstSet(end) : gp::BitArray<>::npos;
    }
}

bool RenderScene::areLightsDirty() const noexcept
{
    return m_areLightsDirty;
}

void RenderScene::clearDirty() noexcept
{
    m_dirtyInstances.clearAll();
    m_areLightsDirty = false;
}

UInt32 RenderScene::findInstanceIndex(const RenderInstanceHandle handle) const noexcept
{
    const UInt32* const index = m_instanceIndices.get(handle);
    return index != nullptr ? *index : kInvalidHandleIndex;
}

UInt32 RenderScene::getInstanceCount() const noexcept
{
    return static_cast<UInt32>(m_instanceHandles.size());
}

gp::ConstVectorView<RenderInstanceHandle> RenderScene::getInstanceHandles() const noexcept
{
    return gp::ConstVectorView<RenderInstanceHandle>(m_instanceHandles.data(), m_instanceHandles.size());
}

gp::ConstVectorView<math::Matrix3x4F> RenderScene::getWorldFromLocal() const noexcept
{
    return gp::ConstVectorView<math::Matrix3x4F>(m_worldFromLocal.data(), m_worldFromLocal.size());
}

gp::ConstVectorView<math::Matrix3x4F> RenderScene::getPrevWorldFromLocal() const noexcept
{
    return gp::ConstVectorView<math::Matrix3x4F>(m_prevWorldFromLocal.data(), m_prevWorldFromLocal.size());
}

gp::ConstVectorView<RenderInstanceData> RenderScene::getInstanceData() const noexcept
{
    return gp::ConstVectorView<RenderInstanceData>(m_instanceData.data(), m_instanceData.size());
}

gp::ConstVectorView<MaterialHandle> RenderScene::getMaterialSlots() const noexcept
{
    return gp::ConstVectorView<MaterialHandle>(m_materialSlots.data(), m_materialSlots.size());
}

gp::ConstVectorView<GpuLight> RenderScene::getLights() const noexcept
{
    return gp::ConstVectorView<GpuLight>(m_lights.data(), m_lights.size());
}

template <typename InElementType>
void RenderScene::swapRemove(gp::Vector<InElementType>& array, const UInt32 index) noexcept
{
    if (static_cast<gp::USize>(index) + 1u != array.size())
    {
        array[index] = std::move(array.back());
    }
    array.popBack();
}

}   // namespace gp::renderer
