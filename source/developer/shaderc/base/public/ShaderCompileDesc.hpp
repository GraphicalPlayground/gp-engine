// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"    // IWYU pragma: keep
#include "containers/strings/String.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "hashing/HashingTypes.hpp"        // IWYU pragma: keep
#include "reflection/ShaderReflectionData.hpp"
#include "ShaderCacheKey.hpp"
#include "ShaderCEnums.hpp"
#include "ShaderCForward.hpp"   // IWYU pragma: keep
#include "ShaderCTypes.hpp"
#include "ShaderDiagnostic.hpp"
#include "ShaderMacroDefinition.hpp"
#include "shaders/ShaderEnums.hpp"
#include "shaders/ShaderForward.hpp"

namespace gp::shaderc
{

/// @brief Complete input specification describing one shader compilation job.
/// @details A request can supply either a virtual file path resolved through `IShaderIncludeResolver`, an inline
///          source string (`sourceOverride`), or both (where `virtualPath` provides the logical filename for `#include`
///          relative resolution and diagnostics while `sourceOverride` supplies the text).
struct ShaderCompileRequest
{
    /// @brief Logical virtual path of the root shader file (e.g., `"/Engine/Shaders/GBuffer.hlsl"`).
    gp::String virtualPath{};

    /// @brief Optional in-memory HLSL source text overriding disk lookup for `virtualPath`.
    gp::String sourceOverride{};

    /// @brief Entry-point function name inside the HLSL source (e.g., `"mainVS"`, `"mainPS"`, `"mainCS"`).
    gp::String entryPoint{ "main" };

    /// @brief Optional human-readable debug label embedded into backend shader headers and GPU markers.
    gp::String debugName{};

    /// @brief Programmable pipeline stage to compile.
    rhi::shader::ShaderFrequency frequency{ rhi::shader::ShaderFrequency::Vertex };

    /// @brief Target graphics API and binary envelope format.
    ShaderTargetFormat targetFormat{ ShaderTargetFormat::VulkanSM6 };

    /// @brief HLSL shader model version.
    ShaderModel shaderModel{ ShaderModel::Default };

    /// @brief Bytecode optimization level.
    ShaderOptimizationLevel optimizationLevel{ ShaderOptimizationLevel::Level3 };

    /// @brief Matrix storage layout convention.
    ShaderMatrixPacking matrixPacking{ ShaderMatrixPacking::ColumnMajor };

    /// @brief Compilation feature, debug, and cache control flags.
    ShaderCompileFlags flags{ ShaderCompileFlags::None };

    /// @brief Preprocessor macro definitions injected into this compilation.
    ShaderMacroSet macros{};

    /// @brief Optional permutation identifier within the shader's `ShaderPermutationSpace`.
    gp::UInt32 permutationId{ 0u };

    /// @brief Validates that the request has a concrete target format, an entry point, and a source path or override.
    /// @return True if the request is well-formed and ready to dispatch to an `IShaderFormat` backend.
    [[nodiscard]] bool isValid() const noexcept
    {
        const bool hasSource = !virtualPath.isEmpty() || !sourceOverride.isEmpty();
        return hasSource && !entryPoint.isEmpty() && isValidShaderTargetFormat(targetFormat);
    }
};

/// @brief Output payload produced by compiling a `ShaderCompileRequest`.
/// @details Contains the backend-specific serialized bytecode blob (ready for `DynamicRHI::create*Shader()`), the
///          deterministic cache key, transitive source dependencies for hot-reload tracking, and structured compiler
///          diagnostics.
struct ShaderCompileResult
{
    /// @brief True when compilation completed without errors and produced valid backend bytecode.
    bool succeeded{ false };

    /// @brief Target format that produced this artifact.
    ShaderTargetFormat targetFormat{ ShaderTargetFormat::Invalid };

    /// @brief Pipeline stage of the compiled shader.
    rhi::shader::ShaderFrequency frequency{ rhi::shader::ShaderFrequency::Vertex };

    /// @brief Content-addressed 256-bit Derived Data Cache key.
    ShaderCacheKey cacheKey{};

    /// @brief 128-bit bytecode content hash passed to `rhi::shader::Shader::setHash()`.
    rhi::shader::ShaderHash codeHash{};

    /// @brief Serialized backend bytecode envelope (e.g., `GPVS` v1 blob for `VulkanSM6`).
    gp::Vector<gp::UInt8> bytecode{};

    /// @brief Platform-agnostic shader reflection payload for auto-populating RHI objects and parameter maps.
    ShaderReflectionData reflection{};

    /// @brief All root and `#include` source files consumed during compilation.
    gp::Vector<ShaderSourceDependency> dependencies{};

    /// @brief Structured errors, warnings, and notes emitted by the compiler toolchain.
    ShaderDiagnosticList diagnostics{};

    /// @brief Timing and cache telemetry for this compilation.
    ShaderCompileStats stats{};

    /// @brief Reports whether compilation succeeded and produced a non-empty bytecode blob.
    /// @return True when `succeeded && !bytecode.isEmpty()`.
    [[nodiscard]] bool isValid() const noexcept
    {
        return succeeded && !bytecode.isEmpty();
    }

    /// @brief Reports whether any error diagnostics were emitted.
    /// @return True when `diagnostics.hasErrors()`.
    [[nodiscard]] bool hasErrors() const noexcept
    {
        return diagnostics.hasErrors();
    }
};

}   // namespace gp::shaderc
