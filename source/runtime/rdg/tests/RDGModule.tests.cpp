// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "RDGModule.hpp"
#include "modules/ModuleEnums.hpp"
#include "modules/ModuleManager.hpp"
#include "RDGBase.hpp"
#include <gtest/gtest.h>

namespace gp::rdg::tests
{

TEST(RDGModuleTest, ConstantsMatchLockedArchitectureBudgets)
{
    EXPECT_EQ(kMaxFramesInFlight, 3u);
    EXPECT_EQ(kDefaultFrameArenaPageBytes, 65536u);
    EXPECT_EQ(kDefaultPoolEvictFrameAge, 60u);
    EXPECT_EQ(kDefaultTransientHeapBytes, 128u * 1024u * 1024u);
}

TEST(RDGModuleTest, DirectLifecycleAndPersistentContract)
{
    RDGModule module;

    EXPECT_FALSE(module.isInitialized());
    EXPECT_FALSE(module.supportsDynamicReloading());
    EXPECT_FALSE(module.isGameModule());
    EXPECT_EQ(module.getInterfaceTag(), RDGModule::kInterfaceTag);
    EXPECT_NE(module.getInterfaceTag(), 0ULL);

    ASSERT_TRUE(module.onStartupModule());
    EXPECT_TRUE(module.isInitialized());
    EXPECT_EQ(RDGModule::get(), &module);

    // Startup is idempotent when already active.
    EXPECT_TRUE(module.onStartupModule());
    EXPECT_EQ(RDGModule::get(), &module);

    module.onShutdownModule();
    EXPECT_FALSE(module.isInitialized());
    EXPECT_EQ(RDGModule::get(), nullptr);

    // Shutdown is idempotent when already inactive.
    module.onShutdownModule();
    EXPECT_FALSE(module.isInitialized());
}

TEST(RDGModuleTest, DynamicModuleManagerLoadAndTeardown)
{
    gp::modules::ModuleManager manager;

    gp::modules::ModuleLoadResult loadResult = gp::modules::ModuleLoadResult::NotFound;
    gp::modules::IModule* const loaded = manager.loadModule("rdg", &loadResult);
    ASSERT_NE(loaded, nullptr);
    EXPECT_EQ(loadResult, gp::modules::ModuleLoadResult::Success);
    EXPECT_TRUE(manager.isModuleLoaded("rdg"));
    EXPECT_EQ(loaded->getInterfaceTag(), RDGModule::kInterfaceTag);
    EXPECT_FALSE(loaded->supportsDynamicReloading());
    ASSERT_NE(RDGModule::get(), nullptr);
    EXPECT_TRUE(RDGModule::get()->isInitialized());

    // Persistent host module rejects hot-reload phase unloading, while exit phase tears it down cleanly.
    EXPECT_EQ(
        manager.unloadModule("rdg", gp::modules::ModuleShutdownPhase::HotReload),
        gp::modules::ModuleUnloadResult::NotReloadable
    );
    EXPECT_TRUE(manager.isModuleLoaded("rdg"));

    EXPECT_EQ(
        manager.unloadModule("rdg", gp::modules::ModuleShutdownPhase::Exit), gp::modules::ModuleUnloadResult::Success
    );
    EXPECT_FALSE(manager.isModuleLoaded("rdg"));
    EXPECT_EQ(RDGModule::get(), nullptr);
}

}   // namespace gp::rdg::tests
