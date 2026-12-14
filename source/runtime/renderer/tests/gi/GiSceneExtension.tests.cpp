// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "gi/GiSceneExtension.hpp"
#include "../support/DeferredFrameHarness.hpp"
#include "../support/RendererTestRHI.hpp"
#include "builder/RDGBuilder.hpp"
#include "CoreMinimal.hpp"
#include "gi/GiSceneData.hpp"
#include "gi/GiTypes.hpp"
#include "maths/matrix/Matrix3x4.hpp"
#include "memory/allocators/LinearAllocator.hpp"
#include "memory/pointers/UniquePtr.hpp"
#include "resources/GpuResourceManager.hpp"
#include "scene/extensions/SceneExtensionRegistry.hpp"
#include "scene/GpuScene.hpp"
#include "scene/RenderScene.hpp"
#include "scene/RenderView.hpp"
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

/// @brief Guard that resets `r.Gi.Method` to `"None"` when leaving scope.
struct ScopedGiMethodReset final
{
    ~ScopedGiMethodReset() noexcept
    {
        setConsoleVariable("r.Gi.Method", "None");
    }
};

/// @brief NullRHI fixture for unit-testing `GiSceneExtension` and `GiSceneData`.
class GiSceneExtensionTest : public ::testing::Test
{
protected:
    virtual void SetUp() override
    {
        setConsoleVariable("r.Gi.Method", "None");
        ASSERT_TRUE(m_rhi.initialize(rhi::kNullRHIModuleName));
        m_resources = gp::makeUnique<GpuResourceManager>();
        ASSERT_TRUE(m_gpuScene.initialize());
    }

    virtual void TearDown() override
    {
        m_gpuScene.release();
        m_resources.reset();
        m_rhi.shutdown();
        setConsoleVariable("r.Gi.Method", "None");
    }

    /// @brief Runs one full `onSceneUpdate -> preRender -> postRender` cycle for `extension`.
    /// @param[in,out] extension Extension under test.
    /// @param[in] frameIndex Monotonic RDG frame index.
    /// @param[in] viewCount Number of views passed to `preRender`.
    /// @param[out] outFrameData Receives a copy of the published `GiFrameData`.
    void runExtensionFrame(
        GiSceneExtension& extension, const gp::UInt64 frameIndex, const gp::UInt32 viewCount, GiFrameData& outFrameData
    ) noexcept
    {
        m_scene.beginFrame();
        m_gpuScene.sync(m_scene, *m_resources);

        m_arena.reset();
        m_builder.beginGraph(m_arena, frameIndex);

        extension.onSceneUpdate(m_scene, *m_resources, m_gpuScene);

        RenderView views[4]{};
        const gp::UInt32 clampedCount = (viewCount <= 4u) ? viewCount : 4u;
        for (gp::UInt32 i = 0u; i < clampedCount; ++i)
        {
            views[i].cameraPosition[0] = static_cast<gp::Float32>(i) * 2.0f;
            views[i].frameIndex = static_cast<gp::UInt32>(frameIndex);
        }
        extension.preRender(m_builder, gp::ConstVectorView<RenderView>(views, clampedCount));

        const GiFrameData* const published = m_builder.getBlackboard().tryGet<GiFrameData>();
        if (published != nullptr)
        {
            outFrameData = *published;
        }
        else
        {
            outFrameData = GiFrameData{};
        }

        extension.postRender(m_builder);
        m_builder.endGraph();
        m_scene.clearDirty();
    }

    ValidationRHIScope m_rhi{};
    alignas(64) gp::Byte m_arenaStorage[64 * 1024]{};
    gp::memory::LinearAllocator m_arena{ m_arenaStorage, sizeof(m_arenaStorage), "GiSceneExtensionTest" };
    gp::rdg::RDGBuilder m_builder{};
    gp::UniquePtr<GpuResourceManager> m_resources{};
    RenderScene m_scene{};
    GpuScene m_gpuScene{};
};

}   // namespace

