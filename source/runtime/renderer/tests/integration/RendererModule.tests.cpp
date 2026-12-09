// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "RDGBase.hpp"
#include "RDGModule.hpp"
#include "Renderer.hpp"
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

TEST(RendererModuleTest, LifecycleAndRDGLinkage)
{
    RendererModule module;

    EXPECT_FALSE(module.isInitialized());
    EXPECT_TRUE(module.supportsDynamicReloading());
    EXPECT_EQ(module.getInterfaceTag(), RendererModule::kInterfaceTag);
    EXPECT_NE(RendererModule::kInterfaceTag, gp::rdg::RDGModule::kInterfaceTag);
    EXPECT_EQ(gp::rdg::kMaxFramesInFlight, 3u);

    ASSERT_TRUE(module.onStartupModule());
    EXPECT_TRUE(module.isInitialized());

    module.onShutdownModule();
    EXPECT_FALSE(module.isInitialized());
}

}   // namespace gp::renderer::tests
