// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "ShaderPermutation.hpp"
#include "containers/arrays/Array.hpp"
#include "ShaderMacroDefinition.hpp"
#include <gtest/gtest.h>

namespace gp::shaderc::tests
{

TEST(ShaderPermutationDimensionTest, BooleanDimensionEncodeDecodeAndMacroApplication)
{
    const ShaderPermutationDimension dim = ShaderPermutationDimension::makeBoolean(gp::StringView("USE_FOG"));
    ASSERT_TRUE(dim.isValid());
    EXPECT_EQ(dim.getKind(), ShaderPermutationDimensionKind::Boolean);
    EXPECT_EQ(dim.getValueCount(), 2u);
    EXPECT_EQ(dim.getMacroName(), gp::StringView("USE_FOG"));

    gp::Int32 decoded = -1;
    ASSERT_TRUE(dim.decodeValue(0u, decoded));
    EXPECT_EQ(decoded, 0);
    ASSERT_TRUE(dim.decodeValue(1u, decoded));
    EXPECT_EQ(decoded, 1);
    EXPECT_FALSE(dim.decodeValue(2u, decoded));

    gp::UInt32 encoded = 99u;
    ASSERT_TRUE(dim.encodeValue(0, encoded));
    EXPECT_EQ(encoded, 0u);
    ASSERT_TRUE(dim.encodeValue(1, encoded));
    EXPECT_EQ(encoded, 1u);
    EXPECT_FALSE(dim.encodeValue(2, encoded));
    EXPECT_FALSE(dim.encodeValue(-1, encoded));

    ShaderMacroSet macros{};
    ASSERT_TRUE(dim.applyToMacroSet(1u, macros));
    gp::StringView macroVal{};
    ASSERT_TRUE(macros.findValue(gp::StringView("USE_FOG"), macroVal));
    EXPECT_EQ(macroVal, gp::StringView("1"));

    EXPECT_FALSE(ShaderPermutationDimension::makeBoolean(gp::StringView{}).isValid());
}

TEST(ShaderPermutationDimensionTest, IntegerRangeSupportsNegativeBoundsAndRejectsInvalidRanges)
{
    const ShaderPermutationDimension dim =
        ShaderPermutationDimension::makeIntegerRange(gp::StringView("CASCADE_BIAS"), -1, 2);
    ASSERT_TRUE(dim.isValid());
    EXPECT_EQ(dim.getKind(), ShaderPermutationDimensionKind::IntegerRange);
    EXPECT_EQ(dim.getValueCount(), 4u);

    for (gp::UInt32 idx = 0u; idx < 4u; ++idx)
    {
        gp::Int32 value = 0;
        ASSERT_TRUE(dim.decodeValue(idx, value));
        EXPECT_EQ(value, static_cast<gp::Int32>(idx) - 1);

        gp::UInt32 roundTrip = 99u;
        ASSERT_TRUE(dim.encodeValue(value, roundTrip));
        EXPECT_EQ(roundTrip, idx);
    }

    gp::UInt32 outOfRange = 0u;
    EXPECT_FALSE(dim.encodeValue(-2, outOfRange));
    EXPECT_FALSE(dim.encodeValue(3, outOfRange));
    EXPECT_FALSE(ShaderPermutationDimension::makeIntegerRange(gp::StringView("BAD"), 5, 2).isValid());
}

TEST(ShaderPermutationDimensionTest, SparseValuesSupportsNonContiguousDomainsAndRejectsDuplicates)
{
    const gp::Array<gp::Int32, 4u> msaaCounts = { 1, 2, 4, 8 };
    const ShaderPermutationDimension dim = ShaderPermutationDimension::makeSparseValues(
        gp::StringView("MSAA_SAMPLES"), gp::ConstVectorView<gp::Int32>(msaaCounts.data(), msaaCounts.size())
    );
    ASSERT_TRUE(dim.isValid());
    EXPECT_EQ(dim.getKind(), ShaderPermutationDimensionKind::SparseValues);
    EXPECT_EQ(dim.getValueCount(), 4u);

    gp::UInt32 slot = 99u;
    ASSERT_TRUE(dim.encodeValue(4, slot));
    EXPECT_EQ(slot, 2u);
    EXPECT_FALSE(dim.encodeValue(3, slot));

    gp::Int32 decoded = 0;
    ASSERT_TRUE(dim.decodeValue(3u, decoded));
    EXPECT_EQ(decoded, 8);

    const gp::Array<gp::Int32, 3u> duplicateValues = { 1, 4, 4 };
    const ShaderPermutationDimension invalidDup = ShaderPermutationDimension::makeSparseValues(
        gp::StringView("DUP"), gp::ConstVectorView<gp::Int32>(duplicateValues.data(), duplicateValues.size())
    );
    EXPECT_FALSE(invalidDup.isValid());
}

TEST(ShaderPermutationSpaceTest, MixedRadixBijectionMacroApplicationAndStaticPruning)
{
    ShaderPermutationSpace space{};
    EXPECT_EQ(space.getDimensionCount(), 0u);
    EXPECT_EQ(space.getTotalPermutationCount(), 1u);

    const gp::Array<gp::Int32, 3u> msaaValues = { 1, 2, 4 };
    ASSERT_TRUE(space.addDimension(ShaderPermutationDimension::makeBoolean(gp::StringView("USE_SHADOWS"))));
    ASSERT_TRUE(space.addDimension(ShaderPermutationDimension::makeIntegerRange(gp::StringView("QUALITY"), 0, 2)));
    ASSERT_TRUE(space.addDimension(
        ShaderPermutationDimension::makeSparseValues(
            gp::StringView("MSAA"), gp::ConstVectorView<gp::Int32>(msaaValues.data(), msaaValues.size())
        )
    ));

    // Duplicate macro name rejected
    EXPECT_FALSE(space.addDimension(ShaderPermutationDimension::makeBoolean(gp::StringView("USE_SHADOWS"))));

    // 2 * 3 * 3 = 18 total permutations
    EXPECT_EQ(space.getDimensionCount(), 3u);
    EXPECT_EQ(space.getTotalPermutationCount(), 18u);

    // Verify exact bijection across all 18 permutation IDs
    gp::Vector<gp::Int32> decoded{};
    for (gp::UInt32 id = 0u; id < space.getTotalPermutationCount(); ++id)
    {
        ASSERT_TRUE(space.decode(id, decoded));
        ASSERT_EQ(decoded.size(), 3u);

        gp::UInt32 reencoded = 999u;
        ASSERT_TRUE(space.encode(gp::ConstVectorView<gp::Int32>(decoded), reencoded));
        EXPECT_EQ(reencoded, id);
    }

    EXPECT_FALSE(space.decode(18u, decoded));

    // Apply a specific permutation to a macro set
    const gp::Array<gp::Int32, 3u> targetValues = { 1, 2, 4 };
    gp::UInt32 targetId = 0u;
    ASSERT_TRUE(space.encode(gp::ConstVectorView<gp::Int32>(targetValues.data(), targetValues.size()), targetId));

    ShaderMacroSet macros{};
    ASSERT_TRUE(space.applyToMacroSet(targetId, macros));
    gp::StringView val{};
    ASSERT_TRUE(macros.findValue(gp::StringView("USE_SHADOWS"), val));
    EXPECT_EQ(val, gp::StringView("1"));
    ASSERT_TRUE(macros.findValue(gp::StringView("QUALITY"), val));
    EXPECT_EQ(val, gp::StringView("2"));
    ASSERT_TRUE(macros.findValue(gp::StringView("MSAA"), val));
    EXPECT_EQ(val, gp::StringView("4"));

    // Prune dead combinations: disallow QUALITY == 0 when USE_SHADOWS == 1
    gp::Vector<gp::UInt32> validIds{};
    space.enumerateValidPermutations(
        [](const gp::UInt32 /*id*/, const gp::ConstVectorView<gp::Int32> values) noexcept -> bool
    {
        const bool useShadows = (values[0u] != 0);
        const gp::Int32 quality = values[1u];
        return !(useShadows && (quality == 0));
    },
        validIds
    );

    // 3 pruned permutations (USE_SHADOWS=1, QUALITY=0, MSAA in {1,2,4}) -> 15 surviving
    EXPECT_EQ(validIds.size(), 15u);

    space.clear();
    EXPECT_EQ(space.getDimensionCount(), 0u);
    EXPECT_EQ(space.getTotalPermutationCount(), 1u);
}

TEST(ShaderPermutationSpaceTest, OverflowGuardRejectsExceeding32BitSpace)
{
    ShaderPermutationSpace space{};
    ASSERT_TRUE(space.addDimension(ShaderPermutationDimension::makeIntegerRange(gp::StringView("D0"), 0, 65535)));
    EXPECT_FALSE(space.addDimension(ShaderPermutationDimension::makeIntegerRange(gp::StringView("D1"), 0, 65535)));
    // 65536 * 65536 = 2^32 > UINT32_MAX -> must fail cleanly
    EXPECT_EQ(space.getDimensionCount(), 1u);
    EXPECT_EQ(space.getTotalPermutationCount(), 65536u);
}

}   // namespace gp::shaderc::tests