TEST(GiTypesTest, ToStringAndParseRoundTrip)
{
    const GiMethod methods[4] = { GiMethod::None, GiMethod::SSGI, GiMethod::Dynamic, GiMethod::PathTraced };
    const char* const expectedNames[4] = { "None", "SSGI", "Dynamic", "PathTraced" };

    for (gp::UInt32 i = 0u; i < 4u; ++i)
    {
        EXPECT_STREQ(toString(methods[i]), expectedNames[i]);

        GiMethod parsed = GiMethod::None;
        EXPECT_TRUE(tryParseGiMethod(expectedNames[i], parsed));
        EXPECT_EQ(parsed, methods[i]);
    }

    GiMethod parsed = GiMethod::Dynamic;
    EXPECT_TRUE(tryParseGiMethod("  ssgi  ", parsed));
    EXPECT_EQ(parsed, GiMethod::SSGI);

    EXPECT_TRUE(tryParseGiMethod("DYNAMIC", parsed));
    EXPECT_EQ(parsed, GiMethod::Dynamic);

    EXPECT_TRUE(tryParseGiMethod("pathtraced", parsed));
    EXPECT_EQ(parsed, GiMethod::PathTraced);

    EXPECT_TRUE(tryParseGiMethod("off", parsed));
    EXPECT_EQ(parsed, GiMethod::None);

    EXPECT_TRUE(tryParseGiMethod("2", parsed));
    EXPECT_EQ(parsed, GiMethod::Dynamic);

    EXPECT_TRUE(tryParseGiMethod("3", parsed));
    EXPECT_EQ(parsed, GiMethod::PathTraced);

    // Invalid input must return false and leave `parsed` unchanged.
    parsed = GiMethod::SSGI;
    EXPECT_FALSE(tryParseGiMethod("", parsed));
    EXPECT_EQ(parsed, GiMethod::SSGI);
    EXPECT_FALSE(tryParseGiMethod("InvalidMethod", parsed));
    EXPECT_EQ(parsed, GiMethod::SSGI);

    EXPECT_FALSE(requiresGiSceneState(GiMethod::None));
    EXPECT_TRUE(requiresGiSceneState(GiMethod::SSGI));
    EXPECT_TRUE(requiresGiSceneState(GiMethod::Dynamic));
    EXPECT_FALSE(requiresGiSceneState(GiMethod::PathTraced));
}

TEST(GiTypesTest, ConsoleVariableSelectsMethodAndFallsBackToNone)
{
    ScopedGiMethodReset resetGuard{};

    EXPECT_EQ(getConfiguredGiMethod(), GiMethod::None);

    setConsoleVariable("r.Gi.Method", "SSGI");
    EXPECT_EQ(getConfiguredGiMethod(), GiMethod::SSGI);

    setConsoleVariable("r.Gi.Method", "Dynamic");
    EXPECT_EQ(getConfiguredGiMethod(), GiMethod::Dynamic);

    setConsoleVariable("r.Gi.Method", "PathTraced");
    EXPECT_EQ(getConfiguredGiMethod(), GiMethod::PathTraced);

    setConsoleVariable("r.Gi.Method", "UnknownMode");
    EXPECT_EQ(getConfiguredGiMethod(), GiMethod::None);

    setConsoleVariable("r.Gi.Method", "None");
    EXPECT_EQ(getConfiguredGiMethod(), GiMethod::None);
}

TEST_F(GiSceneExtensionTest, InactiveByDefaultAndPublishesInactiveFrameData)
{
    GiSceneExtension extension{};
    EXPECT_EQ(extension.getMethod(), GiMethod::None);
    EXPECT_FALSE(extension.isSceneDataAllocated());
    EXPECT_EQ(extension.getSceneData(), nullptr);

    GiFrameData frameData{};
    runExtensionFrame(extension, 0ULL, 1u, frameData);

    EXPECT_EQ(frameData.method, GiMethod::None);
    EXPECT_FALSE(frameData.isActive);
    EXPECT_EQ(frameData.sceneData, nullptr);
    EXPECT_FALSE(frameData.sceneStateBuffer.isValid());
    EXPECT_FALSE(extension.isSceneDataAllocated());
    EXPECT_EQ(extension.getStats().allocationGeneration, 0u);
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u);
}

TEST_F(GiSceneExtensionTest, MirrorsInstancesDirtyBoundsAndPrunesStaleViews)
{
    RenderInstanceDesc desc{};
    desc.worldFromLocal = math::Matrix3x4F::identity();
    const RenderInstanceHandle first = m_scene.addInstance(desc);
    const RenderInstanceHandle second = m_scene.addInstance(desc);
    ASSERT_TRUE(first.isValid());
    ASSERT_TRUE(second.isValid());

    GiSceneExtension extension{};
    extension.setMethod(GiMethod::Dynamic);

    GiFrameData frameData{};
    runExtensionFrame(extension, 0ULL, 2u, frameData);

    ASSERT_TRUE(extension.isSceneDataAllocated());
    ASSERT_NE(extension.getSceneData(), nullptr);
    EXPECT_TRUE(frameData.isActive);
    EXPECT_EQ(frameData.method, GiMethod::Dynamic);
    EXPECT_EQ(frameData.trackedInstanceCount, 2u);
    EXPECT_GE(frameData.dirtyBoundsCount, 2u);
    EXPECT_EQ(frameData.viewCount, 2u);
    EXPECT_TRUE(frameData.sceneStateBuffer.isValid());
    EXPECT_EQ(extension.getSceneData()->getViewStateCount(), 2u);

    // Render with only 1 view past the stale threshold; view 1 must be pruned automatically.
    const gp::UInt64 staleFrame = GiSceneData::kMaxStaleViewFrames + 2ULL;
    runExtensionFrame(extension, staleFrame, 1u, frameData);
    EXPECT_EQ(extension.getSceneData()->getViewStateCount(), 1u);
    EXPECT_NE(extension.getSceneData()->findViewState(0ULL), nullptr);
    EXPECT_EQ(extension.getSceneData()->findViewState(1ULL), nullptr);

    extension.release();
    EXPECT_FALSE(extension.isSceneDataAllocated());
    EXPECT_EQ(extension.getSceneData(), nullptr);
    EXPECT_FALSE(extension.getStats().hasGpuStateBuffer);
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u);
}

