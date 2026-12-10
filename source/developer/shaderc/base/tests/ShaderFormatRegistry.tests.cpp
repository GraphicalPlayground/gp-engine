// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "ShaderFormatRegistry.hpp"
#include "IShaderFormat.hpp"
#include "memory/pointers/UniquePtr.hpp"
#include "platforms/base/system/ScopedThread.hpp"
#include "ShaderCompileDesc.hpp"
#include "threading/atomics/Atomic.hpp"
#include <gtest/gtest.h>

namespace gp::shaderc::tests
{

namespace
{

/// @brief Minimal deterministic `IShaderFormat` stub used to validate registry contracts and dispatch.
class MockShaderFormat final : public IShaderFormat
{
public:
    /// @brief Constructs a mock format bound to `target`.
    /// @param[in] target Target format reported by this mock.
    /// @param[in] version Schema version integer.
    explicit MockShaderFormat(const ShaderTargetFormat target, const gp::UInt32 version = 1u) noexcept
        : m_target(target)
        , m_version(version)
    {}

    /// @copydoc IShaderFormat::getTargetFormat()
    [[nodiscard]] virtual ShaderTargetFormat getTargetFormat() const noexcept override
    {
        return m_target;
    }

    /// @copydoc IShaderFormat::getFormatName()
    [[nodiscard]] virtual gp::StringView getFormatName() const noexcept override
    {
        return gp::StringView(getShaderTargetFormatName(m_target));
    }

    /// @copydoc IShaderFormat::getFormatVersion()
    [[nodiscard]] virtual gp::UInt32 getFormatVersion() const noexcept override
    {
        return m_version;
    }

    /// @copydoc IShaderFormat::supportsFrequency()
    [[nodiscard]] virtual bool supportsFrequency(const rhi::shader::ShaderFrequency frequency) const noexcept override
    {
        return (frequency == rhi::shader::ShaderFrequency::Vertex) ||
               (frequency == rhi::shader::ShaderFrequency::Pixel) ||
               (frequency == rhi::shader::ShaderFrequency::Compute);
    }

