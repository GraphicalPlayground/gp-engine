// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "scene/Scene.hpp"
#include "scene/components/MeshComponents.hpp"
#include "scene/components/TransformComponents.hpp"
#include "scene/RenderScene.hpp"
#include "scene/RenderView.hpp"
#include "threading/jobs/JobSystem.hpp"
#include <gtest/gtest.h>

namespace gp::engine::tests
{

namespace
{

/// @brief Spawns `count` mesh entities spread along X.
void spawnMeshes(ecs::World& world, const UInt32 count)
{
    for (UInt32 i = 0u; i < count; ++i)
    {
        const ecs::Entity entity = world.create();
        LocalTransform local{};
        local.transform.translation = simd::vectorSet(static_cast<Float32>(i), 0.0f, 0.0f, 0.0f);
        world.add(entity, local);
        world.add(entity, WorldTransform{});
        world.add(entity, StaticMeshComponent{});
    }
}

}   // namespace

TEST(SceneTest, SystemsRunOnTheJobSystemAndFallBackToTheCallingThread)
{
    gp::thread::JobSystem jobSystem{};
    gp::thread::JobSystemDesc desc{};
    desc.workerThreadCount = 2u;
    desc.standardFiberCount = 16u;
    desc.largeFiberCount = 2u;
    ASSERT_EQ(jobSystem.initialize(desc), gp::thread::JobSystemResult::Success);
    {
        renderer::RenderScene renderScene{};
        Scene scene(renderScene);
        renderer::RenderView view{};

        scene.setJobSystem(&jobSystem);
        spawnMeshes(scene.getWorld(), 3000u);
        scene.update(1.0f, view);
        EXPECT_EQ(renderScene.getInstanceCount(), 3000u);

        // Detached: the same frame work runs serially with identical results.
        scene.setJobSystem(nullptr);
        spawnMeshes(scene.getWorld(), 10u);
        scene.update(1.0f, view);
        EXPECT_EQ(renderScene.getInstanceCount(), 3010u);
    }
    jobSystem.shutdown();
}

}   // namespace gp::engine::tests
