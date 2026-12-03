// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Array.hpp"
#include "containers/arrays/Vector.hpp"      // IWYU pragma: keep
#include "containers/strings/String.hpp"     // IWYU pragma: keep
#include "containers/views/StringView.hpp"   // IWYU pragma: keep
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "reflection/ShaderReflectionTypes.hpp"
#include "ShaderC.hpp"
#include "shaders/ShaderEnums.hpp"
#include "shaders/ShaderTypes.hpp"

namespace gp::shaderc
{

/// @brief Complete platform-agnostic shader reflection payload extracted offline by a backend reflector.
/// @details Serves as the single source of truth for auto-populating RHI objects (`UniformBufferLayoutDesc`,
///          `VertexDeclarationElementList`, `Shader` validation tables) and building draw-time `ShaderParameterMap`s
///          without runtime SPIR-V/DXIL parsing. Supports CRC-32-verified binary serialization (`'GPRF'` v1) for
///          Derived Data Cache persistence.
struct GP_SHADERC_API ShaderReflectionData
{
    /// @brief Binary envelope magic (`'GPRF'` in little-endian).
    static constexpr gp::UInt32 kBinaryMagic = 0x46525047u;

    /// @brief Binary serialization format version.
    static constexpr gp::UInt32 kBinaryVersion = 1u;

    /// @brief Programmable pipeline stage of this reflected shader.
    rhi::shader::ShaderFrequency frequency{ rhi::shader::ShaderFrequency::Vertex };

    /// @brief Original HLSL entry-point function name.
    gp::String entryPointName{};

    /// @brief Human-readable debug name for GPU markers and RHI validation messages.
    gp::String debugName{};

    /// @brief Compute/mesh/amplification thread group dimensions `(X, Y, Z)` (`{ 0, 0, 0 }` for non-dispatch stages).
    gp::Array<gp::UInt32, 3u> threadGroupSize{ 0u, 0u, 0u };

    /// @brief Required hardware wave/subgroup size (`0` when unspecified).
    gp::UInt8 waveSize{ 0u };

    /// @brief Reflected descriptor bindings (textures, buffers, samplers, UBs, input attachments, AS).
    gp::Vector<ReflectedResourceBinding> bindings{};

    /// @brief Reflected constant/uniform buffers (including `$Globals` packed globals when present).
    gp::Vector<ReflectedUniformBuffer> uniformBuffers{};

    /// @brief Reflected push-constant / root-constant blocks.
    gp::Vector<ReflectedPushConstantRange> pushConstants{};

    /// @brief Reflected stage input variables (vertex attributes for Vertex stage).
    gp::Vector<ReflectedStageVariable> stageInputs{};

    /// @brief Reflected stage output variables (render target outputs for Pixel stage).
    gp::Vector<ReflectedStageVariable> stageOutputs{};

    /// @brief Reflected specialization constants.
    gp::Vector<ReflectedSpecializationConstant> specializationConstants{};

    /// @brief Pre-built RHI buffer stride validation records.
    gp::Vector<rhi::shader::ShaderCodeValidationStride> validationStrides{};

    /// @brief Pre-built RHI SRV binding type validation records.
    gp::Vector<rhi::shader::ShaderCodeValidationType> validationSRVTypes{};

    /// @brief Pre-built RHI UAV binding type validation records.
    gp::Vector<rhi::shader::ShaderCodeValidationType> validationUAVTypes{};

    /// @brief Pre-built RHI uniform buffer minimum byte size validation records.
    gp::Vector<rhi::shader::ShaderCodeValidationUBSize> validationUBSizes{};

public:
    /// @brief Finds a reflected resource binding by its HLSL variable name.
    /// @param[in] name Variable identifier name.
    /// @return Pointer to the matching binding, or `nullptr` if not found.
    [[nodiscard]] const ReflectedResourceBinding* findBinding(gp::StringView name) const noexcept;

    /// @brief Finds a reflected uniform buffer by its HLSL `cbuffer` name.
    /// @param[in] name Uniform buffer name.
    /// @return Pointer to the matching uniform buffer, or `nullptr` if not found.
    [[nodiscard]] const ReflectedUniformBuffer* findUniformBuffer(gp::StringView name) const noexcept;

    /// @brief Returns the `$Globals` packed-globals uniform buffer if the shader declares loose constants.
    /// @return Pointer to the packed-globals uniform buffer, or `nullptr` if absent.
    [[nodiscard]] const ReflectedUniformBuffer* findPackedGlobals() const noexcept;

    /// @brief Finds a stage input variable by hardware `location`.
    /// @param[in] location Input attribute location index.
    /// @return Pointer to the matching stage input, or `nullptr` if not found.
    [[nodiscard]] const ReflectedStageVariable* findStageInput(gp::UInt32 location) const noexcept;

    /// @brief Computes the 32-bit input location bitmask (bit `N` set when `stageInputs` declares location `N`).
    /// @return Bitmask; the vertex-stage `VulkanShaderHeader::inOutMask` (see `computeInOutLocationMask()`).
    [[nodiscard]] gp::UInt32 computeInputLocationMask() const noexcept;

    /// @brief Computes the `VulkanShaderHeader::inOutMask` of this stage.
    /// @details The RHI reads the mask per stage: a vertex shader's is its attribute inputs (vertex input state), a
    ///          pixel shader's is its render-target outputs (any attachment without a bit gets an empty color write
    ///          mask). Every other stage reports its inputs.
    /// @return `stageOutputs` location bitmask for `Pixel`, `computeInputLocationMask()` otherwise.
    [[nodiscard]] gp::UInt32 computeInOutLocationMask() const noexcept;

    /// @brief Serializes this reflection block into a CRC-32-verified `'GPRF'` v1 binary buffer.
    /// @return Contiguous byte buffer.
    [[nodiscard]] gp::Vector<gp::UInt8> serialize() const noexcept;

    /// @brief Deserializes and validates a `'GPRF'` v1 binary buffer into `outData`.
    /// @param[in] bytes Source binary buffer.
    /// @param[out] outData Receives the decoded reflection data on success.
    /// @return True if magic, version, CRC-32, and all bounds checks pass; false otherwise.
    [[nodiscard]] static bool deserialize(gp::ConstVectorView<gp::UInt8> bytes, ShaderReflectionData& outData) noexcept;

    /// @brief Memberwise equality comparison.
    /// @param[in] rhs Reflection payload to compare against.
    /// @return True when every field matches.
    [[nodiscard]] bool operator==(const ShaderReflectionData& rhs) const noexcept;
};

}   // namespace gp::shaderc
