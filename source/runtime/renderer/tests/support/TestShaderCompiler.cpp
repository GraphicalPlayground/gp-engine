// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "TestShaderCompiler.hpp"
#include "deferred/DeferredRendererShaderManifest.hpp"
#include "device/DeviceEnums.hpp"
#include "FileSystemIncludeResolver.hpp"
#include "platforms/base/system/FileSystem.hpp"
#include "platforms/base/system/Paths.hpp"
#include "ShaderCache.hpp"
#include "ShaderCModuleDiscovery.hpp"
#include "ShaderCompileDesc.hpp"
#include "ShaderCompilerManager.hpp"
#include "ShaderFormatRegistry.hpp"
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

/// @brief Process-lifetime compiler state, built on the first `compileTestShader` call.
/// @details Mirrors `EditorShaderLibrary::initialize`. The members are non-movable, so the state lives in a
///          function-local static and is never copied.
struct TestShaderCompilerState
{
    gp::shaderc::FileSystemIncludeResolver includeResolver{};
    gp::shaderc::ShaderCache shaderCache{};
    gp::shaderc::ShaderCompilerManager compilerManager{};
    gp::shaderc::ShaderTargetFormat targetFormat{ gp::shaderc::ShaderTargetFormat::Invalid };
    gp::String errorMessage{};
    bool isReady{ false };
};

/// @brief Finds the repository root by walking up from the test executable until `source/shaders` is found.
/// @param[out] outRepoRoot Receives the repository root, without a trailing slash.
/// @return True if a checkout containing `source/shaders/private/deferred/GBuffer.hlsl` was found.
[[nodiscard]] bool findRepoRoot(gp::String& outRepoRoot) noexcept
{
    gp::String probeDir(gp::platform::Paths::executableDir());
    while (probeDir.size() > 1u && (probeDir[probeDir.size() - 1u] == '/' || probeDir[probeDir.size() - 1u] == '\\'))
    {
        probeDir.popBack();
    }

    for (gp::UInt32 depth = 0u; depth <= 4u; ++depth)
    {
        gp::String candidateFile = probeDir;
        candidateFile.append("/source/shaders/private/deferred/GBuffer.hlsl");
        if (gp::platform::FileSystem::isFile(candidateFile))
        {
            outRepoRoot = std::move(probeDir);
            return true;
        }

        const gp::USize lastSlash = probeDir.findLastOf("/\\");
        if (lastSlash == gp::String::npos || lastSlash == 0u)
        {
            break;
        }
        probeDir.resize(lastSlash);
    }
    return false;
}

/// @brief Mounts the shader roots, loads the Vulkan compiler backend and configures the compiler manager.
/// @param[in,out] state State to initialize; `errorMessage` is set when it fails.
void initializeState(TestShaderCompilerState& state) noexcept
{
    gp::String repoRoot{};
    if (!findRepoRoot(repoRoot))
    {
        state.errorMessage = gp::String("source/shaders not found above the test executable directory.");
        return;
    }

    gp::String shaderRoot = repoRoot;
    shaderRoot.append("/source/shaders");
    gp::String renderCoreRoot = repoRoot;
    renderCoreRoot.append("/source/runtime/rendercore/shaders");
    gp::String rendererTestsRoot = repoRoot;
    rendererTestsRoot.append("/source/runtime/renderer/tests");
    if (!state.includeResolver.mountDirectory("/Engine/Shaders", shaderRoot) ||
        !state.includeResolver.mountDirectory("/Engine/RenderCore", renderCoreRoot) ||
        !state.includeResolver.mountDirectory(kRendererTestsShaderMount, rendererTestsRoot))
    {
        state.errorMessage = gp::String("failed to mount the shader directories under ");
        state.errorMessage.append(repoRoot);
        return;
    }

    if (!gp::shaderc::loadShaderFormatModuleForInterface(gp::rhi::InterfaceType::Vulkan, state.targetFormat))
    {
        state.errorMessage = gp::String("failed to load the shaderc/vulkan module (is gp-shaderc-vulkan built?).");
        return;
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
    // A failed disk tier only costs compile time; the memory tier and the compiler still work.
    static_cast<void>(state.shaderCache.initialize(cacheConfig));

    gp::shaderc::ShaderCompilerManagerConfig managerConfig{};
    managerConfig.formatRegistry = &gp::shaderc::ShaderFormatRegistry::get();
    managerConfig.includeResolver = &state.includeResolver;
    managerConfig.shaderCache = &state.shaderCache;
    state.compilerManager.initialize(managerConfig);
    state.isReady = true;
}

/// @brief Returns the process-lifetime compiler state, initializing it on first use.
/// @return Shared compiler state; check `isReady` before compiling.
[[nodiscard]] TestShaderCompilerState& getState() noexcept
{
    static TestShaderCompilerState state{};
    static const bool isInitialized = (initializeState(state), true);
    static_cast<void>(isInitialized);
    return state;
}

}   // namespace

bool compileTestShaderResult(
    const gp::StringView path,
    const gp::StringView entryPoint,
    const gp::rhi::shader::ShaderFrequency frequency,
    const gp::shaderc::ShaderModel shaderModel,
    const gp::StringView defineName,
    gp::shaderc::ShaderCompileResult& outResult
) noexcept
{
    TestShaderCompilerState& state = getState();
    if (!state.isReady)
    {
        ADD_FAILURE() << "Test shader compiler unavailable: " << state.errorMessage.cString();
        return false;
    }

    gp::shaderc::ShaderCompileRequest request{};
    if (!path.startsWith("/"))
    {
        request.virtualPath = gp::String("/Engine/Shaders/private/");
    }
    request.virtualPath.append(path);
    request.entryPoint = gp::String(entryPoint);
    request.frequency = frequency;
    request.targetFormat = state.targetFormat;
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
    if (const char* const deviceDefine = gp::renderer::getDeviceShaderDefine(); deviceDefine != nullptr)
    {
        request.macros.define(gp::StringView(deviceDefine), "1");
    }

    if (!state.compilerManager.compileSync(request, outResult) || !outResult.isValid())
    {
        ADD_FAILURE() << "Failed to compile " << request.virtualPath.cString() << ":" << request.entryPoint.cString()
                      << "\n"
                      << outResult.diagnostics.formatAll().cString();
        return false;
    }
    return true;
}

gp::Vector<gp::UInt8> compileTestShader(
    const gp::StringView path,
    const gp::StringView entryPoint,
    const gp::rhi::shader::ShaderFrequency frequency,
    const gp::shaderc::ShaderModel shaderModel,
    const gp::StringView defineName
) noexcept
{
    gp::shaderc::ShaderCompileResult result{};
    if (!compileTestShaderResult(path, entryPoint, frequency, shaderModel, defineName, result))
    {
        return gp::Vector<gp::UInt8>{};
    }
    return std::move(result.bytecode);
}

bool findTestRepoRoot(gp::String& outRepoRoot) noexcept
{
    return findRepoRoot(outRepoRoot);
}

}   // namespace gp::renderer::tests
