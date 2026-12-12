// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "builder/RDGBuilder.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "console/IConsoleManager.hpp"
#include "console/IConsoleVariable.hpp"
#include "core/ResourceDeletionQueue.hpp"
#include "device/DynamicRHI.hpp"
#include "device/IDynamicRHIModule.hpp"
#include "device/RHIModuleDiscovery.hpp"
#include "diagnostics/Assert.hpp"
#include "logging/ILogSink.hpp"
#include "logging/Logger.hpp"
#include "memory/allocators/LinearAllocator.hpp"
#include "memory/Memory.hpp"
#include "modules/ModuleManager.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "resources/RDGResourcePool.hpp"
#include "validation/ValidationRHI.hpp"
#include "validation/ValidationTypes.hpp"
#include <gtest/gtest.h>

namespace gp::rdg::tests
{

/// @brief Redirects `GP_CHECKF` failures into a counter so misuse paths can be asserted without aborting.
struct ScopedCheckCapture final
{
    static inline gp::UInt32 s_hitCount{ 0u };

    gp::diagnostics::AssertHandlerFn m_previous{ nullptr };

    ScopedCheckCapture() noexcept
    {
        s_hitCount = 0u;
        m_previous = gp::diagnostics::setAssertHandler(&ScopedCheckCapture::handleAssert);
    }

    ~ScopedCheckCapture() noexcept
    {
        static_cast<void>(gp::diagnostics::setAssertHandler(m_previous));
    }

    static gp::diagnostics::AssertAction handleAssert(const gp::diagnostics::AssertContext&) noexcept
    {
        ++s_hitCount;
        return gp::diagnostics::AssertAction::Continue;
    }
};

/// @brief Sets a console variable for one scope and restores its previous value on exit.
/// @note Publishes the render-thread snapshot after each change, since RDG samples CVars on the render thread.
class ScopedConsoleVariable final
{
public:
    /// @brief Sets `name` to `value`, remembering the current value.
    /// @param[in] name Registered console variable name.
    /// @param[in] value New value, parsed by the variable.
    ScopedConsoleVariable(const gp::StringView name, const gp::StringView value) noexcept
        : m_variable(gp::console::IConsoleManager::get().findConsoleVariable(name))
    {
        if (m_variable != nullptr)
        {
            m_previous = m_variable->getString();
            static_cast<void>(m_variable->setFromString(value));
            static_cast<void>(gp::console::IConsoleManager::get().syncRenderThreadValues());
        }
    }

    /// @brief Restores the remembered value.
    ~ScopedConsoleVariable() noexcept
    {
        if (m_variable != nullptr)
        {
            static_cast<void>(m_variable->setFromString(m_previous.view()));
            static_cast<void>(gp::console::IConsoleManager::get().syncRenderThreadValues());
        }
    }

    ScopedConsoleVariable(const ScopedConsoleVariable&) = delete;
    ScopedConsoleVariable& operator=(const ScopedConsoleVariable&) = delete;

    /// @brief Checks whether the variable was found.
    /// @return True if `name` is registered.
    [[nodiscard]] bool isValid() const noexcept
    {
        return m_variable != nullptr;
    }

private:
    gp::console::IConsoleVariable* m_variable{ nullptr };
    gp::console::ConsoleString m_previous{};
};

/// @brief Counts error-level records of the Vulkan backend, which is where validation-layer errors are routed.
class RDGVulkanErrorSink final : public gp::log::ILogSink
{
public:
    RDGVulkanErrorSink() noexcept
        : ILogSink(gp::log::LogLevel::Error)
    {}

    virtual void write(const gp::log::LogRecordView& record) noexcept override
    {
        if (record.categoryName == "LogVulkanRHI")
        {
            ++m_errorCount;
            m_lastMessage = gp::String(record.message);
        }
    }

    virtual void flush() noexcept override
    {}

    gp::UInt32 m_errorCount{ 0u };
    gp::String m_lastMessage{};
};

/// @brief Owns an RHI wrapped in `ValidationRHI` plus a builder, a pool and a frame arena, and cycles graph frames.
/// @details Derived fixtures boot the null RHI (setup bookkeeping, recording without validation errors) or the Vulkan
///          RHI (GPU results, skipped on hosts without a usable device). A frame is `beginFrame(n)` → passes →
///          `executeGraph()` (optional) → `endFrame()`; the fixture opens frame 0 and closes the last one.
class RDGDeviceTest : public ::testing::Test
{
protected:
    gp::modules::ModuleManager m_moduleManager{};
    alignas(64) gp::Byte m_arenaStorage[256 * 1024]{};
    gp::memory::LinearAllocator m_arena{ m_arenaStorage, sizeof(m_arenaStorage), "RDGDeviceTest" };
    RDGResourcePool m_pool;
    RDGBuilder m_builder;
    RDGVulkanErrorSink m_vulkanErrors;
    bool m_isRHIActive{ false };
    bool m_isSinkAttached{ false };
    bool m_isFrameOpen{ false };

