// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/strings/String.hpp"     // IWYU pragma: keep
#include "containers/views/StringView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"                   // IWYU pragma: keep
#include "DxcForward.hpp"                    // IWYU pragma: keep
#include "DXCShaderC.hpp"
#include "DxcTypes.hpp"
#include "ShaderCEnums.hpp"
#include "ShaderCForward.hpp"
#include "shaders/ShaderEnums.hpp"

namespace gp::shaderc::dxc
{

/// @brief Thread-safe HLSL Shader Model 6.x compiler frontend backed by Microsoft DirectXShaderCompiler (`DXC`).
/// @details Maintains per-thread `IDxcUtils` and `IDxcCompiler3` instances (`thread_local`) so `gp::thread::JobSystem`
///          worker threads compile HLSL shaders concurrently with zero mutex contention. Supports both SPIR-V (Vulkan /
///          SPIRV-Cross) and DXIL (D3D12) code generation, virtual `#include` resolution via `IShaderIncludeResolver`,
///          and structured diagnostic parsing.
class GP_SHADERC_DXC_API DxcCompiler final
{
public:
    DxcCompiler() = delete;
    ~DxcCompiler() = delete;

    /// @brief Compiles an HLSL `ShaderCompileRequest` into raw SPIR-V or DXIL bytecode.
    /// @note Thread-safe: each calling thread uses its own lazily initialized `IDxcUtils` and `IDxcCompiler3`.
    /// @param[in] request Validated compilation specification (source path or inline override, entry point, macros,
    ///            flags).
    /// @param[in] options DXC target IR and Vulkan/SPIR-V codegen options.
    /// @param[in] includeResolver Optional virtual include resolver (required when `request.sourceOverride` is empty or
    ///            when the shader contains `#include` directives).
    /// @param[out] outOutput Receives compiled bytecode, transitive dependencies, and structured diagnostics.
    /// @return True on success (`outOutput.isValid()`); false on compilation failure or invalid input.
    [[nodiscard]] static bool compile(
        const ShaderCompileRequest& request,
        const DxcCompileOptions& options,
        const IShaderIncludeResolver* includeResolver,
        DxcCompileOutput& outOutput
    ) noexcept;

    /// @brief Builds the DXC target profile string (e.g., `"vs_6_6"`, `"ps_6_6"`, `"cs_6_6"`, `"lib_6_6"`).
    /// @param[in] frequency Pipeline stage frequency.
    /// @param[in] model Target shader model version.
    /// @param[out] outProfile Receives the formatted DXC profile string on success.
    /// @return True if `frequency` maps to a supported DXC profile; false otherwise.
    [[nodiscard]] static bool
        getTargetProfile(rhi::shader::ShaderFrequency frequency, ShaderModel model, gp::String& outProfile) noexcept;

    /// @brief Parses raw UTF-8 DXC error/warning text into structured `ShaderDiagnostic` records.
    /// @details Handles both Clang/SPIR-V style (`file:line:col: error: msg`) and MSVC/HLSL style
    ///          (`file(line,col): warning: msg`), preserving unparsed lines as notes/errors so no compiler feedback is
    ///          ever silently dropped.
    /// @param[in] rawOutput Raw UTF-8 diagnostic buffer emitted by DXC.
    /// @param[in,out] outDiagnostics Destination diagnostic list appended with parsed entries.
    static void parseDiagnostics(gp::StringView rawOutput, ShaderDiagnosticList& outDiagnostics) noexcept;
};

}   // namespace gp::shaderc::dxc
