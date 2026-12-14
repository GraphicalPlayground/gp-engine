// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "core/ResourceDeletionQueue.hpp"
#include "device/DynamicRHI.hpp"
#include "device/IDynamicRHIModule.hpp"
#include "device/RHIModuleDiscovery.hpp"
#include "execution/RDGHost.hpp"
#include "hotreload/IRenderFeatureModule.hpp"
#include "memory/Memory.hpp"
#include "modules/ModuleManager.hpp"
#include "validation/ValidationRHI.hpp"
#include "validation/ValidationTypes.hpp"
#include <gtest/gtest.h>

namespace gp::rdg::tests
{

namespace
{

constexpr gp::StringView kFeatureName = "test/history_feature";

/// @brief POD state the feature keeps across reloads.
struct HistorySettings
{
    RDGPooledTextureHandle history{};
    gp::UInt32 exposureSteps{ 0u };
};

/// @brief What the test observes, kept outside any module instance.
struct FeatureTrace
{
    gp::UInt32 nextBuildVersion{ 1u };
    gp::UInt32 settingsVersion{ 1u };
    gp::UInt32 runs[3]{};
    gp::UInt32 liveInstances{ 0u };
    gp::UInt32 unregisterCalls{ 0u };
};

FeatureTrace g_trace{};

struct EmptyPassData
{};

/// @brief Feature whose pass logic depends on the "build" it was created from, standing in for a rebuilt DLL.
class HistoryFeature final : public IRenderFeatureModule
{
public:
    HistoryFeature() noexcept
        : m_buildVersion(g_trace.nextBuildVersion)
        , m_settingsVersion(g_trace.settingsVersion)
    {
        ++g_trace.liveInstances;
    }

    virtual ~HistoryFeature() noexcept override
    {
        --g_trace.liveInstances;
    }

    /// @copydoc IRenderFeatureModule::registerPasses()
    virtual void registerPasses(RDGHost& host, const RDGFeatureId feature) noexcept override
    {
        m_host = &host;
        host.getPassRegistry().registerPass(feature, m_buildVersion == 1u ? &buildV1 : &buildV2, this);
    }

    /// @copydoc IRenderFeatureModule::unregisterPasses()
    virtual void unregisterPasses(RDGHost& host, const RDGFeatureId feature) noexcept override
    {
        static_cast<void>(host);
        static_cast<void>(feature);
        ++g_trace.unregisterCalls;
    }

    /// @copydoc IRenderFeatureModule::getSettingsVersion()
    [[nodiscard]] virtual gp::UInt32 getSettingsVersion() const noexcept override
    {
        return m_settingsVersion;
    }

    /// @copydoc IRenderFeatureModule::getSettings()
    [[nodiscard]] virtual gp::ConstVectorView<gp::UInt8> getSettings() const noexcept override
    {
        return gp::ConstVectorView<gp::UInt8>(reinterpret_cast<const gp::UInt8*>(&m_settings), sizeof(m_settings));
    }

    /// @copydoc IRenderFeatureModule::restoreSettings()
    virtual void restoreSettings(const gp::ConstVectorView<gp::UInt8> settings) noexcept override
    {
        if (settings.size() == sizeof(m_settings))
        {
            gp::memory::copyMemory(&m_settings, settings.data(), sizeof(m_settings));
        }
    }

