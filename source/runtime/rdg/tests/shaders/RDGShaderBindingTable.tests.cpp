// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "shaders/RDGShaderBindingTable.hpp"
#include "hashing/Fnv1a.hpp"
#include <gtest/gtest.h>

namespace gp::rdg::tests
{

namespace
{

/// @brief Builds a binding record.
[[nodiscard]] RDGShaderBinding makeBinding(
    const gp::StringView name, const gp::UInt32 slot, const RDGShaderBindingType type = RDGShaderBindingType::Unknown
) noexcept
{
    RDGShaderBinding binding{};
    binding.nameHash = hashShaderParameterName(name);
    binding.binding = slot;
    binding.type = type;
    return binding;
}

}   // namespace

static_assert(
    hashShaderParameterName("gInstanceBounds") == gp::hashing::Fnv1a64::hash("gInstanceBounds", 15u),
    "The binding key must be the shader compiler's 64-bit FNV-1a name hash."
);
static_assert(hashShaderParameterName("gA") != hashShaderParameterName("gB"));

TEST(RDGShaderBindingTableTest, HashShaderParameterNameMatchesFnv1aOfTheIdentifier)
{
    EXPECT_EQ(hashShaderParameterName("$Globals"), gp::hashing::Fnv1a64::hash("$Globals", 8u));
    EXPECT_EQ(hashShaderParameterName(kShaderGlobalConstantsName), hashShaderParameterName("$Globals"));
}

TEST(RDGShaderBindingTableTest, DefaultTableIsEmpty)
{
    const RDGShaderBindingTable table{};

    EXPECT_TRUE(table.isEmpty());
    EXPECT_EQ(table.getBindingCount(), 0u);
    EXPECT_TRUE(table.getBindings().isEmpty());
    EXPECT_EQ(table.findByHash(hashShaderParameterName("gAny")), nullptr);
}

TEST(RDGShaderBindingTableTest, AddBindingKeepsEntriesSortedByNameHash)
{
    RDGShaderBindingTable table{};
    EXPECT_TRUE(table.addBinding(makeBinding("gC", 3u)));
    EXPECT_TRUE(table.addBinding(makeBinding("gA", 1u)));
    EXPECT_TRUE(table.addBinding(makeBinding("gB", 2u)));

    EXPECT_FALSE(table.isEmpty());
    ASSERT_EQ(table.getBindingCount(), 3u);
    const gp::ConstVectorView<RDGShaderBinding> bindings = table.getBindings();
    ASSERT_EQ(bindings.size(), 3u);
    EXPECT_LT(bindings[0].nameHash, bindings[1].nameHash);
    EXPECT_LT(bindings[1].nameHash, bindings[2].nameHash);
}

TEST(RDGShaderBindingTableTest, AddBindingRejectsADuplicateNameAndKeepsTheFirst)
{
    RDGShaderBindingTable table{};
    EXPECT_TRUE(table.addBinding(makeBinding("gA", 1u)));
    EXPECT_FALSE(table.addBinding(makeBinding("gA", 7u)));

    ASSERT_EQ(table.getBindingCount(), 1u);
    const RDGShaderBinding* const found = table.findByHash(hashShaderParameterName("gA"));
    ASSERT_NE(found, nullptr);
    EXPECT_EQ(found->binding, 1u);
}

TEST(RDGShaderBindingTableTest, FindByHashReturnsTheMatchingRecordOrNull)
{
    RDGShaderBindingTable table{};
    RDGShaderBinding storage = makeBinding("gStorage", 4u, RDGShaderBindingType::StorageBuffer);
    storage.set = 2u;
    storage.arrayCount = 8u;
    EXPECT_TRUE(table.addBinding(storage));
    EXPECT_TRUE(table.addBinding(makeBinding("gTexture", 5u, RDGShaderBindingType::SampledTexture)));

    const RDGShaderBinding* const found = table.findByHash(hashShaderParameterName("gStorage"));
    ASSERT_NE(found, nullptr);
    EXPECT_EQ(*found, storage);
    EXPECT_EQ(table.findByHash(hashShaderParameterName("gStripped")), nullptr);
}

TEST(RDGShaderBindingTableTest, ClearRemovesEveryBinding)
{
    RDGShaderBindingTable table{};
    EXPECT_TRUE(table.addBinding(makeBinding("gA", 1u)));
    EXPECT_TRUE(table.addBinding(makeBinding("gB", 2u)));

    table.clear();

    EXPECT_TRUE(table.isEmpty());
    EXPECT_EQ(table.getBindingCount(), 0u);
    EXPECT_EQ(table.findByHash(hashShaderParameterName("gA")), nullptr);
}

TEST(RDGShaderBindingTableTest, CopiesAreIndependent)
{
    RDGShaderBindingTable original{};
    EXPECT_TRUE(original.addBinding(makeBinding("gA", 1u)));

    RDGShaderBindingTable copy = original;
    EXPECT_TRUE(copy.addBinding(makeBinding("gB", 2u)));

    EXPECT_EQ(original.getBindingCount(), 1u);
    EXPECT_EQ(copy.getBindingCount(), 2u);
}

}   // namespace gp::rdg::tests
