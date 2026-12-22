// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "debug/VulkanDeviceFault.hpp"
#include "containers/views/StringView.hpp"   // IWYU pragma: keep
#include <gtest/gtest.h>

namespace gp::rhi::vulkan::tests
{

TEST(VulkanDeviceFaultTest, FormatsTheFaultingBlockAndTheVendorRecord)
{
    VkDeviceFaultAddressInfoEXT address{};
    address.addressType = VK_DEVICE_FAULT_ADDRESS_TYPE_READ_INVALID_EXT;
    address.reportedAddress = 0x12345678u;
    address.addressPrecision = 0x1000u;
    VkDeviceFaultVendorInfoEXT vendor{};
    vendor.description[0] = 'X';
    vendor.vendorFaultCode = 0x1Fu;
    vendor.vendorFaultData = 0x2u;

    const gp::String report = formatVulkanDeviceFault(
        "MMU fault",
        gp::ConstVectorView<VkDeviceFaultAddressInfoEXT>(&address, 1u),
        gp::ConstVectorView<VkDeviceFaultVendorInfoEXT>(&vendor, 1u)
    );
    EXPECT_EQ(
        report.view(),
        gp::StringView(
            "Device fault: MMU fault\n  invalid read: 0x12345000 - 0x12345fff\n" "  vendor: X (code 0x1f, data 0x2)"
        )
    );
}

TEST(VulkanDeviceFaultTest, HandlesAMissingDescriptionAndAnExactAddress)
{
    VkDeviceFaultAddressInfoEXT address{};
    address.addressType = VK_DEVICE_FAULT_ADDRESS_TYPE_WRITE_INVALID_EXT;
    address.reportedAddress = 0x40u;
    const gp::String report =
        formatVulkanDeviceFault(nullptr, gp::ConstVectorView<VkDeviceFaultAddressInfoEXT>(&address, 1u), {});
    EXPECT_EQ(report.view(), gp::StringView("Device fault: no description\n  invalid write: 0x40 - 0x40"));
}

}   // namespace gp::rhi::vulkan::tests
