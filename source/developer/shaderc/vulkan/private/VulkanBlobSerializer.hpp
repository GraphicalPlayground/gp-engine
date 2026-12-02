// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "VulkanBlobTypes.hpp"

namespace gp::shaderc::vulkan
{

/// @brief Serializes a `GpvsShaderBlob` into the exact `GPVS` v1 wire format consumed by
///        `rhi/vulkan::parseVulkanShaderCode()`.
class VulkanBlobSerializer final
{
public:
    VulkanBlobSerializer() = delete;
    ~VulkanBlobSerializer() = delete;

    /// @brief Serializes `blob` into a contiguous little-endian `GPVS` v1 byte buffer.
    /// @param[in] blob Populated `GpvsShaderBlob` containing header, resource table, and SPIR-V words.
    /// @return Serialized `GPVS` v1 byte array ready for `DynamicRHI::create*Shader()`.
    [[nodiscard]] static gp::Vector<gp::UInt8> serialize(const GpvsShaderBlob& blob) noexcept;
};

}   // namespace gp::shaderc::vulkan
