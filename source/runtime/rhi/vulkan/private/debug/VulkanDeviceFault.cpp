// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "debug/VulkanDeviceFault.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "device/VulkanDevice.hpp"
#include "loader/VulkanLoader.hpp"
#include "logging/LogFormatter.hpp"
#include "logging/LogMacros.hpp"
#include "VulkanCommon.hpp"
#include "VulkanConfiguration.hpp"

namespace gp::rhi::vulkan
{

namespace
{

/// @brief Names the kind of access a fault address record describes.
/// @param[in] type Record type.
/// @return Static name.
[[nodiscard]] const char* getFaultAddressTypeName(const VkDeviceFaultAddressTypeEXT type) noexcept
{
    switch (type)
    {
    case VK_DEVICE_FAULT_ADDRESS_TYPE_NONE_EXT:
        return "none";
    case VK_DEVICE_FAULT_ADDRESS_TYPE_READ_INVALID_EXT:
        return "invalid read";
    case VK_DEVICE_FAULT_ADDRESS_TYPE_WRITE_INVALID_EXT:
        return "invalid write";
    case VK_DEVICE_FAULT_ADDRESS_TYPE_EXECUTE_INVALID_EXT:
        return "invalid execute";
    case VK_DEVICE_FAULT_ADDRESS_TYPE_INSTRUCTION_POINTER_UNKNOWN_EXT:
        return "instruction pointer (unknown)";
    case VK_DEVICE_FAULT_ADDRESS_TYPE_INSTRUCTION_POINTER_INVALID_EXT:
        return "instruction pointer (invalid)";
    case VK_DEVICE_FAULT_ADDRESS_TYPE_INSTRUCTION_POINTER_FAULT_EXT:
        return "instruction pointer (fault)";
    default:
        return "unrecognized";
    }
}

}   // namespace

gp::String formatVulkanDeviceFault(
    const char* const description,
    const gp::ConstVectorView<VkDeviceFaultAddressInfoEXT> addresses,
    const gp::ConstVectorView<VkDeviceFaultVendorInfoEXT> vendorInfos
) noexcept
{
    gp::String report("Device fault: ");
    report.append((description != nullptr && description[0] != '\0') ? description : "no description");
    char line[VK_MAX_DESCRIPTION_SIZE + 96]{};
    for (const VkDeviceFaultAddressInfoEXT& info: addresses)
    {
        // The precision is a power of two: the fault lies in the block of that size holding the reported address.
        const gp::UInt64 mask = (info.addressPrecision != 0u) ? info.addressPrecision - 1u : 0u;
        static_cast<void>(gp::log::formatTo(
            line,
            "\n  {}: 0x{:x} - 0x{:x}",
            getFaultAddressTypeName(info.addressType),
            static_cast<gp::UInt64>(info.reportedAddress) & ~mask,
            static_cast<gp::UInt64>(info.reportedAddress) | mask
        ));
        report.append(line);
    }
    for (const VkDeviceFaultVendorInfoEXT& info: vendorInfos)
    {
        static_cast<void>(gp::log::formatTo(
            line,
            "\n  vendor: {} (code 0x{:x}, data 0x{:x})",
            static_cast<const char*>(info.description),
            static_cast<gp::UInt64>(info.vendorFaultCode),
            static_cast<gp::UInt64>(info.vendorFaultData)
        ));
        report.append(line);
    }
    return report;
}

void reportVulkanDeviceFault(const VulkanDevice& device) noexcept
{
    if (device.getOptionalExtensions().hasEXTDeviceFault == 0u || dynamic_api::vkGetDeviceFaultInfoEXT == nullptr)
    {
        return;
    }
    VkDeviceFaultCountsEXT counts = zeroVulkanStruct<VkDeviceFaultCountsEXT>(VK_STRUCTURE_TYPE_DEVICE_FAULT_COUNTS_EXT);
    if (dynamic_api::vkGetDeviceFaultInfoEXT(device.getHandle(), &counts, nullptr) < VK_SUCCESS)
    {
        return;
    }
    gp::Vector<VkDeviceFaultAddressInfoEXT> addresses;
    addresses.resize(counts.addressInfoCount);
    gp::Vector<VkDeviceFaultVendorInfoEXT> vendorInfos;
    vendorInfos.resize(counts.vendorInfoCount);
    counts.vendorBinarySize = 0u;   // The binary dump needs a vendor tool to read.

    VkDeviceFaultInfoEXT info = zeroVulkanStruct<VkDeviceFaultInfoEXT>(VK_STRUCTURE_TYPE_DEVICE_FAULT_INFO_EXT);
    info.pAddressInfos = addresses.data();
    info.pVendorInfos = vendorInfos.data();
    if (dynamic_api::vkGetDeviceFaultInfoEXT(device.getHandle(), &counts, &info) < VK_SUCCESS)
    {
        return;
    }
    const gp::String report = formatVulkanDeviceFault(
        info.description,
        gp::ConstVectorView<VkDeviceFaultAddressInfoEXT>(addresses.data(), counts.addressInfoCount),
        gp::ConstVectorView<VkDeviceFaultVendorInfoEXT>(vendorInfos.data(), counts.vendorInfoCount)
    );
    GP_LOG_ERROR(LogVulkanRHI, "{}", report.view());
}

}   // namespace gp::rhi::vulkan
