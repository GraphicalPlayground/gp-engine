// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "ForwardSceneRenderer.hpp"
#include "commands/CommandEnums.hpp"
#include "commands/CommandList.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "core/ClearValueBinding.hpp"
#include "core/ResourceDeletionQueue.hpp"
#include "device/DeviceEnums.hpp"
#include "device/DynamicRHI.hpp"
#include "device/RHIGlobals.hpp"
#include "EditorLog.hpp"
#include "modules/ModuleManager.hpp"
#include "pipeline/BlendStateDesc.hpp"
#include "pipeline/BoundShaderState.hpp"
#include "pipeline/DepthStencilStateDesc.hpp"
#include "pipeline/GraphicsPipelineStateDesc.hpp"
#include "pipeline/PipelineEnums.hpp"
#include "pipeline/RasterizerStateDesc.hpp"
#include "pipeline/SamplerStateDesc.hpp"
#include "pipeline/VertexDeclarationDesc.hpp"
#include "platforms/base/system/FileSystem.hpp"
#include "platforms/base/system/Paths.hpp"
#include "platforms/base/system/Time.hpp"
#include "RDGBuilder.hpp"
#include "RDGPassBuilder.hpp"
#include "RDGResourceResolver.hpp"
#include "reflection/ShaderReflectionBridge.hpp"
#include "RenderScene.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "resources/TextureEnums.hpp"
#include "SandboxScene.hpp"
#include "ShaderCEnums.hpp"
#include "ShaderCModuleDiscovery.hpp"
#include "ShaderCompileDesc.hpp"
#include "ShaderFormatRegistry.hpp"
#include "shaders/ShaderParameters.hpp"
#include "sync/SyncEnums.hpp"
#include "threading/jobs/JobSystem.hpp"
#include <cmath>

