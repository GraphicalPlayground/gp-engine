// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// `RenderScene` is plain CPU data: these tests need no RHI, no ECS and no asset system (ADR-0064 R2).

#include "scene/RenderScene.hpp"
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

/// @brief Pure translation transform.
math::Matrix3x4F makeTranslation(const Float32 x)
{
    return math::Matrix3x4F(1.0f, 0.0f, 0.0f, x, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f);
}

/// @brief Instance of mesh `meshIndex` at `x`, with `materialCount` materials.
RenderInstanceDesc
    makeInstance(const UInt32 meshIndex, const Float32 x, const gp::ConstVectorView<MaterialHandle> materials = {})
{
    RenderInstanceDesc desc{};
    desc.mesh = MeshHandle{ meshIndex, 1u };
    desc.materials = materials;
    desc.worldFromLocal = makeTranslation(x);
    return desc;
}

/// @brief Returns the dirty runs of `scene`.
gp::Vector<RenderSceneRange> getDirtyRanges(const RenderScene& scene)
{
    gp::Vector<RenderSceneRange> ranges{};
    scene.collectDirtyRanges(ranges);
    return ranges;
}

}   // namespace

TEST(RenderSceneTest, AddPacksInstancesDenselyAndMarksThemDirty)
{
    RenderScene scene{};
    const RenderInstanceHandle a = scene.addInstance(makeInstance(1u, 1.0f));
    const RenderInstanceHandle b = scene.addInstance(makeInstance(2u, 2.0f));
    const RenderInstanceHandle c = scene.addInstance(makeInstance(3u, 3.0f));
    ASSERT_TRUE(a.isValid() && b.isValid() && c.isValid());

    EXPECT_EQ(scene.getInstanceCount(), 3u);
    EXPECT_EQ(scene.findInstanceIndex(b), 1u);
    EXPECT_FLOAT_EQ(scene.getWorldFromLocal()[2].m03, 3.0f);
    EXPECT_EQ(scene.getPrevWorldFromLocal()[2], scene.getWorldFromLocal()[2]);   // No motion on the first frame.
    // clang-format off
    EXPECT_EQ(scene.getInstanceData()[1].mesh, (MeshHandle{ 2u, 1u }));
    // clang-format on
    EXPECT_EQ(scene.getInstanceHandles()[0], a);

    const gp::Vector<RenderSceneRange> ranges = getDirtyRanges(scene);
    ASSERT_EQ(ranges.size(), 1u);
    EXPECT_EQ(ranges[0].first, 0u);
    EXPECT_EQ(ranges[0].count, 3u);

    scene.clearDirty();
    EXPECT_TRUE(getDirtyRanges(scene).isEmpty());
}

TEST(RenderSceneTest, RemoveSwapsTheLastInstanceIntoTheHole)
{
    RenderScene scene{};
    const RenderInstanceHandle a = scene.addInstance(makeInstance(1u, 1.0f));
    const RenderInstanceHandle b = scene.addInstance(makeInstance(2u, 2.0f));
    const RenderInstanceHandle c = scene.addInstance(makeInstance(3u, 3.0f));
    scene.clearDirty();

    scene.removeInstance(a);
    EXPECT_EQ(scene.getInstanceCount(), 2u);
    EXPECT_EQ(scene.findInstanceIndex(a), kInvalidHandleIndex);
    EXPECT_EQ(scene.findInstanceIndex(b), 1u);
    EXPECT_EQ(scene.findInstanceIndex(c), 0u);   // Moved from 2 to 0, handle still resolves.
    EXPECT_EQ(scene.getInstanceHandles()[0], c);
    // clang-format off
    EXPECT_EQ(scene.getInstanceData()[0].mesh, (MeshHandle{ 3u, 1u }));
    // clang-format on
    EXPECT_FLOAT_EQ(scene.getWorldFromLocal()[0].m03, 3.0f);

    // Only the filled hole needs a re-upload; the shrunk tail is simply past the count.
    const gp::Vector<RenderSceneRange> ranges = getDirtyRanges(scene);
    ASSERT_EQ(ranges.size(), 1u);
    EXPECT_EQ(ranges[0].first, 0u);
    EXPECT_EQ(ranges[0].count, 1u);

    // Removing the last element moves nothing; removing a stale handle does nothing.
    scene.clearDirty();
    scene.removeInstance(b);
    scene.removeInstance(a);
    EXPECT_EQ(scene.getInstanceCount(), 1u);
    EXPECT_EQ(scene.findInstanceIndex(c), 0u);
    EXPECT_TRUE(getDirtyRanges(scene).isEmpty());

    // A new instance reuses no stale handle.
    const RenderInstanceHandle d = scene.addInstance(makeInstance(4u, 4.0f));
    EXPECT_NE(d, a);
    EXPECT_NE(d, b);
    EXPECT_EQ(scene.findInstanceIndex(d), 1u);
}

