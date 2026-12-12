// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "shaders/RDGShaderParameterTable.hpp"
#include <gtest/gtest.h>

namespace gp::rdg::tests
{

namespace
{

/// @brief Hand-written parameter struct exposing a table without the macro DSL.
struct ManualParams
{
    gp::UInt32 value{ 0u };

    /// @brief Describes member slot `0`.
    static constexpr RDGShaderParameterMember describeShaderParameter(detail::ShaderParameterSlot<40u>) noexcept
    {
        return RDGShaderParameterMember{ 11ULL, "value", 0u, 4u, RDGShaderParameterKind::Constants };
    }

    /// @brief Describes member slot `1`.
    static constexpr RDGShaderParameterMember describeShaderParameter(detail::ShaderParameterSlot<41u>) noexcept
    {
        return RDGShaderParameterMember{ 22ULL, "uav", 4u, 4u, RDGShaderParameterKind::BufferUAV };
    }

    /// @brief Returns the member table.
    static RDGShaderParameterTable getShaderParameterTable() noexcept
    {
        return {};
    }
};

/// @brief Trivially copyable but without a table.
struct NoTable
{
    gp::UInt32 value{ 0u };
};

/// @brief Has a table but is not trivially copyable.
struct NonTrivialParams
{
    NonTrivialParams() noexcept = default;

    NonTrivialParams(const NonTrivialParams&) noexcept
    {}

    /// @brief Returns the member table.
    static RDGShaderParameterTable getShaderParameterTable() noexcept
    {
        return {};
    }
};

constexpr detail::ShaderParameterMemberArray<2u> kManualMembers =
    detail::makeShaderParameterMembers<ManualParams, 40u>(std::make_index_sequence<2u>{});

}   // namespace

static_assert(!isWritableShaderParameterKind(RDGShaderParameterKind::Constants));
static_assert(!isWritableShaderParameterKind(RDGShaderParameterKind::BufferSRV));
static_assert(!isWritableShaderParameterKind(RDGShaderParameterKind::TextureSRV));
static_assert(isWritableShaderParameterKind(RDGShaderParameterKind::BufferUAV));
static_assert(isWritableShaderParameterKind(RDGShaderParameterKind::TextureUAV));
static_assert(!isWritableShaderParameterKind(RDGShaderParameterKind::Texture));
static_assert(!isWritableShaderParameterKind(RDGShaderParameterKind::Sampler));

static_assert(kManualMembers.members[0].nameHash == 11ULL);
static_assert(kManualMembers.members[1].kind == RDGShaderParameterKind::BufferUAV);
static_assert(kManualMembers.countKind(RDGShaderParameterKind::Constants) == 1u);
static_assert(kManualMembers.countKind(RDGShaderParameterKind::BufferUAV) == 1u);
static_assert(kManualMembers.countKind(RDGShaderParameterKind::Sampler) == 0u);
static_assert(kManualMembers.getView().size() == 2u);

TEST(RDGShaderParameterTableTest, IsWritableShaderParameterKindIsTrueOnlyForUavs)
{
    EXPECT_TRUE(isWritableShaderParameterKind(RDGShaderParameterKind::BufferUAV));
    EXPECT_TRUE(isWritableShaderParameterKind(RDGShaderParameterKind::TextureUAV));
    EXPECT_FALSE(isWritableShaderParameterKind(RDGShaderParameterKind::Texture));
    EXPECT_FALSE(isWritableShaderParameterKind(RDGShaderParameterKind::Sampler));
}

TEST(RDGShaderParameterTableTest, MakeShaderParameterMembersGathersSlotsInOrder)
{
    const RDGShaderParameterTable table = kManualMembers.getView();

    ASSERT_EQ(table.size(), 2u);
    EXPECT_EQ(table[0].nameHash, 11ULL);
    EXPECT_STREQ(table[0].name, "value");
    EXPECT_EQ(table[0].offset, 0u);
    EXPECT_EQ(table[1].nameHash, 22ULL);
    EXPECT_STREQ(table[1].name, "uav");
    EXPECT_EQ(table[1].offset, 4u);
    EXPECT_EQ(table[1].size, 4u);
}

TEST(RDGShaderParameterTableTest, CountKindCountsEveryMatchingMember)
{
    EXPECT_EQ(kManualMembers.countKind(RDGShaderParameterKind::Constants), 1u);
    EXPECT_EQ(kManualMembers.countKind(RDGShaderParameterKind::TextureUAV), 0u);
}

TEST(RDGShaderParameterTableTest, ConceptRequiresATableAndTrivialCopies)
{
    EXPECT_TRUE(IsShaderParameterStruct<ManualParams>);
    EXPECT_FALSE(IsShaderParameterStruct<NoTable>);
    EXPECT_FALSE(IsShaderParameterStruct<NonTrivialParams>);
}

}   // namespace gp::rdg::tests