    /// @copydoc IShaderFormat::compile()
    [[nodiscard]] virtual bool compile(
        const ShaderCompileRequest& request,
        const IShaderIncludeResolver* const /*includeResolver*/,
        ShaderCompileResult& outResult
    ) const noexcept override
    {
        outResult = ShaderCompileResult{};
        outResult.targetFormat = m_target;
        outResult.frequency = request.frequency;
        if (!request.isValid())
        {
            outResult.diagnostics.addError(gp::StringView("Invalid compile request"));
            return false;
        }
        outResult.bytecode.pushBack(0x47u);
        outResult.bytecode.pushBack(0x50u);
        outResult.bytecode.pushBack(0x56u);
        outResult.bytecode.pushBack(0x53u);
        outResult.succeeded = true;
        return true;
    }

private:
    ShaderTargetFormat m_target{ ShaderTargetFormat::Invalid };
    gp::UInt32 m_version{ 1u };
};

}   // namespace

TEST(ShaderFormatRegistryTest, RegisterLookupUnregisterAndValidationContracts)
{
    ShaderFormatRegistry registry{};
    EXPECT_EQ(registry.getRegisteredCount(), 0u);
    EXPECT_EQ(registry.findFormat(ShaderTargetFormat::VulkanSM6), nullptr);
    EXPECT_FALSE(registry.isFormatRegistered(ShaderTargetFormat::VulkanSM6));

    // Reject null and invalid target formats
    EXPECT_FALSE(registry.registerFormat(nullptr));
    MockShaderFormat invalidFormat(ShaderTargetFormat::Invalid);
    EXPECT_FALSE(registry.registerFormat(&invalidFormat));
    EXPECT_EQ(registry.getRegisteredCount(), 0u);

    // Register Vulkan and D3D12 mocks
    MockShaderFormat vulkanFormat(ShaderTargetFormat::VulkanSM6, 3u);
    MockShaderFormat d3d12Format(ShaderTargetFormat::D3D12SM6, 2u);
    ASSERT_TRUE(registry.registerFormat(&vulkanFormat));
    ASSERT_TRUE(registry.registerFormat(&d3d12Format));

    // Reject duplicate slot registration
    MockShaderFormat duplicateVulkan(ShaderTargetFormat::VulkanSM6, 4u);
    EXPECT_FALSE(registry.registerFormat(&duplicateVulkan));

    EXPECT_EQ(registry.getRegisteredCount(), 2u);
    EXPECT_TRUE(registry.isFormatRegistered(ShaderTargetFormat::VulkanSM6));
    EXPECT_EQ(registry.findFormat(ShaderTargetFormat::VulkanSM6), &vulkanFormat);
    EXPECT_EQ(registry.findFormat(ShaderTargetFormat::D3D12SM6), &d3d12Format);

    gp::Vector<ShaderTargetFormat> registered{};
    registry.getRegisteredFormats(registered);
    ASSERT_EQ(registered.size(), 2u);
    EXPECT_EQ(registered[0u], ShaderTargetFormat::VulkanSM6);
    EXPECT_EQ(registered[1u], ShaderTargetFormat::D3D12SM6);

    // Dispatch compile through resolved format
    IShaderFormat* const resolved = registry.findFormat(ShaderTargetFormat::VulkanSM6);
    ASSERT_NE(resolved, nullptr);
    EXPECT_EQ(resolved->getFormatVersion(), 3u);
    EXPECT_TRUE(resolved->supportsFrequency(rhi::shader::ShaderFrequency::Compute));

    ShaderCompileRequest req{};
    req.sourceOverride = gp::String("[numthreads(8,8,1)] void main() {}");
    req.frequency = rhi::shader::ShaderFrequency::Compute;
    ShaderCompileResult res{};
    ASSERT_TRUE(resolved->compile(req, nullptr, res));
    EXPECT_TRUE(res.isValid());

    // Unregister & clear
    EXPECT_TRUE(registry.unregisterFormat(ShaderTargetFormat::VulkanSM6));
    EXPECT_FALSE(registry.unregisterFormat(ShaderTargetFormat::VulkanSM6));
    EXPECT_EQ(registry.getRegisteredCount(), 1u);

    registry.clear();
    EXPECT_EQ(registry.getRegisteredCount(), 0u);
    EXPECT_EQ(registry.findFormat(ShaderTargetFormat::D3D12SM6), nullptr);
}

TEST(ShaderFormatRegistryTest, ConcurrentSharedReadsRemainSafeUnderContention)
{
    constexpr gp::UInt32 kReaderThreads = 6u;
    constexpr gp::UInt32 kLookupsPerThread = 5000u;

    ShaderFormatRegistry registry{};
    MockShaderFormat vulkanFormat(ShaderTargetFormat::VulkanSM6);
    ASSERT_TRUE(registry.registerFormat(&vulkanFormat));

    gp::thread::Atomic<gp::UInt32> hits{ 0u };
    gp::Vector<gp::UniquePtr<gp::platform::ScopedThread>> workers{};
    workers.reserve(kReaderThreads);

    for (gp::UInt32 t = 0u; t < kReaderThreads; ++t)
    {
        workers.pushBack(
            gp::makeUnique<gp::platform::ScopedThread>(
                [&registry, &vulkanFormat, &hits]() -> void
        {
            for (gp::UInt32 i = 0u; i < kLookupsPerThread; ++i)
            {
                if (registry.findFormat(ShaderTargetFormat::VulkanSM6) == &vulkanFormat)
                {
                    hits.fetchAdd(1u, gp::MemoryOrder::Relaxed);
                }
            }
        }
            )
        );
    }

    for (gp::UniquePtr<gp::platform::ScopedThread>& worker: workers)
    {
        worker->join();
    }

    EXPECT_EQ(hits.load(gp::MemoryOrder::Acquire), kReaderThreads * kLookupsPerThread);
}

}   // namespace gp::shaderc::tests
