// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "../support/RendererTestRHI.hpp"
#include "deferred/DeferredRenderer.hpp"
#include "scene/extensions/SceneExtension.hpp"
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

/// @brief Host feature with no hooks of its own.
class HostExtension final : public ISceneExtension
{};

}   // namespace

TEST(DeferredRendererSceneExtensionsTest, RegistersPageStreamingAndRayTracingAndAcceptsHostExtensions)
{
    ValidationRHIScope rhiScope{};
    ASSERT_TRUE(rhiScope.initialize(rhi::kNullRHIModuleName));
    {
        DeferredRenderer renderer{};
        SceneExtensionRegistry& extensions = renderer.getSceneExtensions();
        EXPECT_EQ(extensions.getCount(), 2u);

        HostExtension host{};
        EXPECT_TRUE(extensions.registerExtension(host));
        EXPECT_EQ(extensions.getCount(), 3u);
        EXPECT_TRUE(extensions.unregisterExtension(host));
        EXPECT_EQ(extensions.getCount(), 2u);
    }
}

}   // namespace gp::renderer::tests
