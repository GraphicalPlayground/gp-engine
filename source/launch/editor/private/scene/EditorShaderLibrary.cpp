// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "EditorShaderLibrary.hpp"
#include "device/DynamicRHI.hpp"
#include "device/RHIGlobals.hpp"
#include "EditorLog.hpp"
#include "execution/RDGHost.hpp"
#include "modules/ModuleManager.hpp"
#include "platforms/base/system/FileSystem.hpp"
#include "platforms/base/system/Paths.hpp"
#include "reflection/ShaderReflectionBridge.hpp"
#include "ShaderCEnums.hpp"
#include "ShaderCModuleDiscovery.hpp"
#include "ShaderCompileDesc.hpp"
#include "ShaderFormatRegistry.hpp"
#include "shaders/RuntimeShaderRegistry.hpp"

namespace gp::editor
{

namespace
{

/// @brief Logs every diagnostic of one compile.
/// @param[in] label Human-readable shader label (e.g. `"GBuffer.hlsl:mainPS"`).
/// @param[in] result Completed compilation result.
void logShaderDiagnostics(const gp::StringView label, const gp::shaderc::ShaderCompileResult& result) noexcept
{
    const gp::ConstVectorView<gp::shaderc::ShaderDiagnostic> entries = result.diagnostics.getDiagnostics();
    for (gp::USize i = 0u; i < entries.size(); ++i)
    {
        const gp::shaderc::ShaderDiagnostic& diag = entries[i];
        if (diag.isError())
        {
            GP_LOG_ERROR(
                LogEditor, "Shader '{}' ({}:{}:{}): {}", label, diag.filePath, diag.line, diag.column, diag.message
            );
        }
        else if (diag.isWarning())
        {
            GP_LOG_WARNING(
                LogEditor, "Shader '{}' ({}:{}:{}): {}", label, diag.filePath, diag.line, diag.column, diag.message
            );
        }
    }
}

/// @brief Locates the physical shader root, preferring `<repo>/source/shaders` over packaged content.
/// @details Walks up to 4 parent directories from `Paths::executableDir()` looking for
///          `source/shaders/private/deferred/GBuffer.hlsl`, so live edits in a checkout trigger hot reload. Falls back
///          to
///          `<executableDir>/content/shaders` outside a source checkout. The `rendercore` layout headers live with
///          their module (`source/runtime/rendercore/shaders`), or under `content/shaders/rendercore` when packaged.
/// @param[out] outPhysicalRoot Receives the directory mounted at `kShaderMount`.
/// @param[out] outRenderCoreRoot Receives the directory mounted at `kRenderCoreMount`.
/// @param[out] outVirtualDirectory Receives the virtual directory of the `.hlsl` files, with a trailing slash.
/// @return True if a root containing `GBuffer.hlsl` was found.
[[nodiscard]] bool resolveShaderRoot(
    gp::String& outPhysicalRoot, gp::String& outRenderCoreRoot, gp::String& outVirtualDirectory
) noexcept
{
    gp::String currentDir(gp::platform::Paths::executableDir());
    while (currentDir.size() > 1u &&
           (currentDir[currentDir.size() - 1u] == '/' || currentDir[currentDir.size() - 1u] == '\\'))
    {
        currentDir.popBack();
    }

    gp::String probeDir = currentDir;
    for (gp::UInt32 depth = 0u; depth <= 4u; ++depth)
    {
        gp::String candidateRoot = probeDir;
        candidateRoot.append("/source/shaders");
        gp::String candidateFile = candidateRoot;
        candidateFile.append("/private/deferred/GBuffer.hlsl");
        if (gp::platform::FileSystem::isFile(candidateFile))
        {
            outRenderCoreRoot = probeDir;
            outRenderCoreRoot.append("/source/runtime/rendercore/shaders");
            outPhysicalRoot = std::move(candidateRoot);
            outVirtualDirectory = gp::String("/Engine/Shaders/private/");
            return true;
        }

        const gp::USize lastSlash = probeDir.findLastOf("/\\");
        if (lastSlash == gp::String::npos || lastSlash == 0u)
        {
            break;
        }
        probeDir.resize(lastSlash);
    }

    gp::String fallbackRoot = currentDir;
    fallbackRoot.append("/content/shaders");
    gp::String fallbackFile = fallbackRoot;
    fallbackFile.append("/deferred/GBuffer.hlsl");
    if (gp::platform::FileSystem::isFile(fallbackFile))
    {
        outRenderCoreRoot = fallbackRoot;
        outRenderCoreRoot.append("/rendercore");
        outPhysicalRoot = std::move(fallbackRoot);
        outVirtualDirectory = gp::String("/Engine/Shaders/");
        return true;
    }
    return false;
}

/// @brief Virtual mount of the engine shader sources.
constexpr const char* kShaderMount = "/Engine/Shaders";

/// @brief Virtual mount of the `rendercore` GPU layout headers (`RenderCoreLayouts.hlsli`).
constexpr const char* kRenderCoreMount = "/Engine/RenderCore";

}   // namespace

bool EditorShaderLibrary::initialize(
    gp::rdg::RDGHost& host, gp::modules::ModuleManager& moduleManager, gp::thread::JobSystem* const jobSystem
) noexcept
{
    gp::rhi::DynamicRHI* const activeRHI = gp::rhi::getDynamicRHI();
    if (activeRHI == nullptr)
    {
        return false;
    }

    gp::String physicalRoot{};
    gp::String renderCoreRoot{};
    if (!resolveShaderRoot(physicalRoot, renderCoreRoot, m_virtualDirectory))
    {
        GP_LOG_ERROR(LogEditor, "Failed to locate the engine shaders under source/shaders or content/shaders.");
        return false;
    }
    if (!gp::shaderc::loadShaderFormatModuleForInterface(activeRHI->getInterfaceType(), m_targetFormat, moduleManager))
    {
        GP_LOG_ERROR(LogEditor, "Failed to load the shader compiler module for RHI '{}'.", activeRHI->getName());
        return false;
    }
    if (!m_includeResolver.mountDirectory(kShaderMount, physicalRoot) ||
        !m_includeResolver.mountDirectory(kRenderCoreMount, renderCoreRoot))
    {
        GP_LOG_ERROR(LogEditor, "Failed to mount shader source directories '{}' / '{}'.", physicalRoot, renderCoreRoot);
        return false;
    }

    gp::shaderc::ShaderCacheConfig cacheConfig{};
    cacheConfig.enableMemoryCache = true;
    const gp::String tempDir(gp::platform::Paths::tempDir());
    cacheConfig.enableDiskCache = !tempDir.isEmpty();
    if (cacheConfig.enableDiskCache)
    {
        cacheConfig.diskCacheDirectory = tempDir;
        cacheConfig.diskCacheDirectory.append("/gp-shaderc-cache");
    }
    if (!m_shaderCache.initialize(cacheConfig))
    {
        GP_LOG_WARNING(LogEditor, "ShaderCache L2 disk init failed; continuing with L1/uncached compilation.");
    }

    gp::shaderc::ShaderCompilerManagerConfig managerConfig{};
    managerConfig.formatRegistry = &gp::shaderc::ShaderFormatRegistry::get();
    managerConfig.includeResolver = &m_includeResolver;
    managerConfig.shaderCache = &m_shaderCache;
    managerConfig.dependencyGraph = &m_dependencyGraph;
    managerConfig.jobSystem = jobSystem;
    m_compilerManager.initialize(managerConfig);

    m_fileWatcher.setPollIntervalNs(gp::shaderc::PollingShaderFileWatcher::kDefaultPollIntervalNs);
    if (!m_fileWatcher.addWatchRoot(kShaderMount, physicalRoot) ||
        !m_fileWatcher.addWatchRoot(kRenderCoreMount, renderCoreRoot))
    {
        GP_LOG_WARNING(
            LogEditor, "Failed to watch shader directories '{}' / '{}' for hot-reload.", physicalRoot, renderCoreRoot
        );
    }

    gp::shaderc::ShaderHotReloadConfig hotReloadConfig{};
    hotReloadConfig.debounceWindowNs = 100'000'000ULL;
    hotReloadConfig.enableContentHashFilter = true;
    m_hotReload.initialize(m_compilerManager, m_dependencyGraph, &m_includeResolver, &m_fileWatcher, hotReloadConfig);

    m_host = &host;
    GP_LOG_INFO(LogEditor, "Compiling shaders from '{}' (hot-reload active).", physicalRoot);

    using gp::rhi::shader::ShaderFrequency;
    gp::renderer::DeferredRendererShaders& shaders = m_deferredShaders;
    shaders.depthPrePassVS = compileAndRegister("deferred/DepthPrePass.hlsl", "mainVS", ShaderFrequency::Vertex);
    shaders.depthPrePassPS = compileAndRegister("deferred/DepthPrePass.hlsl", "mainPS", ShaderFrequency::Pixel);
    shaders.gbufferVS = compileAndRegister("deferred/GBuffer.hlsl", "mainVS", ShaderFrequency::Vertex);
    shaders.gbufferPS = compileAndRegister("deferred/GBuffer.hlsl", "mainPS", ShaderFrequency::Pixel);
    shaders.velocityVS = compileAndRegister("deferred/Velocity.hlsl", "mainVS", ShaderFrequency::Vertex);
    shaders.velocityPS = compileAndRegister("deferred/Velocity.hlsl", "mainPS", ShaderFrequency::Pixel);
    shaders.skyIBLCS = compileAndRegister("lighting/SkyIBL.hlsl", "mainCS", ShaderFrequency::Compute);
    shaders.lightCullCS = compileAndRegister("lighting/LightCull.hlsl", "mainCS", ShaderFrequency::Compute);
    shaders.ssaoCS = compileAndRegister("postprocess/SSAO.hlsl", "mainCS", ShaderFrequency::Compute);
    shaders.ssaoBlurCS = compileAndRegister("postprocess/SSAOBlur.hlsl", "mainCS", ShaderFrequency::Compute);
    shaders.lightingCS = compileAndRegister("lighting/DeferredLighting.hlsl", "mainCS", ShaderFrequency::Compute);
    shaders.taaCS = compileAndRegister("postprocess/TAA.hlsl", "mainCS", ShaderFrequency::Compute);
    shaders.histogramClearCS =
        compileAndRegister("postprocess/LuminanceHistogramClear.hlsl", "mainCS", ShaderFrequency::Compute);
    shaders.histogramCS = compileAndRegister("postprocess/LuminanceHistogram.hlsl", "mainCS", ShaderFrequency::Compute);
    shaders.autoExposureCS = compileAndRegister("postprocess/AutoExposure.hlsl", "mainCS", ShaderFrequency::Compute);
    shaders.bloomDownsampleCS = compileAndRegister("postprocess/Bloom.hlsl", "downsampleCS", ShaderFrequency::Compute);
    shaders.bloomUpsampleCS = compileAndRegister("postprocess/Bloom.hlsl", "upsampleCS", ShaderFrequency::Compute);
    shaders.buildHzbCS = compileAndRegister("culling/BuildHZB.hlsl", "mainCS", ShaderFrequency::Compute);
    shaders.sceneScatterUploadCS =
        compileAndRegister("scene/SceneScatterUpload.hlsl", "mainCS", ShaderFrequency::Compute);
    shaders.instanceCullCS = compileAndRegister("culling/InstanceCull.hlsl", "mainCS", ShaderFrequency::Compute);
    shaders.clusterCullCS = compileAndRegister("virtualgeometry/ClusterCull.hlsl", "mainCS", ShaderFrequency::Compute);
    shaders.clusterDagClearQueueCS = compileAndRegister(
        "virtualgeometry/ClusterDagTraverse.hlsl",
        "clearQueueCS",
        ShaderFrequency::Compute,
        gp::shaderc::ShaderModel::SM_6_0,
        "GP_DAG_ENTRY_CLEAR"
    );
    shaders.clusterDagSeedCS = compileAndRegister(
        "virtualgeometry/ClusterDagTraverse.hlsl",
        "seedCS",
        ShaderFrequency::Compute,
        gp::shaderc::ShaderModel::SM_6_0,
        "GP_DAG_ENTRY_SEED"
    );
    shaders.clusterDagTraverseCS =
        compileAndRegister("virtualgeometry/ClusterDagTraverse.hlsl", "traverseNodeCS", ShaderFrequency::Compute);
    shaders.clusterDagPersistentCS = compileAndRegister(
        "virtualgeometry/ClusterDagTraverse.hlsl",
        "persistentTraverseCS",
        ShaderFrequency::Compute,
        gp::shaderc::ShaderModel::SM_6_0,
        "GP_DAG_ENTRY_PERSISTENT"
    );
    shaders.clusterGeometryVS =
        compileAndRegister("virtualgeometry/ClusterGeometry.hlsl", "mainVS", ShaderFrequency::Vertex);
    shaders.clusterVelocityVS =
        compileAndRegister("virtualgeometry/ClusterVelocity.hlsl", "mainVS", ShaderFrequency::Vertex);
    shaders.visBufferVS = compileAndRegister("visbuffer/VisBufferRaster.hlsl", "mainVS", ShaderFrequency::Vertex);
    shaders.visBufferPS = compileAndRegister("visbuffer/VisBufferRaster.hlsl", "mainPS", ShaderFrequency::Pixel);
    shaders.visTileClearCS = compileAndRegister(
        "visbuffer/VisBufferTileClassify.hlsl", "clearCS", ShaderFrequency::Compute, gp::shaderc::ShaderModel::SM_6_6
    );
    shaders.visTileClassifyCS = compileAndRegister(
        "visbuffer/VisBufferTileClassify.hlsl", "mainCS", ShaderFrequency::Compute, gp::shaderc::ShaderModel::SM_6_6
    );
    shaders.visBufferShadeCS = compileAndRegister(
        "visbuffer/VisBufferShade.hlsl", "mainCS", ShaderFrequency::Compute, gp::shaderc::ShaderModel::SM_6_6
    );
    if (gp::rhi::getRHIGlobals().supportsBufferAtomicInt64)
    {
        shaders.swRasterClearCS = compileAndRegister(
            "virtualgeometry/MicropolyRaster.hlsl",
            "clearCS",
            ShaderFrequency::Compute,
            gp::shaderc::ShaderModel::SM_6_6
        );
        shaders.swRasterCS = compileAndRegister(
            "virtualgeometry/MicropolyRaster.hlsl", "mainCS", ShaderFrequency::Compute, gp::shaderc::ShaderModel::SM_6_6
        );
        shaders.visBufferMergePS = compileAndRegister(
            "visbuffer/VisBufferMerge.hlsl", "mainPS", ShaderFrequency::Pixel, gp::shaderc::ShaderModel::SM_6_6
        );
    }
    if (gp::rhi::getRHIGlobals().supportsMeshShadersTier0)
    {
        shaders.clusterGeometryMS =
            compileAndRegister("virtualgeometry/ClusterGeometry.hlsl", "mainMS", ShaderFrequency::Mesh);
        shaders.clusterVelocityMS =
            compileAndRegister("virtualgeometry/ClusterVelocity.hlsl", "mainMS", ShaderFrequency::Mesh);
        shaders.visBufferMS = compileAndRegister("visbuffer/VisBufferRaster.hlsl", "mainMS", ShaderFrequency::Mesh);
        shaders.visBufferMeshPS =
            compileAndRegister("visbuffer/VisBufferRaster.hlsl", "mainPSMesh", ShaderFrequency::Pixel);
    }
    if (gp::rhi::getRHIGlobals().rayTracing.supported && gp::rhi::getRHIGlobals().rayTracing.supportsInlineRayTracing)
    {
        shaders.pathTraceLiveCS = compileAndRegister(
            "pathtracing/DeferredPathTrace.hlsl", "mainCS", ShaderFrequency::Compute, gp::shaderc::ShaderModel::SM_6_6
        );
    }
    shaders.tonemapVS = compileAndRegister("postprocess/Tonemap.hlsl", "mainVS", ShaderFrequency::Vertex);
    shaders.tonemapPS = compileAndRegister("postprocess/Tonemap.hlsl", "mainPS", ShaderFrequency::Pixel);
    shaders.bufferVisualizationPS =
        compileAndRegister("debug/BufferVisualization.hlsl", "mainPS", ShaderFrequency::Pixel);
    shaders.debugInspectPS = compileAndRegister("debug/DebugInspect.hlsl", "mainPS", ShaderFrequency::Pixel);
    shaders.selectionOutlinePS = compileAndRegister("editor/SelectionOutline.hlsl", "mainPS", ShaderFrequency::Pixel);
    shaders.selectionMaskResolvePS =
        compileAndRegister("editor/SelectionOutline.hlsl", "resolvePS", ShaderFrequency::Pixel);
    m_gizmoVertexShader = compileAndRegister("editor/EditorGizmo.hlsl", "mainVS", ShaderFrequency::Vertex);
    m_gizmoPixelShader = compileAndRegister("editor/EditorGizmo.hlsl", "mainPS", ShaderFrequency::Pixel);
    if (!shaders.isComplete() || !m_gizmoVertexShader.isValid() || !m_gizmoPixelShader.isValid())
    {
        shutdown();
        return false;
    }

    host.setShaderReloadBridge(this);
    return true;
}

void EditorShaderLibrary::shutdown() noexcept
{
    if (m_host != nullptr)
    {
        m_host->setShaderReloadBridge(nullptr);
        gp::rdg::RuntimeShaderRegistry& registry = m_host->getShaderRegistry();
        for (const TrackedShader& tracked: m_trackedShaders)
        {
            static_cast<void>(m_hotReload.unregisterTrackedShader(tracked.compileHandle));
            static_cast<void>(registry.unregisterShader(tracked.asset));
        }
    }
    static_cast<void>(m_fileWatcher.removeWatchRoot(kShaderMount));
    static_cast<void>(m_fileWatcher.removeWatchRoot(kRenderCoreMount));
    m_includeResolver.clearAll();

    m_trackedShaders.clear();
    m_reloadEvents.clear();
    m_errorEvents.clear();
    m_errorMessages.clear();
    m_deferredShaders = gp::renderer::DeferredRendererShaders{};
    m_gizmoVertexShader = gp::rdg::ShaderAssetHandle{};
    m_gizmoPixelShader = gp::rdg::ShaderAssetHandle{};
    m_host = nullptr;
}

void EditorShaderLibrary::tick(const gp::UInt64 timestampNs) noexcept
{
    // The host consumed last tick's views: their storage can go now.
    m_reloadEvents.clear();
    m_errorEvents.clear();
    m_errorMessages.clear();

    static_cast<void>(m_hotReload.tick(timestampNs));
    m_hotReload.pollReloadEvents(m_reloadEvents);
    m_hotReload.pollErrorEvents(m_errorEvents);
    m_errorMessages.reserve(m_errorEvents.size());
    for (const gp::shaderc::ShaderHotReloadErrorEvent& error: m_errorEvents)
    {
        m_errorMessages.pushBack(error.diagnostics.formatAll());
    }
}

void EditorShaderLibrary::pollReloadEvents(gp::Vector<gp::rdg::ShaderReloadEvent>& outEvents) noexcept
{
    for (const gp::shaderc::ShaderHotReloadEvent& reload: m_reloadEvents)
    {
        const gp::rdg::ShaderAssetHandle asset = findAsset(reload.handleId);
        if (!asset.isValid() || !reload.result.isValid())
        {
            continue;
        }
        // shortcut: the swapped shader carries no reflected validation data (debug-only binding checks),
        //           populate it through the registry once it exposes a post-create hook.
        gp::rdg::ShaderReloadEvent event{};
        event.shader = asset;
        event.bytecode = gp::ConstVectorView<gp::UInt8>(reload.result.bytecode.data(), reload.result.bytecode.size());
        event.hash = reload.result.codeHash;
        outEvents.pushBack(event);
        GP_LOG_INFO(
            LogEditor,
            "Hot-reloaded shader '{}' (gen={}, {} bytes).",
            reload.shaderKey,
            reload.generation,
            reload.result.bytecode.size()
        );
    }
}

void EditorShaderLibrary::pollErrorEvents(gp::Vector<gp::rdg::ShaderReloadError>& outErrors) noexcept
{
    for (gp::USize i = 0u; i < m_errorEvents.size(); ++i)
    {
        gp::rdg::ShaderReloadError error{};
        error.shader = findAsset(m_errorEvents[i].handleId);
        error.message = m_errorMessages[i].view();
        outErrors.pushBack(error);
    }
}

gp::rdg::ShaderAssetHandle EditorShaderLibrary::compileAndRegister(
    const gp::StringView fileName,
    const gp::StringView entryPoint,
    const gp::rhi::shader::ShaderFrequency frequency,
    const gp::shaderc::ShaderModel shaderModel,
    const gp::StringView defineName
) noexcept
{
    gp::shaderc::ShaderCompileRequest request{};
    request.virtualPath = m_virtualDirectory;
    request.virtualPath.append(fileName);
    request.entryPoint = gp::String(entryPoint);
    request.frequency = frequency;
    request.targetFormat = m_targetFormat;
    request.shaderModel = (frequency == gp::rhi::shader::ShaderFrequency::Mesh ||
                           frequency == gp::rhi::shader::ShaderFrequency::Amplification)
                              ? gp::shaderc::ShaderModel::SM_6_6
                              : shaderModel;
    request.optimizationLevel = gp::shaderc::ShaderOptimizationLevel::Level3;
    request.matrixPacking = gp::shaderc::ShaderMatrixPacking::ColumnMajor;
    if (!defineName.isEmpty())
    {
        request.macros.define(defineName, "1");
    }

    gp::String key(fileName);
    key.append(":");
    key.append(entryPoint);

    gp::shaderc::ShaderCompileResult result{};
    const bool isCompiled = m_compilerManager.compileSync(request, result);
    logShaderDiagnostics(key.view(), result);
    if (!isCompiled || !result.isValid())
    {
        GP_LOG_ERROR(LogEditor, "Failed to compile shader '{}'.", key);
        return gp::rdg::ShaderAssetHandle{};
    }

    gp::rdg::RuntimeShaderRegistry& registry = m_host->getShaderRegistry();
    const gp::rdg::ShaderAssetHandle asset = registry.registerShader(
        frequency, gp::ConstVectorView<gp::UInt8>(result.bytecode.data(), result.bytecode.size()), result.codeHash
    );
    gp::rhi::shader::Shader* const shader = registry.getShader(asset);
    if (shader == nullptr)
    {
        GP_LOG_ERROR(LogEditor, "RHI rejected shader '{}'.", key);
        return gp::rdg::ShaderAssetHandle{};
    }
    gp::shaderc::ShaderReflectionBridge::populateShaderValidationData(result.reflection, *shader);

    TrackedShader tracked{};
    tracked.compileHandle = m_hotReload.registerTrackedShader(request, result, key.view());
    tracked.asset = asset;
    m_trackedShaders.pushBack(tracked);
    return asset;
}

gp::rdg::ShaderAssetHandle
    EditorShaderLibrary::findAsset(const gp::shaderc::ShaderHandleId compileHandle) const noexcept
{
    for (const TrackedShader& tracked: m_trackedShaders)
    {
        if (tracked.compileHandle == compileHandle)
        {
            return tracked.asset;
        }
    }
    return gp::rdg::ShaderAssetHandle{};
}

}   // namespace gp::editor