    /// @brief Loads `moduleName`, wraps its RHI in `ValidationRHI`, and opens frame 0.
    /// @param[in] moduleName RHI module to load.
    /// @return True when the RHI is live; false when the host cannot run it.
    [[nodiscard]] bool startDevice(const gp::StringView moduleName) noexcept
    {
        if (rhi::hasValidDynamicRHI())
        {
            rhi::rhiExit();
        }
        gp::modules::IModule* const module = m_moduleManager.loadModule(moduleName);
        if (module == nullptr || module->getInterfaceTag() != rhi::IDynamicRHIModule::kInterfaceTag)
        {
            return false;
        }
        rhi::IDynamicRHIModule* const rhiModule = static_cast<rhi::IDynamicRHIModule*>(module);
        if (!rhiModule->isSupported())
        {
            return false;
        }

        gp::console::IConsoleVariable* const validation =
            gp::console::IConsoleManager::get().findConsoleVariable("r.Vulkan.EnableValidation");
        if (validation != nullptr)
        {
            static_cast<void>(validation->setFromString("2"));
        }
        m_isSinkAttached = gp::log::Logger::instance().addSink(&m_vulkanErrors) == gp::log::LogResult::Success;

        rhi::DynamicRHI* const dynamicRHI = rhiModule->createRHI();
        if (dynamicRHI == nullptr)
        {
            return false;
        }
        rhi::validation::g_rhiValidationBreakOnError = false;
        rhi::validation::g_rhiValidationDeduplicateErrors = false;
        rhi::validation::clearValidationFailures();
        rhi::rhiInit(new rhi::ValidationRHI(dynamicRHI));
        m_isRHIActive = true;
        rhi::rhiPostInit();

        beginFrame(0ULL);
        return true;
    }

    virtual void TearDown() override
    {
        endFrame();
        m_pool.shutdown();
        if (m_isRHIActive)
        {
            rhi::command::getImmediateCommandList().blockUntilGPUIdle(true);
            rhi::resource::ResourceDeletionQueue::flushPendingDeletes(true);
            rhi::rhiExit();
            m_isRHIActive = false;
        }
        if (m_isSinkAttached)
        {
            static_cast<void>(gp::log::Logger::instance().removeSink(&m_vulkanErrors));
        }
        rhi::validation::clearValidationFailures();
    }

    /// @brief Opens the graph of frame `frameIndex`.
    /// @param[in] frameIndex Frame counter handed to the pool and the builder.
    void beginFrame(const gp::UInt64 frameIndex) noexcept
    {
        m_pool.beginFrame(frameIndex);
        m_builder.beginGraph(m_arena, frameIndex);
        m_isFrameOpen = true;
    }

    /// @brief Closes the open graph and recycles the frame arena.
    void endFrame() noexcept
    {
        if (!m_isFrameOpen)
        {
            return;
        }
        m_builder.endGraph();
        static_cast<void>(m_pool.endFrame());
        m_arena.reset();
        m_isFrameOpen = false;
    }

    /// @brief Compiles and executes the open graph on the immediate list, then waits for the GPU.
    /// @return True if both compile and execute succeeded.
    [[nodiscard]] bool executeGraph() noexcept
    {
        rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
        if (m_builder.compile(m_pool, cmdList).status != RDGCompileStatus::Success || !m_builder.execute(cmdList))
        {
            return false;
        }
        cmdList.blockUntilGPUIdle();
        return true;
    }

    /// @brief Creates a buffer holding `numBytes` of `initialData`, left in `CopySrc` for graph imports.
    /// @param[in] name Debug name.
    /// @param[in] initialData Bytes to upload.
    /// @param[in] numBytes Size of the buffer and of `initialData`.
    /// @return The buffer, or an invalid reference on failure.
    [[nodiscard]] rhi::resource::BufferRef
        createFilledBuffer(const gp::StringView name, const void* const initialData, const gp::UInt32 numBytes) noexcept
    {
        rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
        rhi::resource::BufferRef buffer = cmdList.createBuffer(
            rhi::resource::BufferCreateDesc::create(name, numBytes, 4u, rhi::resource::BufferUsageFlags::Static)
                .setInitialState(rhi::sync::ResourceAccess::CopySrc)
        );
        if (!buffer.isValid())
        {
            return buffer;
        }
        void* const mapped = cmdList.lockBuffer(buffer.get(), 0u, numBytes, rhi::resource::ResourceLockMode::WriteOnly);
        if (mapped != nullptr)
        {
            gp::memory::copyMemory(mapped, initialData, numBytes);
            cmdList.unlockBuffer(buffer.get());
        }
        return buffer;
    }

    /// @brief Returns how many problems the RHI validation layer and the Vulkan driver layer reported.
    /// @return Sum of both counters.
    [[nodiscard]] gp::UInt32 getReportedErrorCount() const noexcept
    {
        return rhi::validation::getValidationFailureCount() + m_vulkanErrors.m_errorCount;
    }
};

/// @brief `RDGDeviceTest` on the null RHI: records every command through validation, returns no GPU data.
class RDGNullDeviceTest : public RDGDeviceTest
{
protected:
    virtual void SetUp() override
    {
        ASSERT_TRUE(startDevice(rhi::kNullRHIModuleName));
    }
};

/// @brief `RDGDeviceTest` on the Vulkan RHI with driver validation; skipped on hosts without a usable device.
class RDGVulkanDeviceTest : public RDGDeviceTest
{
protected:
    virtual void SetUp() override
    {
        if (!startDevice("rhi/vulkan"))
        {
            GTEST_SKIP() << "No usable Vulkan device on this host.";
        }
    }
};

}   // namespace gp::rdg::tests