    HistorySettings m_settings{};
    RDGHost* m_host{ nullptr };
    gp::UInt32 m_buildVersion{ 0u };
    gp::UInt32 m_settingsVersion{ 0u };

private:
    /// @brief Version 1: renders a history texture once and extracts it into the settings.
    static void buildV1(RDGBuilder& builder, const RDGTextureHandle backBuffer, void* const userData) noexcept
    {
        static_cast<void>(backBuffer);
        HistoryFeature* const self = static_cast<HistoryFeature*>(userData);
        ++g_trace.runs[1];
        ++self->m_settings.exposureSteps;
        if (self->m_settings.history.isValid())
        {
            return;
        }
        const RDGTextureHandle history = builder.createTexture(
            "History",
            rhi::resource::TextureCreateDesc::create2D("History", 16, 16, rhi::PixelFormat::R8G8B8A8_UNorm)
                .setFlags(
                    rhi::resource::TextureCreateFlags::RenderTargetable |
                    rhi::resource::TextureCreateFlags::ShaderResource
                )
        );
        static_cast<void>(builder.addPass<EmptyPassData>(
            "RenderHistory",
            RDGPassFlags::Raster,
            [history](RDGPassBuilder& passBuilder, EmptyPassData&) -> void
        {
            EXPECT_TRUE(passBuilder.writeRenderTarget(
                0u, history, rhi::command::RenderTargetLoadAction::Clear, rhi::command::RenderTargetStoreAction::Store
            ));
        },
            [](const RDGPassExecutionContext&, const EmptyPassData&) -> void
        {
        }
        ));
        builder.queueTextureExtraction(history, &self->m_settings.history);
    }

    /// @brief Version 2: only counts its runs; relies on the history extracted by version 1.
    static void buildV2(RDGBuilder& builder, const RDGTextureHandle backBuffer, void* const userData) noexcept
    {
        static_cast<void>(builder);
        static_cast<void>(backBuffer);
        HistoryFeature* const self = static_cast<HistoryFeature*>(userData);
        ++g_trace.runs[2];
        self->m_settings.exposureSteps += 10u;
    }
};

[[nodiscard]] gp::modules::IModule*
    createHistoryFeature(gp::memory::Malloc* const hostMalloc, gp::memory::Malloc** const outBoundShadowMalloc) noexcept
{
    if (outBoundShadowMalloc != nullptr)
    {
        *outBoundShadowMalloc = hostMalloc;
    }
    return new HistoryFeature();
}

void destroyHistoryFeature(gp::modules::IModule* const module) noexcept
{
    delete module;
}

class FeatureHotReloadTest : public ::testing::Test
{
protected:
    gp::modules::ModuleManager m_moduleManager{};
    RDGHost m_host;

    virtual void SetUp() override
    {
        g_trace = FeatureTrace{};
        if (rhi::hasValidDynamicRHI())
        {
            rhi::rhiExit();
        }
        gp::modules::IModule* const module = m_moduleManager.loadModule(rhi::kNullRHIModuleName);
        ASSERT_NE(module, nullptr);
        rhi::DynamicRHI* const nullRHI = static_cast<rhi::IDynamicRHIModule*>(module)->createRHI();
        ASSERT_NE(nullRHI, nullptr);
        rhi::validation::g_rhiValidationBreakOnError = false;
        rhi::validation::g_rhiValidationDeduplicateErrors = false;
        rhi::validation::clearValidationFailures();
        rhi::rhiInit(new rhi::ValidationRHI(nullRHI));
        rhi::rhiPostInit();

        RDGHostDesc desc{};
        desc.createViewport = false;
        ASSERT_TRUE(m_host.initialize(desc));
        ASSERT_TRUE(m_moduleManager.registerStaticModule(kFeatureName, &createHistoryFeature, &destroyHistoryFeature));
    }

