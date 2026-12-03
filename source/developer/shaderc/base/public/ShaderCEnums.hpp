// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "templates/Enums.hpp"

namespace gp::shaderc
{

/// @brief Target graphics API and shader binary format produced by a `IShaderFormat` backend.
/// @details Each enumerator maps 1:1 to a concrete shader format plugin (ADR-0007).
enum class ShaderTargetFormat : gp::UInt8
{
    /// @brief Unspecified or invalid target format.
    Invalid = 0u,

    /// @brief Vulkan SPIR-V 1.5/1.6 packaged in the engine's `GPVS` v1 binary envelope.
    VulkanSM6 = 1u,

    /// @brief Direct3D 12 DXIL Shader Model 6.x binary format.
    D3D12SM6 = 2u,

    /// @brief Apple Metal Shading Language 3.x / AIR binary format.
    MetalMSL3 = 3u,

    /// @brief OpenGL 4.6 GLSL source or SPIR-V binary format.
    OpenGLGLSL460 = 4u,

    /// @brief Legacy Direct3D 11 DXBC Shader Model 5.0 binary format.
    D3D11SM5 = 5u,

    /// @brief Sentinel count of enumerators in `ShaderTargetFormat`.
    Count = 6u
};

/// @brief Total number of enumerators in `ShaderTargetFormat` (including `Invalid`).
inline constexpr gp::USize kShaderTargetFormatCount = static_cast<gp::USize>(ShaderTargetFormat::Count);

/// @brief Target HLSL Shader Model version passed to the compiler frontend.
enum class ShaderModel : gp::UInt8
{
    SM_6_0 = 0u,
    SM_6_1 = 1u,
    SM_6_2 = 2u,
    SM_6_3 = 3u,
    SM_6_4 = 4u,
    SM_6_5 = 5u,
    SM_6_6 = 6u,
    SM_6_7 = 7u,
    SM_6_8 = 8u,

    /// @brief Default modern shader model baseline used across `gp-engine` (bindless + wave ops).
    Default = SM_6_6
};

/// @brief Compiler optimization level applied to generated shader bytecode.
enum class ShaderOptimizationLevel : gp::UInt8
{
    /// @brief Disable optimizations (`-O0`); fastest compile time and best GPU debugger fidelity.
    None = 0u,

    /// @brief Basic optimizations (`-O1`).
    Level1 = 1u,

    /// @brief Moderate optimizations (`-O2`).
    Level2 = 2u,

    /// @brief Maximum runtime performance optimizations (`-O3`; default for shipping/development).
    Level3 = 3u
};

/// @brief Matrix memory layout convention enforced by the shader compiler.
enum class ShaderMatrixPacking : gp::UInt8
{
    /// @brief Column-major matrix packing (`-Zpc`).
    ColumnMajor = 0u,

    /// @brief Row-major matrix packing (`-Zpr`).
    RowMajor = 1u
};

/// @brief Bitmask flags controlling shader compilation behavior, debug output, and backend features.
enum class ShaderCompileFlags : gp::UInt32
{
    /// @brief Default compilation with no extra flags enabled.
    None = 0u,

    /// @brief Emit debug information (`-Zi`) for GPU capture tools (RenderDoc, Nsight, PIX).
    DebugInfo = 1u << 0u,

    /// @brief Embed debug symbols directly into the compiled shader binary (`-Qembed_debug`).
    EmbedDebugInfo = 1u << 1u,

    /// @brief Treat all compiler warnings as hard compilation errors (`-WX`).
    WarningsAsErrors = 1u << 2u,

    /// @brief Force optimization skip regardless of `ShaderOptimizationLevel` (`-Od`).
    SkipOptimization = 1u << 3u,

    /// @brief Enable native 16-bit floating-point and integer types (`-enable-16bit-types`).
    Enable16BitTypes = 1u << 4u,

    /// @brief Compile shader for bindless resource heap indexing.
    BindlessResources = 1u << 5u,

    /// @brief Compile shader for bindless sampler heap indexing.
    BindlessSamplers = 1u << 6u,

    /// @brief Invert clip-space Y coordinate in vertex/geometry/mesh shaders for Vulkan (`-fvk-invert-y`).
    InvertViewportY = 1u << 7u,

    /// @brief Strip non-essential reflection metadata (debug names, validation tables) for shipping cooks.
    StripReflection = 1u << 8u,

    /// @brief Bypass the Derived Data Cache (DDC) lookup and force a fresh compilation.
    BypassCache = 1u << 9u,

    /// @brief Enforce bit-for-bit deterministic output (strip non-deterministic timestamps/paths).
    Deterministic = 1u << 10u
};

/// @brief Severity classification for a structured shader compiler diagnostic message.
enum class ShaderDiagnosticSeverity : gp::UInt8
{
    /// @brief Informational note or include-stack context attached to another diagnostic.
    Note = 0u,

    /// @brief Non-fatal compiler warning.
    Warning = 1u,

