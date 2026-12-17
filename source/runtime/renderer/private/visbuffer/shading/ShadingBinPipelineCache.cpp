// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "visbuffer/shading/ShadingBinPipelineCache.hpp"
#include "device/DynamicRHI.hpp"
#include "memory/MemoryOrder.hpp"
#include "pipeline/GraphicsPipelineStateDesc.hpp"
#include "platforms/base/system/Futex.hpp"
#include "platforms/base/system/Thread.hpp"
#include "threading/sync/UniqueLock.hpp"

namespace gp::renderer
{

ShadingBinPipelineCache::~ShadingBinPipelineCache() noexcept
{
    shutdown();
}

bool ShadingBinPipelineCache::initialize(rhi::shader::ComputeShader* const shadeShader) noexcept
{
    shutdown();
    if (shadeShader == nullptr || rhi::getDynamicRHI() == nullptr)
    {
        return false;
    }

    m_shader = rhi::shader::ComputeShaderRef(shadeShader, gp::kRetainRef);
    m_shutdownRequested.store(false, gp::memory::MemoryOrder::Relaxed);
    m_wakeEpoch.store(0u, gp::memory::MemoryOrder::Relaxed);
    m_pendingCount.store(0u, gp::memory::MemoryOrder::Relaxed);
    m_readyCount.store(0u, gp::memory::MemoryOrder::Relaxed);
    m_backgroundCompileCount.store(0u, gp::memory::MemoryOrder::Relaxed);
    m_fallbackDispatchCount.store(0u, gp::memory::MemoryOrder::Relaxed);
    for (UInt32 i = 0u; i < kVariantCount; ++i)
    {
        m_slotStates[i].store(static_cast<UInt32>(SlotState::Empty), gp::memory::MemoryOrder::Relaxed);
        m_slotPipelines[i].reset();
    }

    const ShadingBinFeatureDomain skyDomain = makeSkyShadingBinDomain();
    const ShadingBinFeatureDomain fallbackDomain = makeFallbackShadingBinDomain();
    m_skyPipeline = compileSpecializedPipeline(skyDomain);
    m_fallbackPipeline = compileSpecializedPipeline(fallbackDomain);
    if (!m_skyPipeline.isValid() || !m_fallbackPipeline.isValid())
    {
        shutdown();
        return false;
    }

    const UInt32 skyId = skyDomain.toSpecializationId();
    const UInt32 fallbackId = fallbackDomain.toSpecializationId();
    m_slotPipelines[skyId] = m_skyPipeline;
    m_slotStates[skyId].store(static_cast<UInt32>(SlotState::Ready), gp::memory::MemoryOrder::Release);
    m_slotPipelines[fallbackId] = m_fallbackPipeline;
    m_slotStates[fallbackId].store(static_cast<UInt32>(SlotState::Ready), gp::memory::MemoryOrder::Release);
    m_readyCount.store(2u, gp::memory::MemoryOrder::Release);

    m_worker = gp::makeUnique<gp::platform::ScopedThread>(
        [this]() noexcept -> void
    {
        workerLoop();
    }
    );
    m_isInitialized = true;
    return true;
}

void ShadingBinPipelineCache::shutdown() noexcept
{
    if (m_worker.isValid())
    {
        m_shutdownRequested.store(true, gp::memory::MemoryOrder::Release);
        m_wakeEpoch.fetchAdd(1u, gp::memory::MemoryOrder::Release);
        gp::platform::Futex::wakeAll(m_wakeEpoch);
        m_worker->join();
        m_worker.reset();
    }

    {
        const gp::thread::ScopedLock<gp::thread::Mutex> lock(m_queueMutex);
        m_pendingQueue.clear();
    }

    for (UInt32 i = 0u; i < kVariantCount; ++i)
    {
        m_slotPipelines[i].reset();
        m_slotStates[i].store(static_cast<UInt32>(SlotState::Empty), gp::memory::MemoryOrder::Relaxed);
    }
    m_skyPipeline.reset();
    m_fallbackPipeline.reset();
    {
        const gp::thread::ScopedLock<gp::thread::Mutex> lock(m_compiledMutex);
        m_compiledPipelines.clear();
    }
    m_shader.reset();
    m_pendingCount.store(0u, gp::memory::MemoryOrder::Relaxed);
    m_readyCount.store(0u, gp::memory::MemoryOrder::Relaxed);
    m_isInitialized = false;
}

void ShadingBinPipelineCache::requestPrecompile(const ShadingBinFeatureDomain& domain) noexcept
{
    if (!m_isInitialized)
    {
        return;
    }
    const UInt32 specId = domain.toSpecializationId();
    if (m_slotStates[specId].load(gp::memory::MemoryOrder::Acquire) != static_cast<UInt32>(SlotState::Empty))
    {
        return;
    }

    bool didEnqueue = false;
    {
        const gp::thread::ScopedLock<gp::thread::Mutex> lock(m_queueMutex);
        if (m_slotStates[specId].load(gp::memory::MemoryOrder::Relaxed) == static_cast<UInt32>(SlotState::Empty))
        {
            m_slotStates[specId].store(static_cast<UInt32>(SlotState::Queued), gp::memory::MemoryOrder::Release);
            m_pendingQueue.pushBack(domain);
            m_pendingCount.fetchAdd(1u, gp::memory::MemoryOrder::Release);
            didEnqueue = true;
        }
    }
    if (didEnqueue)
    {
        m_wakeEpoch.fetchAdd(1u, gp::memory::MemoryOrder::Release);
        gp::platform::Futex::wakeOne(m_wakeEpoch);
    }
}

rhi::pipeline::ComputePipelineState*
    ShadingBinPipelineCache::resolvePipeline(const ShadingBinFeatureDomain& domain, bool& outUsedFallback) noexcept
{
    outUsedFallback = false;
    if (!m_isInitialized)
    {
        return nullptr;
    }

    const UInt32 specId = domain.toSpecializationId();
    const UInt32 state = m_slotStates[specId].load(gp::memory::MemoryOrder::Acquire);
    if (state == static_cast<UInt32>(SlotState::Ready))
    {
        return m_slotPipelines[specId].get();
    }

    if (state == static_cast<UInt32>(SlotState::Empty))
    {
        requestPrecompile(domain);
    }

    outUsedFallback = true;
    m_fallbackDispatchCount.fetchAdd(1u, gp::memory::MemoryOrder::Relaxed);
    return domain.get<ShadingBinSpecIsSky>() ? m_skyPipeline.get() : m_fallbackPipeline.get();
}

void ShadingBinPipelineCache::waitUntilIdle() noexcept
{
    while (m_pendingCount.load(gp::memory::MemoryOrder::Acquire) > 0u)
    {
        gp::platform::Thread::yieldExecution();
    }
}

ShadingBinPipelineStats ShadingBinPipelineCache::getStats() const noexcept
{
    ShadingBinPipelineStats stats{};
    stats.readyPipelineCount = m_readyCount.load(gp::memory::MemoryOrder::Acquire);
    stats.pendingCompileCount = m_pendingCount.load(gp::memory::MemoryOrder::Acquire);
    stats.backgroundCompileCount = m_backgroundCompileCount.load(gp::memory::MemoryOrder::Relaxed);
    stats.fallbackDispatchCount = m_fallbackDispatchCount.load(gp::memory::MemoryOrder::Relaxed);
    return stats;
}

rhi::pipeline::ComputePipelineStateRef
    ShadingBinPipelineCache::compileSpecializedPipeline(const ShadingBinFeatureDomain& domain) const noexcept
{
    return createSpecializedPipeline(m_shader.get(), domain);
}

rhi::pipeline::ComputePipelineState* ShadingBinPipelineCache::resolveCompiledPipeline(
    rhi::shader::ComputeShader* const shader, const ShadingBinFeatureDomain& domain
) noexcept
{
    if (shader == nullptr)
    {
        return nullptr;
    }

    const UInt32 specializationId = domain.toSpecializationId();
    const gp::thread::ScopedLock<gp::thread::Mutex> lock(m_compiledMutex);
    for (const CompiledPipeline& entry: m_compiledPipelines)
    {
        if (entry.shader.get() == shader && entry.specializationId == specializationId)
        {
            return entry.pipeline.get();
        }
    }

    CompiledPipeline& entry = m_compiledPipelines.emplaceBack();
    entry.shader = rhi::shader::ComputeShaderRef(shader, gp::kRetainRef);
    entry.specializationId = specializationId;
    entry.pipeline = createSpecializedPipeline(shader, domain);
    return entry.pipeline.get();
}

rhi::pipeline::ComputePipelineStateRef ShadingBinPipelineCache::createSpecializedPipeline(
    rhi::shader::ComputeShader* const shader, const ShadingBinFeatureDomain& domain
) noexcept
{
    rhi::DynamicRHI* const rhi = rhi::getDynamicRHI();
    if (rhi == nullptr || shader == nullptr)
    {
        return {};
    }
    rhi::shader::SpecializationContainer constants{};
    constants.reserve(ShadingBinFeatureDomain::kSpecializationCount);
    domain.collectSpecializationConstants(constants);
    const rhi::pipeline::ComputePipelineStateInitializer initializer(
        shader, rhi::shader::SpecializationView(constants.data(), constants.size())
    );
    return rhi->createComputePipelineState(initializer);
}

void ShadingBinPipelineCache::workerLoop() noexcept
{
    while (true)
    {
        ShadingBinFeatureDomain domain{};
        bool hasWork = false;
        UInt32 observedEpoch = m_wakeEpoch.load(gp::memory::MemoryOrder::Acquire);

        {
            const gp::thread::ScopedLock<gp::thread::Mutex> lock(m_queueMutex);
            if (!m_pendingQueue.isEmpty())
            {
                domain = m_pendingQueue.back();
                m_pendingQueue.popBack();
                hasWork = true;
            }
        }

        if (!hasWork)
        {
            if (m_shutdownRequested.load(gp::memory::MemoryOrder::Acquire))
            {
                break;
            }
            static_cast<void>(gp::platform::Futex::waitOnAddress(m_wakeEpoch, observedEpoch));
            continue;
        }

        const UInt32 specId = domain.toSpecializationId();
        rhi::pipeline::ComputePipelineStateRef pipeline = compileSpecializedPipeline(domain);
        if (pipeline.isValid())
        {
            m_slotPipelines[specId] = std::move(pipeline);
            m_slotStates[specId].store(static_cast<UInt32>(SlotState::Ready), gp::memory::MemoryOrder::Release);
            m_readyCount.fetchAdd(1u, gp::memory::MemoryOrder::Release);
            m_backgroundCompileCount.fetchAdd(1u, gp::memory::MemoryOrder::Relaxed);
        }
        else
        {
            m_slotStates[specId].store(static_cast<UInt32>(SlotState::Failed), gp::memory::MemoryOrder::Release);
        }
        m_pendingCount.fetchSub(1u, gp::memory::MemoryOrder::Release);
    }
}

}   // namespace gp::renderer
