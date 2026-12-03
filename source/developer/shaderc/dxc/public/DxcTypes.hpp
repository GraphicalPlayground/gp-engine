// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"    // IWYU pragma: keep
#include "containers/strings/String.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "DxcForward.hpp"                  // IWYU pragma: keep
#include "ShaderCTypes.hpp"
#include "ShaderDiagnostic.hpp"

namespace gp::shaderc::dxc
{

/// @brief Intermediate binary representation emitted by the DXC HLSL frontend.
enum class DxcTargetIR : gp::UInt8
{
    /// @brief Khronos SPIR-V bytecode (used by Vulkan and SPIRV-Cross targets).
    Spirv = 0u,

    /// @brief Microsoft DXIL bytecode (used by Direct3D 12).
    Dxil = 1u
};

/// @brief Vulkan/SPIR-V code-generation options passed to DXC when `targetIR == DxcTargetIR::Spirv`.
struct DxcVulkanOptions
{
    /// @brief Target Vulkan SPIR-V environment string (e.g., `"vulkan1.3"`).
    gp::String targetEnv{ "vulkan1.3" };

    /// @brief Descriptor set index assigned to all stage bindings (matches `rhi/vulkan`'s one-set-per-stage model).
    gp::UInt32 descriptorSetIndex{ 0u };

    /// @brief Use DirectX memory layout rules (`-fvk-use-dx-layout`) for constant and structured buffers.
    bool useDxLayout{ true };

    /// @brief Emit `SPV_GOOGLE_hlsl_functionality1` / `SPV_GOOGLE_user_type` reflection decorations (`-fspv-reflect`).
    bool emitReflectDecorations{ false };

    /// @brief Automatically shift binding numbers per resource register class to prevent collisions within a set.
    bool autoShiftBindings{ true };
};

/// @brief Frontend compilation options controlling DXC IR emission.
struct DxcCompileOptions
{
    /// @brief Target IR (`Spirv` or `Dxil`).
    DxcTargetIR targetIR{ DxcTargetIR::Spirv };

    /// @brief SPIR-V / Vulkan-specific backend codegen options (ignored for `Dxil`).
    DxcVulkanOptions vulkan{};
};

/// @brief Raw bytecode, resolved `#include` dependencies, and structured diagnostics produced by `DxcCompiler`.
struct DxcCompileOutput
{
    /// @brief True when DXC returned exit status `S_OK` and emitted non-empty bytecode.
    bool succeeded{ false };

    /// @brief Raw SPIR-V or DXIL bytecode bytes.
    gp::Vector<gp::UInt8> bytecode{};

    /// @brief Optional raw DXIL reflection blob (populated for DXIL targets when available).
    gp::Vector<gp::UInt8> reflectionBlob{};

    /// @brief Root source and all `#include` files resolved during compilation.
    gp::Vector<ShaderSourceDependency> dependencies{};

    /// @brief Structured errors, warnings, and notes parsed from DXC output.
    ShaderDiagnosticList diagnostics{};

    /// @brief Reports whether compilation succeeded with non-empty bytecode.
    /// @return True when `succeeded && !bytecode.isEmpty()`.
    [[nodiscard]] bool isValid() const noexcept
    {
        return succeeded && !bytecode.isEmpty();
    }
};

}   // namespace gp::shaderc::dxc