TEST(RenderSceneTest, BonePalettesFollowTheirInstanceAndMarkItDirty)
{
    RenderScene scene{};
    const RenderInstanceHandle a = scene.addInstance(makeInstance(1u, 1.0f));
    const RenderInstanceHandle b = scene.addInstance(makeInstance(2u, 2.0f));
    EXPECT_EQ(scene.getInstanceBones(0u).size(), 0u);   // Rigid until posed.
    scene.clearDirty();

    const math::Matrix3x4F bones[2] = { makeTranslation(5.0f), makeTranslation(6.0f) };
    scene.setInstanceBones(b, gp::ConstVectorView<math::Matrix3x4F>(bones, 2u));
    ASSERT_EQ(scene.getInstanceBones(1u).size(), 2u);
    EXPECT_FLOAT_EQ(scene.getInstanceBones(1u)[1].m03, 6.0f);
    const gp::Vector<RenderSceneRange> ranges = getDirtyRanges(scene);
    ASSERT_EQ(ranges.size(), 1u);
    EXPECT_EQ(ranges[0].first, 1u);

    // The palette moves with its instance into the hole, and is dropped with it.
    scene.removeInstance(a);
    ASSERT_EQ(scene.getInstanceBones(0u).size(), 2u);
    EXPECT_FLOAT_EQ(scene.getInstanceBones(0u)[0].m03, 5.0f);
    EXPECT_EQ(scene.getInstanceBones(1u).size(), 0u);                              // Out of range.
    scene.setInstanceBones(a, gp::ConstVectorView<math::Matrix3x4F>(bones, 1u));   // Stale: no effect.
    EXPECT_EQ(scene.getInstanceBones(0u).size(), 2u);
    scene.setInstanceBones(b, {});
    EXPECT_EQ(scene.getInstanceBones(0u).size(), 0u);
}

TEST(RenderSceneTest, UpdateTransformsTracksMotionAndDirtyRuns)
{
    RenderScene scene{};
    RenderInstanceHandle handles[6]{};
    for (UInt32 i = 0u; i < 6u; ++i)
    {
        handles[i] = scene.addInstance(makeInstance(i, static_cast<Float32>(i)));
    }
    scene.clearDirty();

    // Frame 1: move instances 1, 2 and 4 (4 twice); a stale handle is skipped.
    scene.beginFrame();
    const RenderInstanceHandle batch[4]{
        handles[1], handles[2], handles[4], RenderInstanceHandle{ 99u, 1u }
    };
    const math::Matrix3x4F transforms[4]{
        makeTranslation(10.0f), makeTranslation(20.0f), makeTranslation(40.0f), makeTranslation(0.0f)
    };
    scene.updateInstanceTransforms(batch, transforms);
    const RenderInstanceHandle again[1]{ handles[4] };
    const math::Matrix3x4F againTransform[1]{ makeTranslation(41.0f) };
    scene.updateInstanceTransforms(again, againTransform);

    EXPECT_FLOAT_EQ(scene.getWorldFromLocal()[1].m03, 10.0f);
    EXPECT_FLOAT_EQ(scene.getPrevWorldFromLocal()[1].m03, 1.0f);
    EXPECT_FLOAT_EQ(scene.getWorldFromLocal()[4].m03, 41.0f);
    EXPECT_FLOAT_EQ(scene.getPrevWorldFromLocal()[4].m03, 4.0f);   // The frame's first prev, not 40.

    gp::Vector<RenderSceneRange> ranges = getDirtyRanges(scene);
    ASSERT_EQ(ranges.size(), 2u);
    EXPECT_EQ(ranges[0].first, 1u);
    EXPECT_EQ(ranges[0].count, 2u);
    EXPECT_EQ(ranges[1].first, 4u);
    EXPECT_EQ(ranges[1].count, 1u);
    scene.clearDirty();

    // Frame 2: instance 2 keeps moving, 1 and 4 stop: they settle (prev = world) and turn dirty once.
    scene.beginFrame();
    const RenderInstanceHandle keepMoving[1]{ handles[2] };
    const math::Matrix3x4F nextTransform[1]{ makeTranslation(21.0f) };
    scene.updateInstanceTransforms(keepMoving, nextTransform);
    EXPECT_FLOAT_EQ(scene.getPrevWorldFromLocal()[1].m03, 10.0f);
    EXPECT_FLOAT_EQ(scene.getPrevWorldFromLocal()[2].m03, 20.0f);
    EXPECT_FLOAT_EQ(scene.getWorldFromLocal()[2].m03, 21.0f);
    EXPECT_FLOAT_EQ(scene.getPrevWorldFromLocal()[4].m03, 41.0f);
    ranges = getDirtyRanges(scene);
    ASSERT_EQ(ranges.size(), 2u);
    EXPECT_EQ(ranges[0].first, 1u);
    EXPECT_EQ(ranges[0].count, 2u);
    EXPECT_EQ(ranges[1].first, 4u);
    scene.clearDirty();

    // Frame 3: only instance 2 settles.
    scene.beginFrame();
    ranges = getDirtyRanges(scene);
    ASSERT_EQ(ranges.size(), 1u);
    EXPECT_EQ(ranges[0].first, 2u);
    EXPECT_EQ(ranges[0].count, 1u);
}