namespace gp::editor
{

namespace
{

/// @brief Interleaved vertex record consumed by `Cube.hlsl` (`0`: position, `1`: color, `2`: normal).
struct CubeVertex
{
    gp::Float32 position[3];
    gp::Float32 color[3];
    gp::Float32 normal[3];
};

/// @brief 24-vertex unit cube (4 distinct vertices per face with crisp per-face colors and normals).
constexpr CubeVertex kCubeVertices[24u] = {
    // +Z Front face (coral red)
    {  { -0.5f, -0.5f, 0.5f }, { 0.95f, 0.25f, 0.25f },  { 0.0f, 0.0f, 1.0f } },
    {   { 0.5f, -0.5f, 0.5f }, { 0.95f, 0.35f, 0.25f },  { 0.0f, 0.0f, 1.0f } },
    {    { 0.5f, 0.5f, 0.5f }, { 1.00f, 0.45f, 0.35f },  { 0.0f, 0.0f, 1.0f } },
    {   { -0.5f, 0.5f, 0.5f }, { 0.90f, 0.25f, 0.35f },  { 0.0f, 0.0f, 1.0f } },

    // -Z Back face (teal)
    {  { 0.5f, -0.5f, -0.5f }, { 0.15f, 0.75f, 0.80f }, { 0.0f, 0.0f, -1.0f } },
    { { -0.5f, -0.5f, -0.5f }, { 0.15f, 0.80f, 0.70f }, { 0.0f, 0.0f, -1.0f } },
    {  { -0.5f, 0.5f, -0.5f }, { 0.25f, 0.90f, 0.85f }, { 0.0f, 0.0f, -1.0f } },
    {   { 0.5f, 0.5f, -0.5f }, { 0.20f, 0.70f, 0.85f }, { 0.0f, 0.0f, -1.0f } },

    // +X Right face (emerald green)
    {   { 0.5f, -0.5f, 0.5f }, { 0.20f, 0.85f, 0.35f },  { 1.0f, 0.0f, 0.0f } },
    {  { 0.5f, -0.5f, -0.5f }, { 0.20f, 0.75f, 0.30f },  { 1.0f, 0.0f, 0.0f } },
    {   { 0.5f, 0.5f, -0.5f }, { 0.35f, 0.95f, 0.45f },  { 1.0f, 0.0f, 0.0f } },
    {    { 0.5f, 0.5f, 0.5f }, { 0.30f, 0.90f, 0.40f },  { 1.0f, 0.0f, 0.0f } },

    // -X Left face (amber orange)
    { { -0.5f, -0.5f, -0.5f }, { 0.95f, 0.60f, 0.15f }, { -1.0f, 0.0f, 0.0f } },
    {  { -0.5f, -0.5f, 0.5f }, { 0.95f, 0.55f, 0.15f }, { -1.0f, 0.0f, 0.0f } },
    {   { -0.5f, 0.5f, 0.5f }, { 1.00f, 0.75f, 0.25f }, { -1.0f, 0.0f, 0.0f } },
    {  { -0.5f, 0.5f, -0.5f }, { 0.90f, 0.65f, 0.20f }, { -1.0f, 0.0f, 0.0f } },

    // +Y Top face (royal blue)
    {   { -0.5f, 0.5f, 0.5f }, { 0.25f, 0.45f, 0.95f },  { 0.0f, 1.0f, 0.0f } },
    {    { 0.5f, 0.5f, 0.5f }, { 0.30f, 0.50f, 1.00f },  { 0.0f, 1.0f, 0.0f } },
    {   { 0.5f, 0.5f, -0.5f }, { 0.40f, 0.65f, 1.00f },  { 0.0f, 1.0f, 0.0f } },
    {  { -0.5f, 0.5f, -0.5f }, { 0.25f, 0.55f, 0.90f },  { 0.0f, 1.0f, 0.0f } },

    // -Y Bottom face (violet)
    { { -0.5f, -0.5f, -0.5f }, { 0.65f, 0.25f, 0.85f }, { 0.0f, -1.0f, 0.0f } },
    {  { 0.5f, -0.5f, -0.5f }, { 0.70f, 0.30f, 0.90f }, { 0.0f, -1.0f, 0.0f } },
    {   { 0.5f, -0.5f, 0.5f }, { 0.75f, 0.40f, 0.95f }, { 0.0f, -1.0f, 0.0f } },
    {  { -0.5f, -0.5f, 0.5f }, { 0.60f, 0.25f, 0.80f }, { 0.0f, -1.0f, 0.0f } }
};

/// @brief 36 triangle-list indices (12 triangles across 6 cube faces).
constexpr gp::UInt16 kCubeIndices[36u] = {
    0u,  1u,  2u,  0u,  2u,  3u,    // +Z
    4u,  5u,  6u,  4u,  6u,  7u,    // -Z
    8u,  9u,  10u, 8u,  10u, 11u,   // +X
    12u, 13u, 14u, 12u, 14u, 15u,   // -X
    16u, 17u, 18u, 16u, 18u, 19u,   // +Y
    20u, 21u, 22u, 20u, 22u, 23u    // -Y
};

/// @brief Packed uniform buffer matching `$Globals` in `Cube.hlsl` (column-major `-Zpc`).
struct OrbitGlobals
{
    OrbitMat4 mvp{};
    OrbitMat4 model{};
    gp::Float32 lightPosAndIntensity[4]{};
    gp::Float32 cameraPosAndMode[4]{};
};

/// @brief Packed uniform buffer matching `$Globals` in `Mesh.hlsl` (column-major `-Zpc`).
struct MeshGlobals
{
    OrbitMat4 mvp{};
    OrbitMat4 model{};
    gp::Float32 baseColorFactor[4]{};
    gp::Float32 cameraPosAndAlphaCutoff[4]{};
};

/// @brief `Mesh.hlsl` pixel-stage slot of `gBaseColorTexture` (`[[vk::binding(0)]]`).
constexpr gp::UInt32 kMeshTextureSlot = 0u;

/// @brief `Mesh.hlsl` pixel-stage slot of `gBaseColorSampler` (`[[vk::binding(1)]]`).
constexpr gp::UInt32 kMeshSamplerSlot = 1u;

/// @brief Mirrors `Application::isRHIInitialized()` without depending on the application layer.
/// @return True when a DynamicRHI exists and finished initialization.
[[nodiscard]] bool isRHIActive() noexcept
{
    return gp::rhi::hasValidDynamicRHI() && gp::rhi::getRHIGlobals().isRHIInitialized;
}

/// @brief Logs every diagnostic emitted by a `gp::shaderc` compilation pass.
/// @param[in] stageLabel Human-readable stage label (e.g. `"mainVS"`).
/// @param[in] result Completed compilation result containing diagnostics.
void logShaderDiagnostics(const gp::StringView stageLabel, const gp::shaderc::ShaderCompileResult& result) noexcept
{
    const gp::ConstVectorView<gp::shaderc::ShaderDiagnostic> entries = result.diagnostics.getDiagnostics();
    for (gp::USize i = 0u; i < entries.size(); ++i)
    {
        const gp::shaderc::ShaderDiagnostic& diag = entries[i];
        if (diag.isError())
        {
            GP_LOG_ERROR(
                LogEditor, "Shader '{}' ({}:{}:{}): {}", stageLabel, diag.filePath, diag.line, diag.column, diag.message
            );
        }
        else if (diag.isWarning())
        {
            GP_LOG_WARNING(
                LogEditor, "Shader '{}' ({}:{}:{}): {}", stageLabel, diag.filePath, diag.line, diag.column, diag.message
            );
        }
    }
}

/// @brief Locates the physical shader source directory, preferring `<repo>/source/shaders` over packaged content.
/// @details Walks up to 4 parent directories from `Paths::executableDir()` looking for
///          `source/shaders/private/Cube.hlsl` so live developer edits trigger hot-reload immediately. Falls back to
///          `<executableDir>/content/shaders` when running outside a source checkout.
/// @param[out] outPhysicalRoot Receives the physical shader root directory mounted at `"/Engine/Shaders"`.
/// @param[out] outCubeVirtualPath Receives the canonical virtual path to `Cube.hlsl`.
/// @return True if a valid shader root containing `Cube.hlsl` was located; false otherwise.
[[nodiscard]] bool resolveCubeShaderRoot(gp::String& outPhysicalRoot, gp::String& outCubeVirtualPath) noexcept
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

