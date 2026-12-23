// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "scene/SceneInstantiator.hpp"
#include "assets/RenderAssetBridge.hpp"
#include "maths/simd/quat/QuatF.hpp"
#include "maths/simd/vector/Vector4F.hpp"
#include "scene/components/CameraComponent.hpp"
#include "scene/components/LightComponents.hpp"
#include "scene/components/MeshComponents.hpp"
#include "scene/components/TransformComponents.hpp"
#include "world/World.hpp"
#include <gtest/gtest.h>

namespace gp::engine::tests
{

TEST(SceneInstantiatorTest, SpawnsOneEntityPerRowWithParentsAndComponents)
{
    // Row 0: translated, rotated root light. Row 1: its child mesh with two materials. Row 2: a camera root.
    asset::SceneEntity rows[3]{};
    rows[0].translation[0] = 10.0f;
    rows[0].rotation[1] = 0.70710678f;
    rows[0].rotation[3] = 0.70710678f;
    rows[0].lightIndex = 0;
    rows[1].parentIndex = 0;
    rows[1].scale[2] = 3.0f;
    rows[1].mesh = 42u;
    rows[1].firstMaterial = 0u;
    rows[1].materialCount = 2u;
    rows[2].cameraIndex = 0;
    const asset::AssetId materials[2]{ 7u, 8u };
    asset::SceneLight lights[1]{};
    lights[0].type = asset::SceneLightType::Directional;
    lights[0].intensity = 3.0f;
    asset::SceneCamera cameras[1]{};
    cameras[0].verticalFov = 0.5f;

    asset::SceneBlobView scene{};
    scene.entities = gp::ConstVectorView<asset::SceneEntity>(rows);
    scene.materials = gp::ConstVectorView<asset::AssetId>(materials);
    scene.lights = gp::ConstVectorView<asset::SceneLight>(lights);
    scene.cameras = gp::ConstVectorView<asset::SceneCamera>(cameras);

    ecs::World world{};
    RenderAssetBridge bridge(nullptr);   // No GPU: meshes and materials resolve to invalid (fallback) handles.
    gp::Vector<ecs::Entity> entities{};
    spawnSceneEntities(scene, bridge, world, entities);
    ASSERT_EQ(entities.size(), 3u);

    const LocalTransform* const root = world.get<LocalTransform>(entities[0]);
    ASSERT_NE(root, nullptr);
    EXPECT_FLOAT_EQ(simd::vectorGetX(root->transform.translation), 10.0f);
    EXPECT_FLOAT_EQ(simd::quatGetY(root->transform.rotation), 0.70710678f);
    EXPECT_EQ(world.get<Parent>(entities[0]), nullptr);
    const LightComponent* const light = world.get<LightComponent>(entities[0]);
    ASSERT_NE(light, nullptr);
    EXPECT_EQ(light->type, renderer::GpuLightType::Directional);
    EXPECT_FLOAT_EQ(light->intensity, 3.0f);

    const Parent* const parent = world.get<Parent>(entities[1]);
    ASSERT_NE(parent, nullptr);
    EXPECT_EQ(parent->entity, entities[0]);
    EXPECT_FLOAT_EQ(simd::vectorGetZ(world.get<LocalTransform>(entities[1])->transform.scale), 3.0f);
    const StaticMeshComponent* const mesh = world.get<StaticMeshComponent>(entities[1]);
    ASSERT_NE(mesh, nullptr);
    EXPECT_FALSE(mesh->mesh.isValid());
    EXPECT_NE(world.get<WorldTransform>(entities[1]), nullptr);

    const CameraComponent* const camera = world.get<CameraComponent>(entities[2]);
    ASSERT_NE(camera, nullptr);
    EXPECT_FLOAT_EQ(camera->verticalFovRadians, 0.5f);
    EXPECT_EQ(world.get<StaticMeshComponent>(entities[2]), nullptr);
}

TEST(SceneInstantiatorTest, SkinnedMeshGetsItsJointRun)
{
    // Row 0: a skinned mesh. Rows 1 and 2: its joints, bound in reverse order. Row 3: a skin index on a mesh-less row.
    asset::SceneEntity rows[4]{};
    rows[0].mesh = 42u;
    rows[0].skinIndex = 0;
    rows[3].skinIndex = 0;
    asset::SceneSkin skins[1]{};
    skins[0].jointCount = 2u;
    asset::SceneJoint joints[2]{};
    joints[0].entityIndex = 2;
    joints[0].inverseBindMatrix[3] = -5.0f;
    joints[1].entityIndex = 1;

    asset::SceneBlobView scene{};
    scene.entities = gp::ConstVectorView<asset::SceneEntity>(rows);
    scene.skins = gp::ConstVectorView<asset::SceneSkin>(skins);
    scene.joints = gp::ConstVectorView<asset::SceneJoint>(joints);

    ecs::World world{};
    RenderAssetBridge bridge(nullptr);
    gp::Vector<ecs::Entity> entities{};
    spawnSceneEntities(scene, bridge, world, entities);
    ASSERT_EQ(entities.size(), 4u);

    const SkinnedMeshComponent* const skinned = world.get<SkinnedMeshComponent>(entities[0]);
    ASSERT_NE(skinned, nullptr);
    ASSERT_EQ(skinned->jointCount, 2u);
    const gp::ConstVectorView<SkinJoint> run = getSkinJoints(skinned->jointRunOffset, skinned->jointCount);
    ASSERT_EQ(run.size(), 2u);
    EXPECT_EQ(run[0].entity, entities[2]);
    EXPECT_EQ(run[1].entity, entities[1]);
    EXPECT_FLOAT_EQ(run[0].inverseBindMatrix.m03, -5.0f);
    EXPECT_FLOAT_EQ(run[1].inverseBindMatrix.m00, 1.0f);
    EXPECT_EQ(world.get<SkinnedMeshComponent>(entities[3]), nullptr);   // A skin needs a mesh.
}

TEST(SceneInstantiatorTest, MissingSceneSpawnsNothing)
{
    ecs::World world{};
    RenderAssetBridge bridge(nullptr);
    EXPECT_FALSE(instantiateScene(asset::makeAssetId("game://missing.gltf"), bridge, world));
    EXPECT_FALSE(bridge.getMesh(1u).isValid());
    EXPECT_FALSE(bridge.getTexture(asset::kInvalidAssetId).isValid());
}

TEST(SceneInstantiatorTest, SpotLightKeepsItsConesRangeAndPhysicalIntensity)
{
    asset::SceneEntity rows[1]{};
    rows[0].lightIndex = 0;
    asset::SceneLight lights[1]{};
    lights[0].type = asset::SceneLightType::Spot;
    lights[0].color[0] = 0.5f;
    lights[0].intensity = 800.0f;   // Candela.
    lights[0].range = 12.0f;
    lights[0].innerConeCos = 0.95f;
    lights[0].outerConeCos = 0.85f;

    asset::SceneBlobView scene{};
    scene.entities = gp::ConstVectorView<asset::SceneEntity>(rows);
    scene.lights = gp::ConstVectorView<asset::SceneLight>(lights);

    ecs::World world{};
    RenderAssetBridge bridge(nullptr);
    gp::Vector<ecs::Entity> entities{};
    spawnSceneEntities(scene, bridge, world, entities);
    ASSERT_EQ(entities.size(), 1u);

    const LightComponent* const light = world.get<LightComponent>(entities[0]);
    ASSERT_NE(light, nullptr);
    EXPECT_EQ(light->type, renderer::GpuLightType::Spot);
    EXPECT_FLOAT_EQ(light->color[0], 0.5f);
    EXPECT_FLOAT_EQ(light->intensity, 800.0f);
    EXPECT_FLOAT_EQ(light->range, 12.0f);
    EXPECT_FLOAT_EQ(light->spotCosInner, 0.95f);
    EXPECT_FLOAT_EQ(light->spotCosOuter, 0.85f);
}

TEST(SceneInstantiatorTest, LightWithoutRangeReachesAsFarAsItCanBeSeen)
{
    asset::SceneEntity rows[2]{};
    rows[0].lightIndex = 0;
    rows[1].lightIndex = 1;
    asset::SceneLight lights[2]{};
    lights[0].type = asset::SceneLightType::Point;
    lights[0].intensity = 800.0f;   // Candela: 0.01 lux at 283 m.
    lights[0].range = 0.0f;         // The file gave no range.
    lights[1].type = asset::SceneLightType::Point;
    lights[1].intensity = 0.0f;
    lights[1].range = 0.0f;

    asset::SceneBlobView scene{};
    scene.entities = gp::ConstVectorView<asset::SceneEntity>(rows);
    scene.lights = gp::ConstVectorView<asset::SceneLight>(lights);

    ecs::World world{};
    RenderAssetBridge bridge(nullptr);
    gp::Vector<ecs::Entity> entities{};
    spawnSceneEntities(scene, bridge, world, entities);
    ASSERT_EQ(entities.size(), 2u);

    const LightComponent* const bright = world.get<LightComponent>(entities[0]);
    ASSERT_NE(bright, nullptr);
    EXPECT_NEAR(bright->range, 282.84f, 0.01f);
    EXPECT_NEAR(bright->intensity / (bright->range * bright->range), 0.01f, 1e-5f);

    const LightComponent* const dark = world.get<LightComponent>(entities[1]);
    ASSERT_NE(dark, nullptr);
    EXPECT_FLOAT_EQ(dark->range, LightComponent{}.range);
}

}   // namespace gp::engine::tests
