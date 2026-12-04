// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "component/ComponentRegistry.hpp"
#include "component/ComponentSet.hpp"
#include <gtest/gtest.h>

namespace gp::ecs::tests
{

namespace
{

struct Position
{
    Float32 x{ 0.0f };
    Float32 y{ 0.0f };
    Float32 z{ 0.0f };
};

GP_ECS_COMPONENT(Position);

struct alignas(16) Velocity
{
    Float32 value[4]{};
};

GP_ECS_COMPONENT(Velocity);

struct NotAComponent
{
    Int32 value{ 0 };
};

namespace physics
{

struct Mass
{
    Float64 kilograms{ 0.0 };
};

GP_ECS_COMPONENT(Mass);

}   // namespace physics

}   // namespace

static_assert(IsComponent<Position>);
static_assert(IsComponent<physics::Mass>, "ADL must find the registration inside a nested namespace.");
static_assert(!IsComponent<NotAComponent>);

static_assert(kComponentTypeInfo<Position>.size == 12u);
static_assert(kComponentTypeInfo<Position>.alignment == 4u);
static_assert(kComponentTypeInfo<Velocity>.alignment == 16u);
static_assert(kComponentTypeInfo<Position>.nameHash == gp::hashing::BasicStringHash<>("Position").value());
static_assert(kComponentTypeInfo<Position>.nameHash != kComponentTypeInfo<Velocity>.nameHash);

TEST(ComponentRegistryTest, IdsAreDenseInRegistrationOrder)
{
    ComponentRegistry registry;

    EXPECT_EQ(registry.registerComponent<Position>(), 0u);
    EXPECT_EQ(registry.registerComponent<Velocity>(), 1u);
    EXPECT_EQ(registry.registerComponent<physics::Mass>(), 2u);
    EXPECT_EQ(registry.getCount(), 3u);
}

TEST(ComponentRegistryTest, RegistrationIsIdempotent)
{
    ComponentRegistry registry;

    const ComponentId first = registry.registerComponent<Velocity>();
    const ComponentId second = registry.registerComponent<Velocity>();

    EXPECT_EQ(first, second);
    EXPECT_EQ(registry.getCount(), 1u);
}

TEST(ComponentRegistryTest, FindReturnsRegisteredIdOrInvalid)
{
    ComponentRegistry registry;
    EXPECT_EQ(registry.find<Position>(), kInvalidComponentId);

    const ComponentId id = registry.registerComponent<Position>();

    EXPECT_EQ(registry.find<Position>(), id);
    EXPECT_EQ(registry.find(kComponentTypeInfo<Position>.nameHash), id);
    EXPECT_EQ(registry.find<Velocity>(), kInvalidComponentId);
}

TEST(ComponentRegistryTest, GetInfoReturnsSizeAlignmentAndName)
{
    ComponentRegistry registry;
    const ComponentId id = registry.registerComponent<Velocity>();

    const ComponentTypeInfo& info = registry.getInfo(id);

    EXPECT_EQ(info.size, 16u);
    EXPECT_EQ(info.alignment, 16u);
    EXPECT_EQ(info.name, gp::StringView("Velocity"));
}

TEST(ComponentRegistryTest, RegistriesAssignIdsIndependently)
{
    ComponentRegistry first;
    ComponentRegistry second;

    first.registerComponent<Position>();
    first.registerComponent<Velocity>();
    second.registerComponent<Velocity>();

    EXPECT_EQ(first.find<Velocity>(), 1u);
    EXPECT_EQ(second.find<Velocity>(), 0u);
}

TEST(ComponentRegistryTest, ExhaustionReturnsInvalidIdAndKeepsExistingIds)
{
    ComponentRegistry registry;

    for (UInt32 i = 0u; i < kMaxComponents; ++i)
    {
        const ComponentTypeInfo info{ gp::StringView("Synthetic"), 0x1000u + i, 4u, 4u };
        ASSERT_EQ(registry.registerComponent(info), static_cast<ComponentId>(i));
    }

    EXPECT_EQ(registry.getCount(), kMaxComponents);
    EXPECT_EQ(registry.registerComponent<Position>(), kInvalidComponentId);
    EXPECT_EQ(registry.find<Position>(), kInvalidComponentId);

    const ComponentTypeInfo existing{ gp::StringView("Synthetic"), 0x1000u + 7u, 4u, 4u };
    EXPECT_EQ(registry.registerComponent(existing), 7u);
}

TEST(ComponentSetTest, SignatureMatchingUsesRegistryIds)
{
    ComponentRegistry registry;
    const ComponentId position = registry.registerComponent<Position>();
    const ComponentId velocity = registry.registerComponent<Velocity>();
    const ComponentId mass = registry.registerComponent<physics::Mass>();

    ComponentSet archetype;
    archetype.set(position).set(velocity);

    ComponentSet with;
    with.set(position);

    ComponentSet without;
    without.set(mass);

    EXPECT_EQ(sizeof(ComponentSet), 32u);
    EXPECT_TRUE(archetype.containsAll(with));
    EXPECT_FALSE(archetype.intersects(without));
    EXPECT_TRUE(archetype.test(velocity));
    EXPECT_NE(archetype, with);
}

}   // namespace gp::ecs::tests