        gp::String candidateCube = candidateRoot;
        candidateCube.append("/private/Cube.hlsl");
        if (gp::platform::FileSystem::isFile(candidateCube))
        {
            outPhysicalRoot = std::move(candidateRoot);
            outCubeVirtualPath = gp::String("/Engine/Shaders/private/Cube.hlsl");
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
    gp::String fallbackCube = fallbackRoot;
    fallbackCube.append("/Cube.hlsl");
    if (gp::platform::FileSystem::isFile(fallbackCube))
    {
        outPhysicalRoot = std::move(fallbackRoot);
        outCubeVirtualPath = gp::String("/Engine/Shaders/Cube.hlsl");
        return true;
    }

    return false;
}

/// @brief Builds the vertex declaration reflected from a vertex-stage compile and checks its stride.
/// @param[in] result Vertex-stage compilation result.
/// @param[in] expectedStride CPU-side vertex record size the layout must match.
/// @param[out] outElements Receives the reflected elements.
/// @param[out] outStride Receives the reflected stride.
/// @return True when reflection succeeded and the stride equals @p expectedStride.
[[nodiscard]] bool reflectVertexLayout(
    const gp::shaderc::ShaderCompileResult& result,
    const gp::UInt16 expectedStride,
    gp::rhi::pipeline::VertexDeclarationElementList& outElements,
    gp::UInt16& outStride
) noexcept
{
    outStride = 0u;
    return gp::shaderc::ShaderReflectionBridge::buildVertexDeclarationElements(
               result.reflection, 0u, outElements, outStride
           ) &&
           outStride == expectedStride;
}

}   // namespace

bool ForwardSceneRenderer::initialize(
    gp::modules::ModuleManager& moduleManager, gp::thread::JobSystem* const jobSystem
) noexcept
{
    if (!isRHIActive() || gp::rhi::getRHIGlobals().usingNullRHI)
    {
        GP_LOG_INFO(LogEditor, "Forward scene renderer skipped (RHI inactive or running NullRHI).");
        return true;
    }

    gp::rhi::DynamicRHI* const activeRHI = gp::rhi::getDynamicRHI();
    if (activeRHI == nullptr || activeRHI->getInterfaceType() != gp::rhi::InterfaceType::Vulkan)
    {
        GP_LOG_WARNING(
            LogEditor,
            "Forward scene renderer skipped: Vulkan shader compilation target requires Vulkan RHI (active='{}').",
            (activeRHI != nullptr) ? activeRHI->getName() : gp::StringView("None")
        );
        return true;
    }

    if (!initializeShaders(*activeRHI, moduleManager, jobSystem))
    {
        shutdown();
        return false;
    }

    gp::rhi::resource::ResourceArrayUploadView vertexUpload(
        kCubeVertices, static_cast<gp::UInt32>(sizeof(kCubeVertices))
    );
    gp::rhi::resource::BufferCreateDesc vertexBufferDesc =
        gp::rhi::resource::BufferCreateDesc::createVertex<CubeVertex>("CubeVertexBuffer", 24u);
    vertexBufferDesc.setInitActionResourceArray(&vertexUpload);
    m_vertexBuffer = gp::rhi::command::getImmediateCommandList().createBuffer(vertexBufferDesc);

    gp::rhi::resource::ResourceArrayUploadView indexUpload(kCubeIndices, static_cast<gp::UInt32>(sizeof(kCubeIndices)));
    gp::rhi::resource::BufferCreateDesc indexBufferDesc =
        gp::rhi::resource::BufferCreateDesc::createIndex<gp::UInt16>("CubeIndexBuffer", 36u);
    indexBufferDesc.setInitActionResourceArray(&indexUpload);
    m_indexBuffer = gp::rhi::command::getImmediateCommandList().createBuffer(indexBufferDesc);

    m_blendState = activeRHI->createBlendState(gp::rhi::pipeline::BlendStateDesc{});
    m_rasterizerStateSolid = activeRHI->createRasterizerState(
        gp::rhi::pipeline::RasterizerStateDesc(
            gp::rhi::pipeline::RasterizerFillMode::Solid, gp::rhi::pipeline::RasterizerCullMode::None, false
        )
    );
    m_rasterizerStateWireframe = activeRHI->createRasterizerState(
        gp::rhi::pipeline::RasterizerStateDesc(
            gp::rhi::pipeline::RasterizerFillMode::Wireframe, gp::rhi::pipeline::RasterizerCullMode::None, false
        )
    );
    m_depthStencilState = activeRHI->createDepthStencilState(
        gp::rhi::pipeline::DepthStencilStateDesc(true, gp::rhi::pipeline::CompareFunction::LessEqual)
    );
    m_samplerState = activeRHI->createSamplerState(
        gp::rhi::pipeline::SamplerStateDesc(
            gp::rhi::pipeline::SamplerFilter::Bilinear,
            gp::rhi::pipeline::SamplerAddressMode::Wrap,
            gp::rhi::pipeline::SamplerAddressMode::Wrap,
            gp::rhi::pipeline::SamplerAddressMode::Wrap
        )
    );

    if (!m_cubeProgram.isValid() || !m_meshProgram.isValid() || !m_vertexBuffer.isValid() || !m_indexBuffer.isValid() ||
        !m_blendState.isValid() || !m_rasterizerStateSolid.isValid() || !m_rasterizerStateWireframe.isValid() ||
        !m_depthStencilState.isValid() || !m_samplerState.isValid())
    {
        GP_LOG_ERROR(LogEditor, "Failed to create forward scene pipeline or geometry resources.");
        shutdown();
        return false;
    }

    m_isReady = true;
    GP_LOG_INFO(LogEditor, "Forward scene renderer initialized.");
    return true;
}

bool ForwardSceneRenderer::initializeShaders(
    gp::rhi::DynamicRHI& activeRHI, gp::modules::ModuleManager& moduleManager, gp::thread::JobSystem* const jobSystem
) noexcept
{
    gp::String shadersPhysicalRoot{};
    gp::String cubeVirtualPath{};
    if (!resolveCubeShaderRoot(shadersPhysicalRoot, cubeVirtualPath))
    {
        GP_LOG_ERROR(LogEditor, "Failed to locate Cube.hlsl under source/shaders or content/shaders.");
        return false;
    }

    gp::shaderc::ShaderTargetFormat targetFormat = gp::shaderc::ShaderTargetFormat::Invalid;
    if (!gp::shaderc::loadShaderFormatModuleForInterface(activeRHI.getInterfaceType(), targetFormat, moduleManager))
    {
        GP_LOG_ERROR(
            LogEditor, "Failed to dynamically load shader compiler module for active RHI '{}'.", activeRHI.getName()
        );
        return false;
    }

    if (!m_shaderIncludeResolver.mountDirectory("/Engine/Shaders", shadersPhysicalRoot))
    {
        GP_LOG_ERROR(LogEditor, "Failed to mount shader source directory '{}'.", shadersPhysicalRoot);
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
    managerConfig.includeResolver = &m_shaderIncludeResolver;
    managerConfig.shaderCache = &m_shaderCache;
    managerConfig.dependencyGraph = &m_shaderDependencyGraph;
    managerConfig.jobSystem = jobSystem;
    m_shaderCompilerManager.initialize(managerConfig);

    m_shaderFileWatcher.setPollIntervalNs(gp::shaderc::PollingShaderFileWatcher::kDefaultPollIntervalNs);
    if (!m_shaderFileWatcher.addWatchRoot("/Engine/Shaders", shadersPhysicalRoot))
    {
        GP_LOG_WARNING(LogEditor, "Failed to watch shader directory '{}' for hot-reload.", shadersPhysicalRoot);
    }

    gp::shaderc::ShaderHotReloadConfig hotReloadConfig{};
    hotReloadConfig.debounceWindowNs = 100'000'000ULL;
    hotReloadConfig.enableContentHashFilter = true;
    m_shaderHotReload.initialize(
        m_shaderCompilerManager,
        m_shaderDependencyGraph,
        &m_shaderIncludeResolver,
        &m_shaderFileWatcher,
        hotReloadConfig
    );

    // `Mesh.hlsl` sits next to `Cube.hlsl` in both the source-tree and the packaged layout.
    gp::String meshVirtualPath = cubeVirtualPath;
    meshVirtualPath.resize(meshVirtualPath.findLastOf("/") + 1u);
    meshVirtualPath.append("Mesh.hlsl");

    m_cubeProgram.label = "Cube.hlsl";
    m_cubeProgram.expectedVertexStride = static_cast<gp::UInt16>(sizeof(CubeVertex));
    m_meshProgram.label = "Mesh.hlsl";
    m_meshProgram.expectedVertexStride = static_cast<gp::UInt16>(sizeof(MeshVertex));

    GP_LOG_INFO(LogEditor, "Compiling shaders from '{}' (hot-reload active).", shadersPhysicalRoot);
    return compileProgram(activeRHI, cubeVirtualPath.view(), targetFormat, m_cubeProgram) &&
           compileProgram(activeRHI, meshVirtualPath.view(), targetFormat, m_meshProgram);
}

bool ForwardSceneRenderer::compileProgram(
    gp::rhi::DynamicRHI& activeRHI,
    const gp::StringView virtualPath,
    const gp::shaderc::ShaderTargetFormat targetFormat,
    ShaderProgram& program
) noexcept
{
    gp::shaderc::ShaderCompileRequest vertexRequest{};
    vertexRequest.virtualPath = gp::String(virtualPath);
    vertexRequest.entryPoint = gp::String("mainVS");
    vertexRequest.frequency = gp::rhi::shader::ShaderFrequency::Vertex;
    vertexRequest.targetFormat = targetFormat;
    vertexRequest.shaderModel = gp::shaderc::ShaderModel::SM_6_0;
    vertexRequest.optimizationLevel = gp::shaderc::ShaderOptimizationLevel::Level3;
    vertexRequest.matrixPacking = gp::shaderc::ShaderMatrixPacking::ColumnMajor;

    gp::shaderc::ShaderCompileRequest pixelRequest = vertexRequest;
    pixelRequest.entryPoint = gp::String("mainPS");
    pixelRequest.frequency = gp::rhi::shader::ShaderFrequency::Pixel;

    gp::String vertexKey(program.label);
    vertexKey.append(":mainVS");
    gp::String pixelKey(program.label);
    pixelKey.append(":mainPS");

    gp::shaderc::ShaderCompileResult vertexResult{};
    gp::shaderc::ShaderCompileResult pixelResult{};
    const bool vsOk = m_shaderCompilerManager.compileSync(vertexRequest, vertexResult);
    logShaderDiagnostics(vertexKey.view(), vertexResult);
    const bool psOk = m_shaderCompilerManager.compileSync(pixelRequest, pixelResult);
    logShaderDiagnostics(pixelKey.view(), pixelResult);
    if (!vsOk || !vertexResult.isValid() || !psOk || !pixelResult.isValid())
    {
        GP_LOG_ERROR(LogEditor, "Failed to compile shaders from '{}'.", virtualPath);
        return false;
    }

    program.vertexShaderHandle = m_shaderHotReload.registerTrackedShader(vertexRequest, vertexResult, vertexKey.view());
    program.pixelShaderHandle = m_shaderHotReload.registerTrackedShader(pixelRequest, pixelResult, pixelKey.view());

    GP_LOG_INFO(
        LogEditor,
        "Compiled '{}' (VS={} bytes [{}], PS={} bytes [{}]).",
        virtualPath,
        vertexResult.bytecode.size(),
        vertexResult.stats.wasCacheHit ? "DDC hit" : "DXC+Vulkan",
        pixelResult.bytecode.size(),
        pixelResult.stats.wasCacheHit ? "DDC hit" : "DXC+Vulkan"
    );

    program.vertexShader = activeRHI.createVertexShader(
        gp::ConstVectorView<gp::UInt8>(vertexResult.bytecode.data(), vertexResult.bytecode.size()),
        vertexResult.codeHash
    );
    program.pixelShader = activeRHI.createPixelShader(
        gp::ConstVectorView<gp::UInt8>(pixelResult.bytecode.data(), pixelResult.bytecode.size()), pixelResult.codeHash
    );
    if (program.vertexShader.isValid())
    {
        gp::shaderc::ShaderReflectionBridge::populateShaderValidationData(
            vertexResult.reflection, *program.vertexShader
        );
    }
    if (program.pixelShader.isValid())
    {
        gp::shaderc::ShaderReflectionBridge::populateShaderValidationData(pixelResult.reflection, *program.pixelShader);
    }

    gp::rhi::pipeline::VertexDeclarationElementList vertexElements{};
    gp::UInt16 reflectedVertexStride = 0u;
    if (!reflectVertexLayout(vertexResult, program.expectedVertexStride, vertexElements, reflectedVertexStride))
    {
        GP_LOG_ERROR(
            LogEditor,
            "Reflected vertex declaration mismatch for '{}' (reflectedStride={}, expected={}).",
            virtualPath,
            reflectedVertexStride,
            program.expectedVertexStride
        );
        return false;
    }
    program.vertexDeclaration = activeRHI.createVertexDeclaration(vertexElements);
    return true;
}

void ForwardSceneRenderer::releaseProgram(ShaderProgram& program) noexcept
{
    if (program.vertexShaderHandle != gp::shaderc::kInvalidShaderHandleId)
    {
        static_cast<void>(m_shaderHotReload.unregisterTrackedShader(program.vertexShaderHandle));
        program.vertexShaderHandle = gp::shaderc::kInvalidShaderHandleId;
    }
    if (program.pixelShaderHandle != gp::shaderc::kInvalidShaderHandleId)
    {
        static_cast<void>(m_shaderHotReload.unregisterTrackedShader(program.pixelShaderHandle));
        program.pixelShaderHandle = gp::shaderc::kInvalidShaderHandleId;
    }
    program.pipelineStateSolid.reset();
    program.pipelineStateWireframe.reset();
    program.vertexDeclaration.reset();
    program.vertexShader.reset();
    program.pixelShader.reset();
}

void ForwardSceneRenderer::createPipelineStates(
    gp::rhi::command::CommandList& cmdList, gp::rhi::DynamicRHI& activeRHI, ShaderProgram& program
) noexcept
{
    gp::rhi::pipeline::GraphicsPipelineStateInitializer psoInit{};
    psoInit.boundShaderState = gp::rhi::pipeline::BoundShaderStateInput(
        program.vertexDeclaration.get(), program.vertexShader.get(), program.pixelShader.get()
    );
    psoInit.blendState = m_blendState.get();
    psoInit.depthStencilState = m_depthStencilState.get();
    psoInit.primitiveType = gp::rhi::pipeline::PrimitiveType::TriangleList;
    cmdList.applyCachedRenderTargets(psoInit);

    psoInit.rasterizerState = m_rasterizerStateSolid.get();
    program.pipelineStateSolid = activeRHI.createGraphicsPipelineState(psoInit);

    psoInit.rasterizerState = m_rasterizerStateWireframe.get();
    program.pipelineStateWireframe = activeRHI.createGraphicsPipelineState(psoInit);
}

void ForwardSceneRenderer::updateSceneTarget(const gp::UInt32 width, const gp::UInt32 height) noexcept
{
    if (!m_isReady || width == 0u || height == 0u)
    {
        m_sceneColorTexture.reset();
        return;
    }
    if (m_sceneColorTexture.isValid() && m_sceneColorTexture->getSizeX() == width &&
        m_sceneColorTexture->getSizeY() == height)
    {
        return;
    }

    // Starts in the SRV state every frame ends in, so RDG's import has a valid source state.
    const gp::rhi::resource::TextureCreateDesc colorDesc =
        gp::rhi::resource::TextureCreateDesc::create2D(
            "SceneViewportColor",
            static_cast<gp::Int32>(width),
            static_cast<gp::Int32>(height),
            gp::rhi::PixelFormat::R8G8B8A8_UNorm
        )
            .setFlags(
                gp::rhi::resource::TextureCreateFlags::RenderTargetable |
                gp::rhi::resource::TextureCreateFlags::ShaderResource
            )
            .setClearValue(gp::rhi::resource::ClearValueBinding::kBlack)
            .setInitialState(gp::rhi::sync::ResourceAccess::SRVGraphics);

    gp::rhi::command::CommandListImmediate& cmdList = gp::rhi::command::getImmediateCommandList();
    m_sceneColorTexture = cmdList.createTexture(colorDesc);
    if (!m_sceneColorTexture.isValid())
    {
        GP_LOG_ERROR(LogEditor, "Failed to create scene viewport color target ({}x{}).", width, height);
        return;
    }
    cmdList.immediateFlush(gp::rhi::command::ImmediateFlushType::FlushRHIThread);
}

void ForwardSceneRenderer::updateHotReload() noexcept
{
    if (!m_isReady || !isRHIActive())
    {
        return;
    }

    static_cast<void>(m_shaderHotReload.tick(gp::platform::Time::nowNanoseconds()));

    gp::Vector<gp::shaderc::ShaderHotReloadErrorEvent> errors{};
    m_shaderHotReload.pollErrorEvents(errors);
    for (gp::USize i = 0u; i < errors.size(); ++i)
    {
        const gp::shaderc::ShaderHotReloadErrorEvent& err = errors[i];
        GP_LOG_ERROR(
            LogEditor,
            "Shader hot-reload failed for '{}' (keeping last-known-good):\n{}",
            err.shaderKey,
            err.diagnostics.formatAll()
        );
    }

    gp::Vector<gp::shaderc::ShaderHotReloadEvent> reloads{};
    m_shaderHotReload.pollReloadEvents(reloads);
    if (reloads.isEmpty())
    {
        return;
    }

    gp::rhi::DynamicRHI* const activeRHI = gp::rhi::getDynamicRHI();
    if (activeRHI == nullptr)
    {
        return;
    }

    gp::rhi::command::getImmediateCommandList().blockUntilGPUIdle(true);

    bool arePipelinesInvalidated = false;
    ShaderProgram* const programs[2u] = { &m_cubeProgram, &m_meshProgram };
    for (gp::USize i = 0u; i < reloads.size(); ++i)
    {
        const gp::shaderc::ShaderHotReloadEvent& ev = reloads[i];
        if (!ev.result.isValid())
        {
            continue;
        }

        for (ShaderProgram* const program: programs)
        {
            if (ev.handleId == program->vertexShaderHandle)
            {
                gp::rhi::pipeline::VertexDeclarationElementList vertexElements{};
                gp::UInt16 reflectedStride = 0u;
                if (!reflectVertexLayout(ev.result, program->expectedVertexStride, vertexElements, reflectedStride))
                {
                    GP_LOG_ERROR(
                        LogEditor,
                        "Hot-reload rejected for '{}': vertex stride {} != expected ({}).",
                        ev.shaderKey,
                        reflectedStride,
                        program->expectedVertexStride
                    );
                    continue;
                }

                gp::rhi::shader::VertexShaderRef newVS = activeRHI->createVertexShader(
                    gp::ConstVectorView<gp::UInt8>(ev.result.bytecode.data(), ev.result.bytecode.size()),
                    ev.result.codeHash
                );
                gp::rhi::pipeline::VertexDeclarationRef newDecl = activeRHI->createVertexDeclaration(vertexElements);
                if (newVS.isValid() && newDecl.isValid())
                {
                    gp::shaderc::ShaderReflectionBridge::populateShaderValidationData(ev.result.reflection, *newVS);
                    program->vertexShader = std::move(newVS);
                    program->vertexDeclaration = std::move(newDecl);
                    arePipelinesInvalidated = true;
                    GP_LOG_INFO(
                        LogEditor,
                        "Hot-reloaded vertex shader '{}' (gen={}, {} bytes).",
                        ev.shaderKey,
                        ev.generation,
                        ev.result.bytecode.size()
                    );
                }
            }
            else if (ev.handleId == program->pixelShaderHandle)
            {
                gp::rhi::shader::PixelShaderRef newPS = activeRHI->createPixelShader(
                    gp::ConstVectorView<gp::UInt8>(ev.result.bytecode.data(), ev.result.bytecode.size()),
                    ev.result.codeHash
                );
                if (newPS.isValid())
                {
                    gp::shaderc::ShaderReflectionBridge::populateShaderValidationData(ev.result.reflection, *newPS);
                    program->pixelShader = std::move(newPS);
                    arePipelinesInvalidated = true;
                    GP_LOG_INFO(
                        LogEditor,
                        "Hot-reloaded pixel shader '{}' (gen={}, {} bytes).",
                        ev.shaderKey,
                        ev.generation,
                        ev.result.bytecode.size()
                    );
                }
            }
        }
    }

    if (arePipelinesInvalidated)
    {
        for (ShaderProgram* const program: programs)
        {
            program->pipelineStateSolid.reset();
            program->pipelineStateWireframe.reset();
        }
        gp::rhi::resource::ResourceDeletionQueue::flushPendingDeletes(true);
    }
}

void ForwardSceneRenderer::addForwardPass(
    gp::rdg::RDGBuilder& builder,
    const gp::rdg::RDGTextureHandle colorTarget,
    const gp::rdg::RDGTextureHandle sceneDepth,
    const SandboxScene& scene,
    const RenderScene& renderScene
) noexcept
{
    if (!m_isReady || !colorTarget.isValid() || !sceneDepth.isValid())
    {
        return;
    }

    static_cast<void>(builder.addPass<ForwardPassData>(
        "ForwardScene",
        gp::rdg::RDGPassFlags::Raster,
        [colorTarget, sceneDepth, &scene, &renderScene](gp::rdg::RDGPassBuilder& passBuilder, ForwardPassData& data)
            -> void
    {
        static_cast<void>(passBuilder.writeRenderTarget(
            0u,
            colorTarget,
            gp::rhi::command::RenderTargetLoadAction::Load,
            gp::rhi::command::RenderTargetStoreAction::Store
        ));
        static_cast<void>(passBuilder.writeDepthStencil(
            sceneDepth,
            gp::rhi::command::RenderTargetLoadAction::Load,
            gp::rhi::command::RenderTargetStoreAction::Store,
            gp::rhi::command::RenderTargetLoadAction::NoAction,
            gp::rhi::command::RenderTargetStoreAction::NoAction,
            gp::rhi::resource::ExclusiveDepthStencil::kDepthWriteStencilNop
        ));
        data.colorTarget = colorTarget;
        data.scene = scene;
        data.renderScene = &renderScene;
    },
        [this](const gp::rdg::RDGPassExecutionContext& ctx, const ForwardPassData& data) -> void
    {
        const gp::rhi::resource::Texture* const target = ctx.resources.getTexture(data.colorTarget);
        if (target != nullptr)
        {
            drawScene(ctx.cmdList, data, *target);
        }
    }
    ));
}

void ForwardSceneRenderer::drawScene(
    gp::rhi::command::CommandList& cmdList, const ForwardPassData& data, const gp::rhi::resource::Texture& renderTarget
) noexcept
{
    gp::rhi::DynamicRHI* const activeRHI = gp::rhi::getDynamicRHI();
    if (activeRHI == nullptr)
    {
        return;
    }

    // Only this pass touches the PSO cache, so building it here on the recording thread is race-free.
    const gp::rhi::PixelFormat targetFormat = renderTarget.getFormat();
    if (!m_cubeProgram.pipelineStateSolid.isValid() || !m_meshProgram.pipelineStateSolid.isValid() ||
        m_cachedTargetFormat != targetFormat)
    {
        createPipelineStates(cmdList, *activeRHI, m_cubeProgram);
        createPipelineStates(cmdList, *activeRHI, m_meshProgram);
        m_cachedTargetFormat = targetFormat;
    }

    const SandboxScene& scene = data.scene;
    const RenderScene& renderScene = *data.renderScene;
    const gp::UInt32 rtWidth = (renderTarget.getSizeX() > 0u) ? renderTarget.getSizeX() : 1u;
    const gp::UInt32 rtHeight = (renderTarget.getSizeY() > 0u) ? renderTarget.getSizeY() : 1u;
    const gp::Float32 aspectRatio =
        static_cast<gp::Float32>(rtWidth) / static_cast<gp::Float32>((rtHeight > 0u) ? rtHeight : 1u);

    gp::Float32 eye[3]{};
    const OrbitMat4 viewProj = scene.camera.buildViewProjection(aspectRatio, eye);

    cmdList.setViewport(0.0f, 0.0f, 0.0f, static_cast<gp::Float32>(rtWidth), static_cast<gp::Float32>(rtHeight), 1.0f);
    if (!renderScene.isEmpty())
    {
        drawRenderScene(cmdList, renderScene, viewProj, eye, scene.isWireframe);
        return;
    }

    gp::rhi::pipeline::GraphicsPipelineState* const activePso =
        scene.isWireframe ? m_cubeProgram.pipelineStateWireframe.get() : m_cubeProgram.pipelineStateSolid.get();
    if (activePso == nullptr)
    {
        return;
    }

    const gp::Float32 time = scene.elapsedTime;
    const gp::Float32 lightAngle = time * 0.9f;
    const gp::Float32 lightX = 2.1f * std::cos(lightAngle);
    const gp::Float32 lightY = 1.25f + 0.35f * std::sin(time * 1.4f);
    const gp::Float32 lightZ = 2.1f * std::sin(lightAngle);

    cmdList.setGraphicsPipelineState(activePso, 0u, true);
    cmdList.setStreamSource(0u, m_vertexBuffer.get(), 0u);

    const gp::Float32 modeFlag = scene.isWireframe ? 1.0f : 0.0f;

    struct CubeDrawItem
    {
        OrbitMat4 model;
        gp::Float32 mode;
    };

    // Spinning cube, flattened floor slab, and an unlit light gizmo (mode 1 = unlit).
    const CubeDrawItem drawItems[3u] = {
        { makeRotationY(time * 0.35f), modeFlag },
        { makeTranslationScale(0.0f, -1.05f, 0.0f, 3.8f, 0.08f, 3.8f), modeFlag },
        { makeTranslationScale(lightX, lightY, lightZ, 0.14f, 0.14f, 0.14f), 1.0f }
    };

    for (const CubeDrawItem& item: drawItems)
    {
        OrbitGlobals globals{};
        globals.mvp = multiplyMat4(viewProj, item.model);
        globals.model = item.model;
        globals.lightPosAndIntensity[0] = lightX;
        globals.lightPosAndIntensity[1] = lightY;
        globals.lightPosAndIntensity[2] = lightZ;
        globals.lightPosAndIntensity[3] = 2.4f;
        globals.cameraPosAndMode[0] = eye[0];
        globals.cameraPosAndMode[1] = eye[1];
        globals.cameraPosAndMode[2] = eye[2];
        globals.cameraPosAndMode[3] = item.mode;

        gp::rhi::shader::BatchedShaderParameters& shaderParams = cmdList.getScratchShaderParameters();
        shaderParams.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(OrbitGlobals)), &globals);
        cmdList.setBatchedShaderParameters(m_cubeProgram.vertexShader.get(), shaderParams);
        cmdList.drawIndexedPrimitive(m_indexBuffer.get(), 0, 0u, 24u, 0u, 12u, 1u);
    }
}

