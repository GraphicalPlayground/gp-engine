// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/views/StringView.hpp"   // IWYU pragma: keep
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "reflection/ShaderReflectionData.hpp"
#include "ShaderCEnums.hpp"
#include "shaders/ShaderEnums.hpp"
#include "VulkanBlobTypes.hpp"

namespace gp::shaderc::vulkan
{

/// @brief Reflects a compiled SPIR-V module via `SPIRV-Reflect` into both `ShaderReflectionData` and
/// `GpvsShaderHeader`.
/// @details Extracts all descriptor bindings, uniform buffers (`$Globals` and named `cbuffer`s) with full member
///          layouts, push constants, vertex stage inputs, pixel stage outputs, compute thread-group dimensions,
///          specialization constants, input attachments, global immutable samplers, and RHI validation tables.
class SpirvReflector final
{
public:
    SpirvReflector() = delete;
    ~SpirvReflector() = delete;

    /// @brief Reflects `ioSpirvWords`, compacts bindings into canonical UB-first `[0..N-1]` slots matching
    ///        `rhi/vulkan::VulkanDescriptorSetsLayoutInfo`, and populates `outReflection` and `outHeader`.
    /// @param[in,out] ioSpirvWords Valid SPIR-V word stream (binding decorations updated in place to canonical slots).
    /// @param[in] frequency Expected pipeline stage frequency.
    /// @param[in] entryPointName Original HLSL entry-point function name.
    /// @param[in] debugName Optional human-readable shader debug name.
    /// @param[in] compileFlags Compilation flags (e.g., bindless flags, strip reflection).
    /// @param[out] outReflection Populated platform-agnostic `ShaderReflectionData`.
    /// @param[out] outHeader Populated `GpvsShaderHeader` (except `codeHash` and `spirvCRC`, filled after patching).
    /// @return True on success; false if `SPIRV-Reflect` fails to parse the module.
    [[nodiscard]] static bool reflect(
        gp::Vector<gp::UInt32>& ioSpirvWords,
        rhi::shader::ShaderFrequency frequency,
        gp::StringView entryPointName,
        gp::StringView debugName,
        ShaderCompileFlags compileFlags,
        ShaderReflectionData& outReflection,
        GpvsShaderHeader& outHeader
    ) noexcept;
};

}   // namespace gp::shaderc::vulkan