    virtual void TearDown() override
    {
        m_host.shutdown();
        static_cast<void>(m_moduleManager.unloadModule(kFeatureName, gp::modules::ModuleShutdownPhase::Exit));
        if (rhi::hasValidDynamicRHI())
        {
            rhi::command::getImmediateCommandList().immediateFlush();
            rhi::resource::ResourceDeletionQueue::flushPendingDeletes(true);
            rhi::rhiExit();
        }
        rhi::validation::clearValidationFailures();
    }
};

}   // namespace

TEST_F(FeatureHotReloadTest, ReloadSwapsPassLogicAndKeepsExtractedHistoryAndSettings)
{
    HistoryFeature* const v1 = static_cast<HistoryFeature*>(m_host.addFeatureModule(m_moduleManager, kFeatureName));
    ASSERT_NE(v1, nullptr);
    const RDGFeatureId feature = RDGHost::makeFeatureId(kFeatureName);
    EXPECT_EQ(feature, RDGHost::makeFeatureId("TEST_history_feature"));
    EXPECT_EQ(m_host.getPassRegistry().getPassCount(feature), 1u);

    EXPECT_TRUE(m_host.renderFrame(nullptr, nullptr, nullptr));
    EXPECT_TRUE(m_host.renderFrame(nullptr, nullptr, nullptr));
    EXPECT_EQ(g_trace.runs[1], 2u);
    const RDGPooledTextureHandle history = v1->m_settings.history;
    ASSERT_TRUE(history.isValid());
    EXPECT_TRUE(m_host.getResourcePool().getTexturePool().isExtracted(history));
    rhi::resource::Texture* const historyTexture = m_host.getResourcePool().getTexturePool().resolve(history);
    ASSERT_NE(historyTexture, nullptr);

    // The "rebuilt DLL" is version 2.
    g_trace.nextBuildVersion = 2u;
    HistoryFeature* const v2 = static_cast<HistoryFeature*>(m_host.reloadFeatureModule(m_moduleManager, kFeatureName));
    ASSERT_NE(v2, nullptr);
    EXPECT_EQ(v2->m_buildVersion, 2u);
    EXPECT_EQ(g_trace.liveInstances, 1u) << "The old instance is gone.";
    EXPECT_EQ(g_trace.unregisterCalls, 1u);
    EXPECT_EQ(m_host.getPassRegistry().getPassCount(feature), 1u) << "No callback into the old instance survives.";

    // POD settings came back, and the extracted texture they name is still the same live pooled resource.
    EXPECT_EQ(v2->m_settings.exposureSteps, 2u);
    EXPECT_EQ(v2->m_settings.history, history);
    EXPECT_TRUE(m_host.getResourcePool().getTexturePool().isExtracted(history));
    EXPECT_EQ(m_host.getResourcePool().getTexturePool().resolve(history), historyTexture);

    EXPECT_TRUE(m_host.renderFrame(nullptr, nullptr, nullptr));
    EXPECT_EQ(g_trace.runs[1], 2u) << "Version 1 logic must not run after the reload.";
    EXPECT_EQ(g_trace.runs[2], 1u);
    EXPECT_EQ(v2->m_settings.exposureSteps, 12u);
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

TEST_F(FeatureHotReloadTest, SettingsVersionMismatchStartsFromDefaultsAndRemoveDropsPasses)
{
    HistoryFeature* const v1 = static_cast<HistoryFeature*>(m_host.addFeatureModule(m_moduleManager, kFeatureName));
    ASSERT_NE(v1, nullptr);
    v1->m_settings.exposureSteps = 7u;

    g_trace.settingsVersion = 2u;
    HistoryFeature* const v2 = static_cast<HistoryFeature*>(m_host.reloadFeatureModule(m_moduleManager, kFeatureName));
    ASSERT_NE(v2, nullptr);
    EXPECT_EQ(v2->m_settings.exposureSteps, 0u) << "A different layout must not be restored.";

    EXPECT_TRUE(m_host.removeFeatureModule(m_moduleManager, kFeatureName));
    EXPECT_EQ(m_host.getPassRegistry().getPassCount(), 0u);
    EXPECT_TRUE(m_host.renderFrame(nullptr, nullptr, nullptr));
    EXPECT_EQ(g_trace.runs[1] + g_trace.runs[2], 0u);

    // Non-feature modules are rejected without RTTI.
    EXPECT_EQ(m_host.reloadFeatureModule(m_moduleManager, rhi::kNullRHIModuleName), nullptr);
}

}   // namespace gp::rdg::tests