TEST_F(GiSceneExtensionTest, RapidMethodTogglesAllocateAndReleaseWithoutLeaks)
{
    RenderInstanceDesc desc{};
    desc.worldFromLocal = math::Matrix3x4F::identity();
    ASSERT_TRUE(m_scene.addInstance(desc).isValid());

    GiSceneExtension extension{};
    const GiMethod sequence[] = {
        GiMethod::None,    GiMethod::Dynamic, GiMethod::Dynamic, GiMethod::SSGI, GiMethod::PathTraced,
        GiMethod::Dynamic, GiMethod::None,    GiMethod::SSGI,    GiMethod::None,
    };

    gp::UInt32 expectedGeneration = 0u;
    GiMethod previousMethod = GiMethod::None;
    gp::UInt64 frameIndex = 0ULL;

    for (const GiMethod method: sequence)
    {
        extension.setMethod(method);
        if (!requiresGiSceneState(method))
        {
            EXPECT_FALSE(extension.isSceneDataAllocated());
            EXPECT_FALSE(extension.getStats().hasGpuStateBuffer);
        }

        const bool allocatesFresh = requiresGiSceneState(method) && (method != previousMethod);
        if (allocatesFresh)
        {
            ++expectedGeneration;
        }

        GiFrameData frameData{};
        runExtensionFrame(extension, frameIndex++, 1u, frameData);

        EXPECT_EQ(frameData.method, method);
        EXPECT_EQ(frameData.isActive, requiresGiSceneState(method));
        EXPECT_EQ(extension.isSceneDataAllocated(), requiresGiSceneState(method));
        EXPECT_EQ(extension.getStats().hasGpuStateBuffer, requiresGiSceneState(method));
        EXPECT_EQ(extension.getStats().allocationGeneration, expectedGeneration);

        previousMethod = method;
    }

    EXPECT_FALSE(extension.isSceneDataAllocated());
    EXPECT_EQ(extension.getStats().trackedInstanceCount, 0u);
    EXPECT_EQ(extension.getStats().viewStateCount, 0u);
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u);
}

TEST(GiSceneExtensionVulkanTest, TogglingGiMethodInDeferredRendererHasNoValidationErrorsOrLeaks)
{
    ScopedGiMethodReset resetGuard{};
    ValidationRHIScope rhi{};
    if (!rhi.initialize(kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }

    gp::UniquePtr<DeferredFrameHarness> harness = gp::makeUnique<DeferredFrameHarness>();
    ASSERT_TRUE(harness->initialize(rhi.getModuleManager()));
    harness->buildReferenceScene();

    const DeferredRenderer* const renderer = harness->getRenderer();
    ASSERT_NE(renderer, nullptr);

    const char* const methodSequence[] = { "None", "SSGI", "Dynamic", "PathTraced", "Dynamic", "None" };
    const GiMethod expectedMethods[] = { GiMethod::None,       GiMethod::SSGI,    GiMethod::Dynamic,
                                         GiMethod::PathTraced, GiMethod::Dynamic, GiMethod::None };

    for (gp::UInt32 i = 0u; i < 6u; ++i)
    {
        setConsoleVariable("r.Gi.Method", methodSequence[i]);
        ASSERT_TRUE(harness->renderFrames(1u));

        const GiSceneStats& stats = renderer->getGiStats();
        EXPECT_EQ(stats.activeMethod, expectedMethods[i]);
        EXPECT_EQ(stats.isSceneDataAllocated, requiresGiSceneState(expectedMethods[i]));
        EXPECT_EQ(stats.hasGpuStateBuffer, requiresGiSceneState(expectedMethods[i]));
        if (requiresGiSceneState(expectedMethods[i]))
        {
            EXPECT_GT(stats.trackedInstanceCount, 0u);
            EXPECT_EQ(stats.viewStateCount, 1u);
        }
        else
        {
            EXPECT_EQ(stats.trackedInstanceCount, 0u);
            EXPECT_EQ(stats.viewStateCount, 0u);
        }
    }

    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u);

    harness.reset();
    rhi.shutdown();
}

}   // namespace gp::renderer::tests
