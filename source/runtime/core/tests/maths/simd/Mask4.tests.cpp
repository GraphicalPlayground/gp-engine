// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#include "maths/simd/mask/Mask4D.hpp"
#include "maths/simd/mask/Mask4F.hpp"
#include "maths/simd/mask/Mask4I.hpp"
#include "maths/simd/mask/Mask4Q.hpp"
#include <gtest/gtest.h>
#include <type_traits>   // IWYU pragma: keep

namespace gp::simd::tests
{

namespace
{

template <typename InMaskType>
struct MaskTestTraits;

template <>
struct MaskTestTraits<Mask4F>
{
    using LaneType = gp::UInt32;
    static constexpr LaneType kTrueLane = constants::kTrueMask32;
    static constexpr LaneType kFalseLane = constants::kFalseMask32;
};

template <>
struct MaskTestTraits<Mask4I>
{
    using LaneType = gp::UInt32;
    static constexpr LaneType kTrueLane = constants::kTrueMask32;
    static constexpr LaneType kFalseLane = constants::kFalseMask32;
};

template <>
struct MaskTestTraits<Mask4D>
{
    using LaneType = gp::UInt64;
    static constexpr LaneType kTrueLane = constants::kTrueMask64;
    static constexpr LaneType kFalseLane = constants::kFalseMask64;
};

template <>
struct MaskTestTraits<Mask4Q>
{
    using LaneType = gp::UInt64;
    static constexpr LaneType kTrueLane = constants::kTrueMask64;
    static constexpr LaneType kFalseLane = constants::kFalseMask64;
};

template <typename InMaskType>
class Mask4TypedTest : public ::testing::Test
{};

using AllMaskTypes = ::testing::Types<Mask4F, Mask4D, Mask4I, Mask4Q>;
TYPED_TEST_SUITE(Mask4TypedTest, AllMaskTypes);

}   // namespace

TYPED_TEST(Mask4TypedTest, TrueFalseAndLaneAccessors)
{
    using MaskType = TypeParam;
    using Traits = MaskTestTraits<MaskType>;

    const MaskType allTrueMask = maskTrue();
    const MaskType allFalseMask = maskFalse();

    EXPECT_EQ(maskGetX(allTrueMask), Traits::kTrueLane);
    EXPECT_EQ(maskGetY(allTrueMask), Traits::kTrueLane);
    EXPECT_EQ(maskGetZ(allTrueMask), Traits::kTrueLane);
    EXPECT_EQ(maskGetW(allTrueMask), Traits::kTrueLane);

    EXPECT_EQ(maskGet<Component4::X>(allTrueMask), Traits::kTrueLane);
    EXPECT_EQ(maskGet<Component4::Y>(allTrueMask), Traits::kTrueLane);
    EXPECT_EQ(maskGet<Component4::Z>(allTrueMask), Traits::kTrueLane);
    EXPECT_EQ(maskGet<Component4::W>(allTrueMask), Traits::kTrueLane);

    EXPECT_EQ(maskGetX(allFalseMask), Traits::kFalseLane);
    EXPECT_EQ(maskGetY(allFalseMask), Traits::kFalseLane);
    EXPECT_EQ(maskGetZ(allFalseMask), Traits::kFalseLane);
    EXPECT_EQ(maskGetW(allFalseMask), Traits::kFalseLane);

    const MaskType mixed = maskSet(true, false, true, false);
    EXPECT_EQ(maskGetX(mixed), Traits::kTrueLane);
    EXPECT_EQ(maskGetY(mixed), Traits::kFalseLane);
    EXPECT_EQ(maskGetZ(mixed), Traits::kTrueLane);
    EXPECT_EQ(maskGetW(mixed), Traits::kFalseLane);

    const MaskType fromIntegers = maskSet(Traits::kFalseLane, Traits::kTrueLane, Traits::kFalseLane, Traits::kTrueLane);
    EXPECT_EQ(maskGetX(fromIntegers), Traits::kFalseLane);
    EXPECT_EQ(maskGetY(fromIntegers), Traits::kTrueLane);
    EXPECT_EQ(maskGetZ(fromIntegers), Traits::kFalseLane);
    EXPECT_EQ(maskGetW(fromIntegers), Traits::kTrueLane);
}

TYPED_TEST(Mask4TypedTest, ExhaustiveTruthTableAllTrueAndAnyTrue)
{
    using MaskType = TypeParam;

    for (gp::UInt32 bits = 0u; bits < 16u; ++bits)
    {
        const bool bx = (bits & 1u) != 0u;
        const bool by = (bits & 2u) != 0u;
        const bool bz = (bits & 4u) != 0u;
        const bool bw = (bits & 8u) != 0u;

        const MaskType m = maskSet(bx, by, bz, bw);

        EXPECT_EQ(maskAllTrue(m), bx && by && bz && bw);
        EXPECT_EQ(maskAllTrue2(m), bx && by);
        EXPECT_EQ(maskAllTrue3(m), bx && by && bz);

        EXPECT_EQ(maskAnyTrue(m), bx || by || bz || bw);
        EXPECT_EQ(maskAnyTrue2(m), bx || by);
        EXPECT_EQ(maskAnyTrue3(m), bx || by || bz);
    }
}

TYPED_TEST(Mask4TypedTest, ExhaustiveTruthTableAllEqualAndAnyEqual)
{
    using MaskType = TypeParam;

    for (gp::UInt32 aBits = 0u; aBits < 16u; ++aBits)
    {
        const bool ax = (aBits & 1u) != 0u;
        const bool ay = (aBits & 2u) != 0u;
        const bool az = (aBits & 4u) != 0u;
        const bool aw = (aBits & 8u) != 0u;
        const MaskType a = maskSet(ax, ay, az, aw);

        for (gp::UInt32 bBits = 0u; bBits < 16u; ++bBits)
        {
            const bool bx = (bBits & 1u) != 0u;
            const bool by = (bBits & 2u) != 0u;
            const bool bz = (bBits & 4u) != 0u;
            const bool bw = (bBits & 8u) != 0u;
            const MaskType b = maskSet(bx, by, bz, bw);

            const bool eqX = (ax == bx);
            const bool eqY = (ay == by);
            const bool eqZ = (az == bz);
            const bool eqW = (aw == bw);

            EXPECT_EQ(maskAllEqual(a, b), eqX && eqY && eqZ && eqW);
            EXPECT_EQ(maskAllEqual2(a, b), eqX && eqY);
            EXPECT_EQ(maskAllEqual3(a, b), eqX && eqY && eqZ);

            EXPECT_EQ(maskAnyEqual(a, b), eqX || eqY || eqZ || eqW);
            EXPECT_EQ(maskAnyEqual2(a, b), eqX || eqY);
            EXPECT_EQ(maskAnyEqual3(a, b), eqX || eqY || eqZ);
        }
    }
}

TYPED_TEST(Mask4TypedTest, BitwiseOperationsAndOrXorNot)
{
    using MaskType = TypeParam;
    using Traits = MaskTestTraits<MaskType>;

    const MaskType a = maskSet(true, true, false, false);
    const MaskType b = maskSet(true, false, true, false);

    const MaskType andRes = maskAnd(a, b);
    EXPECT_EQ(maskGetX(andRes), Traits::kTrueLane);
    EXPECT_EQ(maskGetY(andRes), Traits::kFalseLane);
    EXPECT_EQ(maskGetZ(andRes), Traits::kFalseLane);
    EXPECT_EQ(maskGetW(andRes), Traits::kFalseLane);

    const MaskType orRes = maskOr(a, b);
    EXPECT_EQ(maskGetX(orRes), Traits::kTrueLane);
    EXPECT_EQ(maskGetY(orRes), Traits::kTrueLane);
    EXPECT_EQ(maskGetZ(orRes), Traits::kTrueLane);
    EXPECT_EQ(maskGetW(orRes), Traits::kFalseLane);

    const MaskType xorRes = maskXor(a, b);
    EXPECT_EQ(maskGetX(xorRes), Traits::kFalseLane);
    EXPECT_EQ(maskGetY(xorRes), Traits::kTrueLane);
    EXPECT_EQ(maskGetZ(xorRes), Traits::kTrueLane);
    EXPECT_EQ(maskGetW(xorRes), Traits::kFalseLane);

    const MaskType notA = maskNot(a);
    EXPECT_EQ(maskGetX(notA), Traits::kFalseLane);
    EXPECT_EQ(maskGetY(notA), Traits::kFalseLane);
    EXPECT_EQ(maskGetZ(notA), Traits::kTrueLane);
    EXPECT_EQ(maskGetW(notA), Traits::kTrueLane);

    EXPECT_TRUE(maskAllEqual(maskNot(notA), a));
}

TEST(Mask4ConversionTest, CrossMaskCastsPreserveAllLanes)
{
    const Mask4F mf = maskSet(true, false, true, false);
    const Mask4I mi = maskToMask4I(mf);
    EXPECT_EQ(maskGetX(mi), constants::kTrueMask32);
    EXPECT_EQ(maskGetY(mi), constants::kFalseMask32);
    EXPECT_EQ(maskGetZ(mi), constants::kTrueMask32);
    EXPECT_EQ(maskGetW(mi), constants::kFalseMask32);

    const Mask4F mfRoundTrip = maskToMask4F(mi);
    EXPECT_TRUE(maskAllEqual(mf, mfRoundTrip));

    const Mask4D md = maskSet(false, true, false, true);
    const Mask4Q mq = maskToMask4Q(md);
    EXPECT_EQ(maskGetX(mq), constants::kFalseMask64);
    EXPECT_EQ(maskGetY(mq), constants::kTrueMask64);
    EXPECT_EQ(maskGetZ(mq), constants::kFalseMask64);
    EXPECT_EQ(maskGetW(mq), constants::kTrueMask64);

    const Mask4D mdRoundTrip = maskToMask4D(mq);
    EXPECT_TRUE(maskAllEqual(md, mdRoundTrip));
}

}   // namespace gp::simd::tests
