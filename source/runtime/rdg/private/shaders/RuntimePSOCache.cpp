// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "shaders/RuntimePSOCache.hpp"
#include "device/DynamicRHI.hpp"
#include "shaders/ComputeShader.hpp"
#include "shaders/MeshShader.hpp"
#include "shaders/PixelShader.hpp"
#include "shaders/VertexShader.hpp"
#include "threading/sync/UniqueLock.hpp"

namespace gp::rdg
{

RuntimePSOCache::RuntimePSOCache(const RuntimeShaderRegistry& shaderRegistry) noexcept
    : m_shaderRegistry(&shaderRegistry)
{}

PipelineHandle RuntimePSOCache::registerGraphicsPipeline(
    const rhi::pipeline::GraphicsPipelineStateInitializer& initializer,
    const ShaderAssetHandle vertexShader,
    const ShaderAssetHandle pixelShader
) noexcept
{
    PipelineEntry entry{};
    entry.graphicsInitializer = initializer;
    entry.shaders[0] = vertexShader;
    entry.shaders[1] = pixelShader;
    const gp::thread::ScopedLock<gp::thread::Mutex> lock(m_mutex);
    return m_pipelines.emplace(std::move(entry));
}

PipelineHandle RuntimePSOCache::registerMeshGraphicsPipeline(
    const rhi::pipeline::GraphicsPipelineStateInitializer& initializer,
    const ShaderAssetHandle meshShader,
    const ShaderAssetHandle pixelShader
) noexcept
{
    PipelineEntry entry{};
    entry.graphicsInitializer = initializer;
    entry.shaders[0] = meshShader;
    entry.shaders[1] = pixelShader;
    entry.isMeshPipeline = true;
    const gp::thread::ScopedLock<gp::thread::Mutex> lock(m_mutex);
    return m_pipelines.emplace(std::move(entry));
}

PipelineHandle RuntimePSOCache::registerComputePipeline(
    const ShaderAssetHandle computeShader, const rhi::shader::SpecializationView specializationConstants
) noexcept
{
    PipelineEntry entry{};
    entry.shaders[0] = computeShader;
    entry.isCompute = true;
    if (!specializationConstants.isEmpty())
    {
        entry.computeSpecializationConstants.reserve(specializationConstants.size());
        for (const rhi::shader::SpecializationKey key: specializationConstants)
        {
            entry.computeSpecializationConstants.pushBack(key);
        }
    }
    const gp::thread::ScopedLock<gp::thread::Mutex> lock(m_mutex);
    return m_pipelines.emplace(std::move(entry));
}

bool RuntimePSOCache::unregisterPipeline(const PipelineHandle handle) noexcept
{
    const gp::thread::ScopedLock<gp::thread::Mutex> lock(m_mutex);
    return m_pipelines.erase(handle);
}

void RuntimePSOCache::reset() noexcept
{
    const gp::thread::ScopedLock<gp::thread::Mutex> lock(m_mutex);
    m_pipelines.reset();
}

rhi::pipeline::GraphicsPipelineState* RuntimePSOCache::resolveGraphicsPipeline(const PipelineHandle handle) noexcept
{
    const gp::thread::ScopedLock<gp::thread::Mutex> lock(m_mutex);
    PipelineEntry* const entry = resolveEntryLocked(handle);
    return (entry != nullptr && !entry->isCompute) ? entry->graphicsPipeline.get() : nullptr;
}

rhi::pipeline::ComputePipelineState* RuntimePSOCache::resolveComputePipeline(const PipelineHandle handle) noexcept
{
    const gp::thread::ScopedLock<gp::thread::Mutex> lock(m_mutex);
    PipelineEntry* const entry = resolveEntryLocked(handle);
    return (entry != nullptr && entry->isCompute) ? entry->computePipeline.get() : nullptr;
}

bool RuntimePSOCache::isStale(const PipelineHandle handle) const noexcept
{
    const gp::thread::ScopedLock<gp::thread::Mutex> lock(m_mutex);
    const PipelineEntry* const entry = m_pipelines.get(handle);
    return entry != nullptr && isEntryStale(*entry);
}

gp::UInt64 RuntimePSOCache::getBuildCount() const noexcept
{
    const gp::thread::ScopedLock<gp::thread::Mutex> lock(m_mutex);
    return m_buildCount;
}

gp::USize RuntimePSOCache::getPipelineCount() const noexcept
{
    const gp::thread::ScopedLock<gp::thread::Mutex> lock(m_mutex);
    return m_pipelines.size();
}

bool RuntimePSOCache::isEntryStale(const PipelineEntry& entry) const noexcept
{
    for (gp::UInt32 stage = 0u; stage < kMaxTrackedShaders; ++stage)
    {
        if (m_shaderRegistry->getGeneration(entry.shaders[stage]) != entry.builtGenerations[stage])
        {
            return true;
        }
    }
    // A never-built entry is stale through this loop: live shaders report generation >= 1 against a built `0`.
    return false;
}

void RuntimePSOCache::rebuild(PipelineEntry& entry) noexcept
{
    ++m_buildCount;
    for (gp::UInt32 stage = 0u; stage < kMaxTrackedShaders; ++stage)
    {
        entry.builtGenerations[stage] = m_shaderRegistry->getGeneration(entry.shaders[stage]);
    }

    rhi::DynamicRHI* const rhi = rhi::getDynamicRHI();
    if (rhi == nullptr)
    {
        return;
    }
    if (entry.isCompute)
    {
        rhi::shader::ComputeShader* const computeShader =
            m_shaderRegistry->getShaderAs<rhi::shader::ComputeShader>(entry.shaders[0]);
        if (computeShader == nullptr)
        {
            return;
        }
        rhi::pipeline::ComputePipelineStateRef pipeline{};
        if (entry.computeSpecializationConstants.isEmpty())
        {
            pipeline = rhi->createComputePipelineState(computeShader);
        }
        else
        {
            const rhi::pipeline::ComputePipelineStateInitializer initializer(
                computeShader,
                rhi::shader::SpecializationView(
                    entry.computeSpecializationConstants.data(), entry.computeSpecializationConstants.size()
                )
            );
            pipeline = rhi->createComputePipelineState(initializer);
        }
        if (pipeline.isValid())
        {
            entry.computePipeline = std::move(pipeline);
        }
        return;
    }

    rhi::pipeline::GraphicsPipelineStateInitializer initializer = entry.graphicsInitializer;
    if (entry.isMeshPipeline)
    {
        rhi::shader::MeshShader* const meshShader =
            m_shaderRegistry->getShaderAs<rhi::shader::MeshShader>(entry.shaders[0]);
        if (meshShader == nullptr)
        {
            return;
        }
        initializer.boundShaderState.setMeshShader(meshShader);
    }
    else
    {
        rhi::shader::VertexShader* const vertexShader =
            m_shaderRegistry->getShaderAs<rhi::shader::VertexShader>(entry.shaders[0]);
        if (vertexShader == nullptr)
        {
            return;
        }
        initializer.boundShaderState.setVertexShader(vertexShader);
    }
    initializer.boundShaderState.setPixelShader(
        m_shaderRegistry->getShaderAs<rhi::shader::PixelShader>(entry.shaders[1])
    );
    rhi::pipeline::GraphicsPipelineStateRef pipeline = rhi->createGraphicsPipelineState(initializer);
    if (pipeline.isValid())
    {
        // The previous pipeline drops onto the deletion queue; in-flight command lists still reference it safely.
        entry.graphicsPipeline = std::move(pipeline);
    }
}

RuntimePSOCache::PipelineEntry* RuntimePSOCache::resolveEntryLocked(const PipelineHandle handle) noexcept
{
    PipelineEntry* const entry = m_pipelines.get(handle);
    if (entry != nullptr && isEntryStale(*entry))
    {
        rebuild(*entry);
    }
    return entry;
}

}   // namespace gp::rdg
