// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/strings/String.hpp"     // IWYU pragma: keep
#include "containers/views/StringView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"                   // IWYU pragma: keep
#include "ShaderCEnums.hpp"
#include "ShaderCompileDesc.hpp"
#include "shaders/ShaderEnums.hpp"

namespace gp::renderer::tests
{

/// @brief Virtual mount of the renderer test folder, for probe shaders that exist only to test a shipped `.hlsli`.
/// @details A probe lives next to its suite (`tests/pathtracing/RayHitFetchProbe.hlsl`) and is compiled as
///          `"/Engine/RendererTests/pathtracing/RayHitFetchProbe.hlsl"`.
inline constexpr gp::StringView kRendererTestsShaderMount = "/Engine/RendererTests";

/// @brief Compiles a live engine shader to Vulkan bytecode exactly as the editor does (ADR-0069).
/// @details Mounts `/Engine/Shaders` (`source/shaders`), `/Engine/RenderCore` (`source/runtime/rendercore/shaders`)
///          and `kRendererTestsShaderMount` (`source/runtime/renderer/tests`), found by walking up from the test
///          executable. Loads the `shaderc/vulkan` backend once per process and compiles through
///          `ShaderCompilerManager` with the editor's flags: `-O3`, column-major matrices, `defineName=1`.
///          Results are cached per process (memory) and on disk (`<temp>/gp-shaderc-cache`), keyed on the source
///          and every include, so an edited shader is always recompiled.
/// @note A missing source tree or compiler backend is a test failure (`ADD_FAILURE`), never a skip: the suite must
///       not pass without running the shipped shader.
/// @param[in] path Shader path relative to `/Engine/Shaders/private/` (`"virtualgeometry/ClusterCull.hlsl"`), or an
///                 absolute virtual path starting with `/` (`kRendererTestsShaderMount` probes).
/// @param[in] entryPoint HLSL entry point name.
/// @param[in] frequency Pipeline stage of the entry point.
/// @param[in] shaderModel Target shader model; use the value the editor registers the same entry point with.
///                        Mesh and amplification stages are forced to SM 6.6, as in the editor.
/// @param[in] defineName Optional macro defined to `1` (entry selectors such as `GP_DAG_ENTRY_SEED`).
/// @return Backend bytecode ready for `DynamicRHI::create*Shader()` (it converts to `ConstVectorView`), or an
///         empty vector after reporting the compiler diagnostics as a test failure.
[[nodiscard]] gp::Vector<gp::UInt8> compileTestShader(
    gp::StringView path,
    gp::StringView entryPoint,
    gp::rhi::shader::ShaderFrequency frequency,
    gp::shaderc::ShaderModel shaderModel = gp::shaderc::ShaderModel::SM_6_0,
    gp::StringView defineName = gp::StringView{}
) noexcept;

/// @brief Compiles a live engine shader like `compileTestShader`, keeping the whole result (bytecode, reflection).
/// @details Hosts that register the shader with RDG need the reflection to build its `RDGShaderBindingTable`.
/// @param[in] path Same as `compileTestShader`.
/// @param[in] entryPoint HLSL entry point name.
/// @param[in] frequency Pipeline stage of the entry point.
/// @param[in] shaderModel Target shader model (mesh and amplification stages are forced to SM 6.6).
/// @param[in] defineName Optional macro defined to `1`.
/// @param[out] outResult Receives the compile result; untouched diagnostics are reported as a test failure.
/// @return True when `outResult` holds valid bytecode.
[[nodiscard]] bool compileTestShaderResult(
    gp::StringView path,
    gp::StringView entryPoint,
    gp::rhi::shader::ShaderFrequency frequency,
    gp::shaderc::ShaderModel shaderModel,
    gp::StringView defineName,
    gp::shaderc::ShaderCompileResult& outResult
) noexcept;

/// @brief Finds the repository root by walking up from the test executable.
/// @param[out] outRepoRoot Receives the root, without a trailing slash.
/// @return True if a checkout containing `source/shaders/private/deferred/GBuffer.hlsl` was found.
[[nodiscard]] bool findTestRepoRoot(gp::String& outRepoRoot) noexcept;

}   // namespace gp::renderer::tests
