// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "execution/RDGHost.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "core/GPUMask.hpp"
#include "debug/RDGDebugDumper.hpp"
#include "debug/RDGGraphSnapshot.hpp"
#include "device/DynamicRHI.hpp"
#include "device/RHIGlobals.hpp"
#include "diagnostics/AssertionMacros.hpp"
#include "hotreload/IRenderFeatureModule.hpp"
#include "logging/LogMacros.hpp"
#include "modules/ModuleManager.hpp"
#include "platforms/base/system/Paths.hpp"
#include "sync/GPUFence.hpp"

namespace gp::rdg
{

RDGHost::~RDGHost() noexcept
{
    shutdown();
}

bool RDGHost::initialize(const RDGHostDesc& desc) noexcept
{
    rhi::DynamicRHI* const rhi = rhi::getDynamicRHI();
    if (m_isInitialized || rhi == nullptr)
    {
        return false;
    }
    if (!m_pagePool.initialize(kArenaPageSize, desc.arenaPageCount, nullptr, "RDGHost.PagePool"))
    {
        return false;
    }
    for (gp::memory::PagedLinearAllocator& arena: m_frameArenas)
    {
        static_cast<void>(arena.initialize(&m_pagePool, nullptr, true, "RDGHost.FrameArena"));
    }
    if (desc.createViewport)
    {
        m_viewport =
            rhi->createViewport(desc.windowHandle, desc.width, desc.height, desc.isFullscreen, desc.backBufferFormat);
        if (!m_viewport.isValid())
        {
            for (gp::memory::PagedLinearAllocator& arena: m_frameArenas)
            {
                arena.reset();
            }
            m_pagePool.reset();
            return false;
        }
    }
    m_frameIndex = 0ULL;
    m_isInitialized = true;
    return true;
}

void RDGHost::shutdown() noexcept
{
    if (!m_isInitialized)
    {
        return;
    }
    if (m_isInFrame)
    {
        // Close the frame without executing: nothing was submitted, so dropping the graph is safe.
        m_builder.endGraph();
        static_cast<void>(m_resourcePool.endFrame());
        m_backBuffer = {};
        m_backBufferHandle = {};
        m_isInFrame = false;
    }
    if (rhi::hasValidDynamicRHI())
    {
        // Pooled resources and the swapchain may still be referenced by in-flight GPU work.
        rhi::command::getImmediateCommandList().blockUntilGPUIdle();
    }
    for (PassTimingFrame& timingFrame: m_passTimingFrames)
    {
        timingFrame = {};
    }
    m_passTimings.clear();
    m_gpuFrameSpanMs = -1.0f;
    for (rhi::sync::GPUFenceRef& fence: m_frameFences)
    {
        fence.reset();
    }
    m_passRegistry.reset();
    m_featureSettings.clear();
    m_psoCache.reset();
    m_shaderRegistry.reset();
    m_resourcePool.shutdown();
    m_viewport = {};
    for (gp::memory::PagedLinearAllocator& arena: m_frameArenas)
    {
        arena.reset();
    }
    m_pagePool.reset();
    m_isInitialized = false;
}

RDGBuilder& RDGHost::beginFrame() noexcept
{
    GP_CHECKF(m_isInitialized && !m_isInFrame, "RDGHost::beginFrame() requires an initialized host between frames.");
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    cmdList.beginFrame();
    if (m_viewport.isValid())
    {
        cmdList.beginDrawingViewport(m_viewport.get(), nullptr);
    }

    // The arena was last used three frames ago; `endFrame()` paced that frame out, so its pages are free to reuse.
    gp::memory::PagedLinearAllocator& arena = m_frameArenas[m_frameIndex % kMaxFramesInFlight];
    arena.reset();
    m_resourcePool.beginFrame(m_frameIndex);
    m_builder.beginGraph(arena, m_frameIndex);

    if (m_viewport.isValid())
    {
        m_backBuffer = rhi::getDynamicRHI()->getViewportBackBuffer(m_viewport.get());
        if (m_backBuffer.isValid())
        {
            m_backBufferHandle = m_builder.importExternalTexture(
                "BackBuffer", m_backBuffer.get(), rhi::sync::ResourceAccess::Present, rhi::sync::ResourceAccess::Present
            );
        }
    }
    m_passRegistry.addPasses(m_builder, m_backBufferHandle);
    m_isInFrame = true;
    return m_builder;
}

bool RDGHost::endFrame(gp::thread::JobSystem* const jobSystem, const bool present, const bool lockToVsync) noexcept
{
    GP_CHECKF(m_isInFrame, "RDGHost::endFrame() without a matching beginFrame().");
    if (!m_isInFrame)
    {
        return false;
    }

    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    // An empty frame is valid: the imported backbuffer stays `Present` and is presented as is.
    const RDGCompileStatus status = m_builder.compile(m_resourcePool, cmdList).status;
    // Before `execute()`, which consumes each pass's barrier list.
    PassTimingFrame* timingFrame = nullptr;
    if (status == RDGCompileStatus::Success && m_isGraphSnapshotEnabled)
    {
        RDGDebugDumper::captureSnapshot(m_builder, m_frameIndex, m_graphSnapshot);
        timingFrame = armPassTimings();
    }
    const bool executed = status == RDGCompileStatus::EmptyGraph ||
                          (status == RDGCompileStatus::Success && m_builder.execute(cmdList, jobSystem));
    if (timingFrame != nullptr)
    {
        // Unexecuted queries never complete; reading them would wait forever.
        timingFrame->isPending = executed;
    }
    // `r.RDG.Dump`: the compiled graph stays readable until `endGraph()`.
    if (status == RDGCompileStatus::Success && RDGDebugDumper::consumeDumpRequest())
    {
        const gp::PathBuffer dumpDir =
            gp::platform::Paths::combine(gp::platform::Paths::executableDir(), gp::StringView("rdg-dump"));
        if (!RDGDebugDumper::dumpToDirectory(m_builder, dumpDir.view(), m_frameIndex))
        {
            GP_LOG_ERROR(LogRDG, "r.RDG.Dump: could not write the dump to '{}'.", dumpDir.view());
        }
    }
    if (m_viewport.isValid())
    {
        cmdList.endDrawingViewport(m_viewport.get(), present, lockToVsync);
    }
    signalFrameFence(cmdList);
    cmdList.endFrame();
    waitForPreviousFrameFence(cmdList);

    m_builder.endGraph();
    static_cast<void>(m_resourcePool.endFrame());
    m_backBuffer = {};
    m_backBufferHandle = {};
    m_isInFrame = false;
    ++m_frameIndex;
    return executed;
}

void RDGHost::signalFrameFence(rhi::command::CommandListImmediate& cmdList) noexcept
{
    rhi::sync::GPUFenceRef& fence = m_frameFences[m_frameIndex % kFrameFenceCount];
    if (!fence.isValid())
    {
        fence = rhi::getDynamicRHI()->createGPUFence("RDGHost.FrameFence");
    }
    if (fence.isValid())
    {
        fence->clear();
        cmdList.writeGPUFence(fence.get());
    }
}

void RDGHost::waitForPreviousFrameFence(rhi::command::CommandListImmediate& cmdList) noexcept
{
    const rhi::sync::GPUFenceRef& previous = m_frameFences[(m_frameIndex + kFrameFenceCount - 1u) % kFrameFenceCount];
    if (previous.isValid())
    {
        cmdList.enqueueLambda(
            [previous](rhi::command::CommandListImmediate& executingCmdList) noexcept -> void
        {
            previous->wait(executingCmdList, rhi::GPUMask::gpu0());
        }
        );
    }
}

RDGHost::PassTimingFrame* RDGHost::armPassTimings() noexcept
{
    rhi::DynamicRHI* const rhi = rhi::getDynamicRHI();
    if (rhi == nullptr || !rhi::getRHIGlobals().supportsTimestampQueries)
    {
        return nullptr;
    }

    const gp::Float64 tickToMs = rhi->getTimestampPeriodNanoseconds() * 1.0e-6;

    // Oldest first, so `m_passTimings` ends up holding the newest finished frame. Slot `age == kMaxFramesInFlight`
    // is this frame's own slot, last used `kMaxFramesInFlight` frames ago.
    for (gp::UInt32 age = kMaxFramesInFlight; age > 0u; --age)
    {
        PassTimingFrame& frame = m_passTimingFrames[(m_frameIndex + kMaxFramesInFlight - age) % kMaxFramesInFlight];
        if (!frame.isPending)
        {
            continue;
        }
        bool isReady = true;
        gp::UInt64 minBeginTick = ~0ULL;
        gp::UInt64 maxEndTick = 0ULL;
        for (gp::USize i = 0u; i < frame.passNames.size() && isReady; ++i)
        {
            gp::UInt64 beginTick = 0ULL;
            gp::UInt64 endTick = 0ULL;
            isReady = rhi->getRenderQueryRawResult(frame.queryPointers[2u * i], beginTick, false) &&
                      rhi->getRenderQueryRawResult(frame.queryPointers[2u * i + 1u], endTick, false);
            if (isReady)
            {
                if (beginTick < minBeginTick)
                {
                    minBeginTick = beginTick;
                }
                if (endTick > maxEndTick)
                {
                    maxEndTick = endTick;
                }
            }
        }
        if (!isReady)
        {
            continue;
        }
        m_passTimings.clear();
        if (frame.passNames.isEmpty() || minBeginTick == ~0ULL)
        {
            m_gpuFrameSpanMs = -1.0f;
        }
        else
        {
            const gp::UInt64 spanTicks = maxEndTick > minBeginTick ? maxEndTick - minBeginTick : 0ULL;
            m_gpuFrameSpanMs = static_cast<gp::Float32>(static_cast<gp::Float64>(spanTicks) * tickToMs);
            for (gp::USize i = 0u; i < frame.passNames.size(); ++i)
            {
                gp::UInt64 beginTick = 0ULL;
                gp::UInt64 endTick = 0ULL;
                static_cast<void>(rhi->getRenderQueryRawResult(frame.queryPointers[2u * i], beginTick, false));
                static_cast<void>(rhi->getRenderQueryRawResult(frame.queryPointers[2u * i + 1u], endTick, false));
                const gp::UInt64 beginOffset = beginTick > minBeginTick ? beginTick - minBeginTick : 0ULL;
                const gp::UInt64 endOffset = endTick > minBeginTick ? endTick - minBeginTick : beginOffset;
                const gp::UInt64 elapsed = endTick > beginTick ? endTick - beginTick : 0ULL;
                m_passTimings.pushBack(
                    RDGPassTiming{
                      .name = frame.passNames[i],
                      .milliseconds = static_cast<gp::Float32>(static_cast<gp::Float64>(elapsed) * tickToMs),
                      .beginMilliseconds = static_cast<gp::Float32>(static_cast<gp::Float64>(beginOffset) * tickToMs),
                      .endMilliseconds = static_cast<gp::Float32>(static_cast<gp::Float64>(endOffset) * tickToMs) }
                );
            }
        }
        frame.isPending = false;
    }

    m_graphSnapshot.gpuFrameSpanMilliseconds = m_gpuFrameSpanMs;
    applySnapshotPassTimings(
        m_graphSnapshot, gp::ConstVectorView<RDGPassTiming>(m_passTimings.data(), m_passTimings.size())
    );
    resolveSnapshotScopeTimings(m_graphSnapshot);

    PassTimingFrame& frame = m_passTimingFrames[m_frameIndex % kMaxFramesInFlight];
    if (frame.isPending)
    {
        return nullptr;
    }
    const gp::UInt32 queryCount = 2u * m_graphSnapshot.livePassCount;
    while (frame.queries.size() < queryCount)
    {
        rhi::sync::RenderQueryRef query = rhi->createRenderQuery(rhi::sync::RenderQueryType::AbsoluteTime);
        if (!query.isValid())
        {
            return nullptr;
        }
        frame.queries.pushBack(static_cast<rhi::sync::RenderQueryRef&&>(query));
    }
    frame.queryPointers.clear();
    for (gp::UInt32 i = 0u; i < queryCount; ++i)
    {
        frame.queryPointers.pushBack(frame.queries[i].get());
    }
    // The snapshot lists live passes first, in execution order: the same order `execute()` times them in.
    frame.passNames.clear();
    for (gp::UInt32 i = 0u; i < m_graphSnapshot.livePassCount; ++i)
    {
        frame.passNames.pushBack(m_graphSnapshot.passes[i].name);
    }
    m_builder.setPassTimestampQueries(frame.queryPointers.data());
    return &frame;
}

bool RDGHost::renderFrame(
    gp::thread::JobSystem* const jobSystem,
    const RDGBuildFunction build,
    void* const userData,
    const bool present,
    const bool lockToVsync
) noexcept
{
    RDGBuilder& builder = beginFrame();
    if (build != nullptr)
    {
        build(builder, m_backBufferHandle, userData);
    }
    return endFrame(jobSystem, present, lockToVsync);
}

gp::UInt32 RDGHost::tickHotReload(const gp::UInt64 timestampNs) noexcept
{
    GP_CHECKF(!m_isInFrame, "RDGHost::tickHotReload() must run between frames.");
    if (m_shaderReloadBridge == nullptr || m_isInFrame)
    {
        return 0u;
    }
    m_shaderReloadBridge->tick(timestampNs);
    m_reloadEvents.clear();
    m_reloadErrors.clear();
    m_shaderReloadBridge->pollReloadEvents(m_reloadEvents);
    m_shaderReloadBridge->pollErrorEvents(m_reloadErrors);

    gp::UInt32 swapped = 0u;
    for (const ShaderReloadEvent& event: m_reloadEvents)
    {
        if (m_shaderRegistry.replaceShader(event.shader, event.bytecode, event.hash, event.bindings))
        {
            ++swapped;
        }
        else
        {
            GP_LOG_ERROR(
                LogRDG,
                "Shader hot reload: entry {} could not be swapped; keeping the previous shader.",
                event.shader.index
            );
        }
    }
    for (const ShaderReloadError& error: m_reloadErrors)
    {
        GP_LOG_ERROR(
            LogRDG,
            "Shader hot reload: entry {} failed to compile; keeping the previous shader. {}",
            error.shader.index,
            error.message
        );
    }
    return swapped;
}

RDGFeatureId RDGHost::makeFeatureId(const gp::StringView moduleName) noexcept
{
    gp::PathBuffer canonical{};
    static_cast<void>(gp::modules::ModuleManager::normalizeModuleName(moduleName, &canonical));
    return gp::hashing::Fnv1a64::hash(canonical.view().data(), canonical.view().size());
}

IRenderFeatureModule*
    RDGHost::addFeatureModule(gp::modules::ModuleManager& moduleManager, const gp::StringView moduleName) noexcept
{
    GP_CHECKF(!m_isInFrame, "RDGHost::addFeatureModule() must run between frames.");
    IRenderFeatureModule* const module = IRenderFeatureModule::cast(moduleManager.loadModule(moduleName));
    if (module == nullptr || m_isInFrame)
    {
        return nullptr;
    }
    attachFeature(*module, makeFeatureId(moduleName));
    return module;
}

bool RDGHost::removeFeatureModule(gp::modules::ModuleManager& moduleManager, const gp::StringView moduleName) noexcept
{
    GP_CHECKF(!m_isInFrame, "RDGHost::removeFeatureModule() must run between frames.");
    IRenderFeatureModule* const module = IRenderFeatureModule::cast(moduleManager.getModule(moduleName));
    if (module == nullptr || m_isInFrame)
    {
        return false;
    }
    detachFeature(*module, makeFeatureId(moduleName));
    return true;
}

IRenderFeatureModule*
    RDGHost::reloadFeatureModule(gp::modules::ModuleManager& moduleManager, const gp::StringView moduleName) noexcept
{
    GP_CHECKF(!m_isInFrame, "RDGHost::reloadFeatureModule() must run between frames.");
    IRenderFeatureModule* const outgoing = IRenderFeatureModule::cast(moduleManager.getModule(moduleName));
    if (outgoing == nullptr || m_isInFrame)
    {
        return nullptr;
    }

    // Between frames no graph is open and parallel recording has joined; the GPU may still replay command lists that
    // were recorded by the outgoing module's callbacks, so drain it before the code goes away.
    if (rhi::hasValidDynamicRHI())
    {
        rhi::command::getImmediateCommandList().blockUntilGPUIdle();
    }
    const RDGFeatureId feature = makeFeatureId(moduleName);
    detachFeature(*outgoing, feature);

    IRenderFeatureModule* const incoming = IRenderFeatureModule::cast(moduleManager.reloadModule(moduleName));
    if (incoming == nullptr)
    {
        GP_LOG_ERROR(LogRDG, "Render feature '{}' failed to reload; its passes stay disabled.", moduleName);
        return nullptr;
    }
    attachFeature(*incoming, feature);
    return incoming;
}

void RDGHost::detachFeature(IRenderFeatureModule& module, const RDGFeatureId feature) noexcept
{
    FeatureSettings* saved = nullptr;
    for (FeatureSettings& settings: m_featureSettings)
    {
        if (settings.feature == feature)
        {
            saved = &settings;
            break;
        }
    }
    if (saved == nullptr)
    {
        saved = &m_featureSettings.emplaceBack();
        saved->feature = feature;
    }
    // Copied into host memory: the module's own bytes vanish with its image.
    const gp::ConstVectorView<gp::UInt8> bytes = module.getSettings();
    saved->version = module.getSettingsVersion();
    saved->bytes.clear();
    for (const gp::UInt8 byte: bytes)
    {
        saved->bytes.pushBack(byte);
    }

    module.unregisterPasses(*this, feature);
    static_cast<void>(m_passRegistry.unregisterFeature(feature));
}

void RDGHost::attachFeature(IRenderFeatureModule& module, const RDGFeatureId feature) noexcept
{
    module.registerPasses(*this, feature);
    for (const FeatureSettings& settings: m_featureSettings)
    {
        if (settings.feature != feature)
        {
            continue;
        }
        if (settings.version == module.getSettingsVersion())
        {
            module.restoreSettings(gp::ConstVectorView<gp::UInt8>(settings.bytes.data(), settings.bytes.size()));
        }
        else
        {
            GP_LOG_WARNING(
                LogRDG,
                "Render feature settings version changed ({} -> {}); starting from defaults.",
                settings.version,
                module.getSettingsVersion()
            );
        }
        break;
    }
}

void RDGHost::resizeViewport(const gp::UInt32 width, const gp::UInt32 height, const bool isFullscreen) noexcept
{
    GP_CHECKF(!m_isInFrame, "RDGHost::resizeViewport() must run between frames.");
    if (m_viewport.isValid())
    {
        rhi::getDynamicRHI()->resizeViewport(m_viewport.get(), width, height, isFullscreen);
    }
}

rhi::presentation::Viewport* RDGHost::getViewport() const noexcept
{
    return m_viewport.get();
}

const gp::memory::PagedLinearAllocator& RDGHost::getFrameArena(const gp::UInt32 slot) const noexcept
{
    GP_CHECKF(slot < kMaxFramesInFlight, "Frame arena slot {} out of range.", slot);
    return m_frameArenas[slot % kMaxFramesInFlight];
}

gp::UInt32 RDGHost::getLeasedArenaPageCount() const noexcept
{
    gp::UInt32 pages = 0u;
    for (const gp::memory::PagedLinearAllocator& arena: m_frameArenas)
    {
        pages += arena.getTotalPageCount();
    }
    return pages;
}

}   // namespace gp::rdg
