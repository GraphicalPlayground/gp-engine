// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/strings/String.hpp"     // IWYU pragma: keep
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "RHIVulkan.hpp"
#include "VulkanThirdParty.hpp"              // IWYU pragma: keep

namespace gp::rhi::vulkan
{

class VulkanDevice;

/// @brief Formats what the driver recorded about a device fault, one line per address and vendor record.
/// @param[in] description Driver description of the fault, or null.
/// @param[in] addresses Faulting data and instruction addresses.
/// @param[in] vendorInfos Vendor-specific fault records.
/// @return Multi-line report.
[[nodiscard]] GP_RHI_VULKAN_API gp::String formatVulkanDeviceFault(
    const char* description,
    gp::ConstVectorView<VkDeviceFaultAddressInfoEXT> addresses,
    gp::ConstVectorView<VkDeviceFaultVendorInfoEXT> vendorInfos
) noexcept;

/// @brief Logs the fault record of a lost device (`VK_EXT_device_fault`): which GPU addresses faulted, and how.
/// @note Call after a Vulkan function returned `VK_ERROR_DEVICE_LOST`. No effect without the extension.
/// @param[in] device Lost device.
GP_RHI_VULKAN_API void reportVulkanDeviceFault(const VulkanDevice& device) noexcept;

}   // namespace gp::rhi::vulkan