TEST(RenderSceneTest, MaterialRunsAreAllocatedAndReused)
{
    RenderSceneDesc desc{};
    desc.materialSlotCapacity = 4u;
    desc.maxMaterialRuns = 8u;
    RenderScene scene(desc);

    const MaterialHandle materials[3]{
        { 10u, 1u },
        { 11u, 1u },
        { 12u, 1u }
    };
    const RenderInstanceHandle a = scene.addInstance(makeInstance(1u, 0.0f, materials));
    ASSERT_TRUE(a.isValid());
    const UInt32 offset = scene.getInstanceData()[0].materialOffset;
    EXPECT_EQ(scene.getMaterialSlots()[offset + 2u], materials[2]);

    // 3 of 4 slots used: a second 3-material instance does not fit, and nothing is added.
    EXPECT_FALSE(scene.addInstance(makeInstance(2u, 0.0f, materials)).isValid());
    EXPECT_EQ(scene.getInstanceCount(), 1u);

    // Instances without materials take no slot.
    EXPECT_TRUE(scene.addInstance(makeInstance(3u, 0.0f)).isValid());

    scene.removeInstance(a);
    EXPECT_TRUE(scene.addInstance(makeInstance(2u, 0.0f, materials)).isValid());
}

TEST(RenderSceneTest, LightsAreDenseAndTrackDirtiness)
{
    RenderScene scene{};
    EXPECT_FALSE(scene.areLightsDirty());

    GpuLight light{};
    light.range = 1.0f;
    const LightHandle a = scene.addLight(light);
    light.range = 2.0f;
    const LightHandle b = scene.addLight(light);
    light.range = 3.0f;
    const LightHandle c = scene.addLight(light);
    EXPECT_TRUE(scene.areLightsDirty());
    scene.clearDirty();

    light.range = 20.0f;
    scene.updateLight(b, light);
    EXPECT_TRUE(scene.areLightsDirty());
    EXPECT_FLOAT_EQ(scene.getLights()[1].range, 20.0f);
    scene.clearDirty();

    scene.removeLight(a);
    ASSERT_EQ(scene.getLights().size(), 2u);
    EXPECT_FLOAT_EQ(scene.getLights()[0].range, 3.0f);   // `c` swapped into the hole.
    EXPECT_TRUE(scene.areLightsDirty());
    scene.clearDirty();

    // Stale handles are ignored; `c` still resolves after moving.
    scene.updateLight(a, light);
    scene.removeLight(a);
    EXPECT_FALSE(scene.areLightsDirty());
    light.range = 30.0f;
    scene.updateLight(c, light);
    EXPECT_FLOAT_EQ(scene.getLights()[0].range, 30.0f);
}

}   // namespace gp::renderer::tests