void ForwardSceneRenderer::drawRenderScene(
    gp::rhi::command::CommandList& cmdList,
    const RenderScene& renderScene,
    const OrbitMat4& viewProj,
    const gp::Float32 (&eye)[3],
    const bool isWireframe
) noexcept
{
    gp::rhi::pipeline::GraphicsPipelineState* const activePso =
        isWireframe ? m_meshProgram.pipelineStateWireframe.get() : m_meshProgram.pipelineStateSolid.get();
    if (activePso == nullptr)
    {
        return;
    }

    cmdList.setGraphicsPipelineState(activePso, 0u, true);

    // Linear walk over the parallel instance arrays; every lookup is an index into a contiguous array.
    for (gp::USize instance = 0u; instance < renderScene.instanceMeshIndices.size(); ++instance)
    {
        const RenderMesh& mesh = renderScene.meshes[renderScene.instanceMeshIndices[instance]];
        const RenderMaterial& material = renderScene.materials[mesh.materialIndex];
        const OrbitMat4& world = renderScene.worldTransforms[instance];

        MeshGlobals globals{};
        globals.mvp = multiplyMat4(viewProj, world);
        globals.model = world;
        for (gp::UInt32 channel = 0u; channel < 4u; ++channel)
        {
            globals.baseColorFactor[channel] = material.baseColorFactor[channel];
        }
        globals.cameraPosAndAlphaCutoff[0] = eye[0];
        globals.cameraPosAndAlphaCutoff[1] = eye[1];
        globals.cameraPosAndAlphaCutoff[2] = eye[2];
        globals.cameraPosAndAlphaCutoff[3] = material.alphaCutoff;

        gp::rhi::shader::BatchedShaderParameters& vertexParams = cmdList.getScratchShaderParameters();
        vertexParams.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(MeshGlobals)), &globals);
        cmdList.setBatchedShaderParameters(m_meshProgram.vertexShader.get(), vertexParams);

        gp::rhi::shader::BatchedShaderParameters& pixelParams = cmdList.getScratchShaderParameters();
        pixelParams.setShaderTexture(kMeshTextureSlot, renderScene.textures[material.baseColorTextureIndex].get());
        pixelParams.setShaderSampler(kMeshSamplerSlot, m_samplerState.get());
        cmdList.setBatchedShaderParameters(m_meshProgram.pixelShader.get(), pixelParams);

        cmdList.setStreamSource(0u, mesh.vertexBuffer.get(), 0u);
        cmdList.drawIndexedPrimitive(mesh.indexBuffer.get(), 0, 0u, mesh.vertexCount, 0u, mesh.indexCount / 3u, 1u);
    }
}

void ForwardSceneRenderer::shutdown() noexcept
{
    releaseProgram(m_cubeProgram);
    releaseProgram(m_meshProgram);
    static_cast<void>(m_shaderFileWatcher.removeWatchRoot("/Engine/Shaders"));
    m_shaderIncludeResolver.clearAll();

    const bool isRHIAlive = isRHIActive();
    if (isRHIAlive)
    {
        gp::rhi::command::getImmediateCommandList().blockUntilGPUIdle(true);
    }

    m_vertexBuffer.reset();
    m_indexBuffer.reset();
    m_sceneColorTexture.reset();
    m_samplerState.reset();
    m_blendState.reset();
    m_rasterizerStateSolid.reset();
    m_rasterizerStateWireframe.reset();
    m_depthStencilState.reset();

    m_cachedTargetFormat = gp::rhi::PixelFormat::Unknown;
    m_isReady = false;

    if (isRHIAlive)
    {
        gp::rhi::command::getImmediateCommandList().blockUntilGPUIdle(true);
        gp::rhi::resource::ResourceDeletionQueue::flushPendingDeletes(true);
    }
}

}   // namespace gp::editor