    /// @brief Fatal compilation error preventing bytecode emission.
    Error = 2u
};

/// @brief Encoding kind of a `ShaderPermutationDimension`.
enum class ShaderPermutationDimensionKind : gp::UInt8
{
    /// @brief Binary `0` / `1` boolean dimension.
    Boolean = 0u,

    /// @brief Contiguous inclusive integer range `[minValue, maxValue]`.
    IntegerRange = 1u,

    /// @brief Explicit list of sparse integer values (e.g., MSAA counts `{ 1, 2, 4, 8 }`).
    SparseValues = 2u
};

/// @brief Returns a human-readable ASCII name for `format`.
/// @param[in] format Target shader format enumerator.
/// @return Static null-terminated string literal.
[[nodiscard]] inline constexpr const char* getShaderTargetFormatName(const ShaderTargetFormat format) noexcept
{
    switch (format)
    {
    case ShaderTargetFormat::VulkanSM6:
        return "Vulkan_SM6";
    case ShaderTargetFormat::D3D12SM6:
        return "D3D12_SM6";
    case ShaderTargetFormat::MetalMSL3:
        return "Metal_MSL3";
    case ShaderTargetFormat::OpenGLGLSL460:
        return "OpenGL_GLSL460";
    case ShaderTargetFormat::D3D11SM5:
        return "D3D11_SM5";
    case ShaderTargetFormat::Invalid:
    case ShaderTargetFormat::Count:
    default:
        break;
    }

    return "Invalid";
}

/// @brief Reports whether `format` is a valid concrete target format (neither `Invalid` nor `Count`).
/// @param[in] format Target shader format enumerator.
/// @return True when `format` identifies a concrete backend format.
[[nodiscard]] inline constexpr bool isValidShaderTargetFormat(const ShaderTargetFormat format) noexcept
{
    const gp::UInt8 raw = static_cast<gp::UInt8>(format);
    return (raw > static_cast<gp::UInt8>(ShaderTargetFormat::Invalid)) &&
           (raw < static_cast<gp::UInt8>(ShaderTargetFormat::Count));
}

/// @brief Reports whether `format` uses SPIR-V as its primary or intermediate binary representation.
/// @param[in] format Target shader format enumerator.
/// @return True for Vulkan, Metal (via SPIRV-Cross), OpenGL, and D3D11 cross-compile targets.
[[nodiscard]] inline constexpr bool isSpirvBasedFormat(const ShaderTargetFormat format) noexcept
{
    switch (format)
    {
    case ShaderTargetFormat::VulkanSM6:
    case ShaderTargetFormat::MetalMSL3:
    case ShaderTargetFormat::OpenGLGLSL460:
    case ShaderTargetFormat::D3D11SM5:
        return true;
    case ShaderTargetFormat::D3D12SM6:
    case ShaderTargetFormat::Invalid:
    case ShaderTargetFormat::Count:
    default:
        break;
    }

    return false;
}

/// @brief Returns the DXC shader profile suffix (e.g., `"6_6"`) for `model`.
/// @param[in] model Shader model version.
/// @return Static null-terminated string literal.
[[nodiscard]] inline constexpr const char* getShaderModelProfileSuffix(const ShaderModel model) noexcept
{
    switch (model)
    {
    case ShaderModel::SM_6_0:
        return "6_0";
    case ShaderModel::SM_6_1:
        return "6_1";
    case ShaderModel::SM_6_2:
        return "6_2";
    case ShaderModel::SM_6_3:
        return "6_3";
    case ShaderModel::SM_6_4:
        return "6_4";
    case ShaderModel::SM_6_5:
        return "6_5";
    case ShaderModel::SM_6_6:
        return "6_6";
    case ShaderModel::SM_6_7:
        return "6_7";
    case ShaderModel::SM_6_8:
        return "6_8";
    default:
        break;
    }

    return "6_6";
}

/// @brief Returns a lowercase ASCII label for `severity` (`"note"`, `"warning"`, or `"error"`).
/// @param[in] severity Diagnostic severity enumerator.
/// @return Static null-terminated string literal.
[[nodiscard]] inline constexpr const char*
    getShaderDiagnosticSeverityName(const ShaderDiagnosticSeverity severity) noexcept
{
    switch (severity)
    {
    case ShaderDiagnosticSeverity::Note:
        return "note";
    case ShaderDiagnosticSeverity::Warning:
        return "warning";
    case ShaderDiagnosticSeverity::Error:
        return "error";
    default:
        break;
    }

    return "unknown";
}

/// @brief Tests whether `flags` contains all bits set in `flag`.
/// @param[in] flags Combined compile flags bitmask.
/// @param[in] flag Single or combined flag bit(s) to test.
/// @return True when `(flags & flag) == flag`.
[[nodiscard]] inline constexpr bool
    hasShaderCompileFlag(const ShaderCompileFlags flags, const ShaderCompileFlags flag) noexcept
{
    return (static_cast<gp::UInt32>(flags) & static_cast<gp::UInt32>(flag)) == static_cast<gp::UInt32>(flag);
}

}   // namespace gp::shaderc

GP_ENABLE_ENUM_BITWISE_OPERATIONS(gp::shaderc::ShaderCompileFlags);
