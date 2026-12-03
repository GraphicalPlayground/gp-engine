// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "IShaderFormat.hpp"
#include "VulkanShaderC.hpp"

namespace gp::shaderc::vulkan
{

/// @brief Concrete `IShaderFormat` backend targeting Vulkan 1.3 SPIR-V packaged in the engine's `GPVS` v1 envelope.
/// @details Compiles HLSL Shader Model 6.x via `shaderc/dxc` to SPIR-V, reflects all descriptor bindings, uniform
///          buffers, vertex inputs, push constants, and specialization constants via `SPIRV-Reflect`, patches the
///          SPIR-V `OpEntryPoint` name to `main_<sizeHex8>_<crcHex8>` to prevent `VkPipelineCache` collisions, and
///          serializes the exact `GPVS` v1 binary header consumed by `rhi/vulkan::parseVulkanShaderCode()`.
/// @note Thread-safe: `compile()` holds no mutable instance state and delegates to thread-local DXC instances.
class GP_SHADERC_VULKAN_API VulkanShaderFormat final : public IShaderFormat
{
public:
    /// @brief Current schema version folded into `ShaderCacheKey` digests for `VulkanSM6` artifacts.
    /// @note 3: a pixel shader's `inOutMask` holds its render-target outputs, not its inputs.
    static constexpr gp::UInt32 kFormatVersion = 3u;

    /// @brief Constructs the Vulkan shader format backend.
    VulkanShaderFormat() noexcept = default;

    /// @brief Destroys the Vulkan shader format backend.
    virtual ~VulkanShaderFormat() noexcept override = default;

    /// @brief Descriptor set of the runtime bindless heap, right after the per-stage sets.
    /// @details Shaders declare heap arrays with an explicit `[[vk::binding(b, 5)]]`; reflection and set patching
    ///          leave that set alone, since the runtime owns its layout. Must match the runtime heap set index.
    static constexpr gp::UInt32 kBindlessDescriptorSet = 5u;

    /// @brief Maps an RHI `ShaderFrequency` to its dedicated Vulkan descriptor set index (`shader_stage::Stage`).
    /// @param[in] frequency Pipeline stage frequency.
    /// @return Descriptor set index (`Vertex=0, Pixel=1, Geometry=2, Mesh=3, Amplification=4, Compute=0, RayGen=0..3`).
    [[nodiscard]] static gp::UInt32 getDescriptorSetForFrequency(rhi::shader::ShaderFrequency frequency) noexcept;

    /// @copydoc IShaderFormat::getTargetFormat()
    [[nodiscard]] virtual ShaderTargetFormat getTargetFormat() const noexcept override;

    /// @copydoc IShaderFormat::getFormatName()
    [[nodiscard]] virtual gp::StringView getFormatName() const noexcept override;

    /// @copydoc IShaderFormat::getFormatVersion()
    [[nodiscard]] virtual gp::UInt32 getFormatVersion() const noexcept override;

    /// @copydoc IShaderFormat::supportsFrequency()
    [[nodiscard]] virtual bool supportsFrequency(rhi::shader::ShaderFrequency frequency) const noexcept override;

    /// @copydoc IShaderFormat::compile()
    [[nodiscard]] virtual bool compile(
        const ShaderCompileRequest& request,
        const IShaderIncludeResolver* includeResolver,
        ShaderCompileResult& outResult
    ) const noexcept override;
};

}   // namespace gp::shaderc::vulkan
