// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#include "maths/base/FloatingPoint.hpp"
#include "maths/simd/SimdArg.hpp"
#include "maths/simd/SimdConcepts.hpp"
#include "maths/simd/SimdConfig.hpp"
#include "maths/simd/SimdConstants.hpp"
#include "maths/simd/SimdForward.hpp"
#include "maths/simd/SimdMemory.hpp"
#include "maths/simd/SimdTraits.hpp"
#include "maths/simd/SimdTypes.hpp"
#include <cmath>
#include <gtest/gtest.h>
#include <limits>   // IWYU pragma: keep
#include <type_traits>
#include <utility>

namespace gp::simd::tests
{

namespace
{

struct LargeNonSimdAggregate
{
    gp::UInt64 a{ 0u };
    gp::UInt64 b{ 0u };
    gp::UInt64 c{ 0u };
};

enum class SampleByteEnum : gp::UInt8
{
    Zero = 0u,
    Ten = 10u
};

// Compile-time checks for SimdMemory constexpr helpers
static_assert(!isPowerOfTwo(0u), "0 is not a power of two.");
static_assert(isPowerOfTwo(1u), "1 is a power of two.");
static_assert(isPowerOfTwo(16u), "16 is a power of two.");
static_assert(!isPowerOfTwo(18u), "18 is not a power of two.");

static_assert(isAlignmentValid<gp::Float32>(4u), "4 is valid alignment for Float32.");
static_assert(isAlignmentValid<gp::Float32>(16u), "16 is valid alignment for Float32.");
static_assert(!isAlignmentValid<gp::Float32>(2u), "2 is too small for Float32.");
static_assert(!isAlignmentValid<gp::Float32>(12u), "12 is not a power of two.");

static_assert(isAlignedTo(0u, 16u), "0 is aligned to 16.");
static_assert(isAlignedTo(32u, 16u), "32 is aligned to 16.");
static_assert(!isAlignedTo(36u, 16u), "36 is not aligned to 16.");

static_assert(alignTo(0u, 16u) == 0u, "alignTo(0, 16) must be 0.");
static_assert(alignTo(1u, 16u) == 16u, "alignTo(1, 16) must be 16.");
static_assert(alignTo(16u, 16u) == 16u, "alignTo(16, 16) must be 16.");
static_assert(alignTo(17u, 16u) == 32u, "alignTo(17, 16) must be 32.");

static_assert(isStaticCastSafe<gp::UInt8>(255), "255 fits in UInt8.");
static_assert(!isStaticCastSafe<gp::UInt8>(-1), "-1 does not fit in UInt8.");
static_assert(!isStaticCastSafe<gp::UInt8>(256), "256 does not fit in UInt8.");
static_assert(isStaticCastSafe<gp::Int8>(127u), "127u fits in Int8.");
static_assert(!isStaticCastSafe<gp::Int8>(128u), "128u overflows Int8.");
static_assert(isStaticCastSafe<gp::UInt32>(SampleByteEnum::Ten), "Enum value 10 fits in UInt32.");
static_assert(safeStaticCast<gp::UInt8>(42) == 42u, "safeStaticCast constexpr check failed.");

static_assert(bitCast<gp::UInt32>(-0.0f) == constants::kSignBitF, "Sign bit constant mismatch for float.");
static_assert(bitCast<gp::UInt64>(-0.0) == constants::kSignBitD, "Sign bit constant mismatch for double.");

// Compile-time checks for SimdTraits
static_assert(std::is_same_v<SimdTraits<gp::Float32>::Real, gp::Float32>);
static_assert(std::is_same_v<SimdTraits<gp::Float32>::IntMaskLane, gp::UInt32>);
static_assert(std::is_same_v<SimdTraits<gp::Float32>::Matrix2x2, Matrix2x2F>);
static_assert(std::is_same_v<SimdTraits<gp::Float32>::Matrix4x4, Matrix4x4F>);
static_assert(std::is_same_v<SimdTraits<gp::Float64>::Real, gp::Float64>);
static_assert(std::is_same_v<SimdTraits<gp::Float64>::IntMaskLane, gp::UInt64>);
static_assert(std::is_same_v<SimdTraits<gp::Float64>::Matrix2x2, Matrix2x2D>);
static_assert(std::is_same_v<SimdTraits<gp::Float64>::Matrix4x4, Matrix4x4D>);

// Compile-time checks for SimdArg
static_assert(std::is_same_v<Arg<gp::Float32>, gp::Float32>);
static_assert(std::is_same_v<Arg<Mix4>, Mix4>);
static_assert(std::is_same_v<Arg<LargeNonSimdAggregate>, const LargeNonSimdAggregate&>);
static_assert(std::is_same_v<Matrix2x2FArg, Arg<Matrix2x2F>>);
static_assert(std::is_same_v<Matrix2x2DArg, Arg<Matrix2x2D>>);

}   // namespace

TEST(SimdFoundationTest, BackendFlagsAreMutuallyConsistent)
{
    const gp::UInt32 activeCount = static_cast<gp::UInt32>(kHasSSE2) + static_cast<gp::UInt32>(kHasNEON) +
                                   static_cast<gp::UInt32>(kHasWasm128) + static_cast<gp::UInt32>(kIsScalarFallback);
    EXPECT_EQ(activeCount, 1u);

    if (kHasSSE2)
    {
        EXPECT_EQ(kActiveBackend, Backend::SSE2);
    }
    else if (kHasNEON64)
    {
        EXPECT_EQ(kActiveBackend, Backend::NEON64);
    }
    else if (kHasNEON)
    {
        EXPECT_EQ(kActiveBackend, Backend::NEON32);
    }
    else if (kHasWasm128)
    {
        EXPECT_EQ(kActiveBackend, Backend::Wasm128);
    }
    else
    {
        EXPECT_EQ(kActiveBackend, Backend::Scalar);
    }
}

TEST(SimdFoundationTest, ConceptsMatchExpectedTypes)
{
    EXPECT_TRUE(gp::concepts::IsSimdVector<Vector4F>);
    EXPECT_TRUE(gp::concepts::IsSimdVector<Vector4D>);
    EXPECT_FALSE(gp::concepts::IsSimdVector<gp::Float32>);

    EXPECT_TRUE(gp::concepts::IsSimdQuat<QuatF>);
    EXPECT_TRUE(gp::concepts::IsSimdQuat<QuatD>);
    EXPECT_FALSE(gp::concepts::IsSimdQuat<gp::Float64>);

    EXPECT_TRUE(gp::concepts::IsSimdMask<Mask4F>);
    EXPECT_TRUE(gp::concepts::IsSimdMask<Mask4D>);
    EXPECT_TRUE(gp::concepts::IsSimdMask<Mask4I>);
    EXPECT_TRUE(gp::concepts::IsSimdMask<Mask4Q>);
    EXPECT_FALSE(gp::concepts::IsSimdMask<gp::UInt32>);

    EXPECT_TRUE(gp::concepts::IsSimdScalar<ScalarF>);
    EXPECT_TRUE(gp::concepts::IsSimdScalar<ScalarD>);
    EXPECT_FALSE(gp::concepts::IsSimdScalar<gp::Int32>);

    EXPECT_TRUE(gp::concepts::IsSimdTransform<VQF>);
    EXPECT_TRUE(gp::concepts::IsSimdTransform<VQSD>);
    EXPECT_TRUE(gp::concepts::IsSimdTransform<VQVF>);
    EXPECT_TRUE(gp::concepts::IsSimdTransform<VQMD>);
    EXPECT_FALSE(gp::concepts::IsSimdTransform<Matrix4x4F>);

    EXPECT_TRUE(gp::concepts::IsSimdMatrix<Matrix2x2F>);
    EXPECT_TRUE(gp::concepts::IsSimdMatrix<Matrix2x2D>);
    EXPECT_TRUE(gp::concepts::IsSimdMatrix<Matrix3x3F>);
    EXPECT_TRUE(gp::concepts::IsSimdMatrix<Matrix3x4D>);
    EXPECT_TRUE(gp::concepts::IsSimdMatrix<Matrix4x4F>);
    EXPECT_FALSE(gp::concepts::IsSimdMatrix<Vector4F>);

    EXPECT_TRUE(gp::concepts::IsPackedFloatVector<Float2F>);
    EXPECT_TRUE(gp::concepts::IsPackedFloatVector<Float3F>);
    EXPECT_TRUE(gp::concepts::IsPackedFloatVector<Float4F>);
    EXPECT_TRUE(gp::concepts::IsPackedFloatVector<Float2D>);
    EXPECT_TRUE(gp::concepts::IsPackedFloatVector<Float3D>);
    EXPECT_TRUE(gp::concepts::IsPackedFloatVector<Float4D>);
    EXPECT_FALSE(gp::concepts::IsPackedFloatVector<Vector4F>);
}

TEST(SimdFoundationTest, LaneEnumsAndPackedStorageTypes)
{
    EXPECT_EQ(std::to_underlying(Mix4::X), 0u);
    EXPECT_EQ(std::to_underlying(Mix4::W), 3u);
    EXPECT_EQ(std::to_underlying(Mix4::A), 4u);
    EXPECT_EQ(std::to_underlying(Mix4::D), 7u);

    EXPECT_EQ(std::to_underlying(Axis3::Z), 2u);
    EXPECT_EQ(std::to_underlying(Axis4::W), 3u);
    EXPECT_EQ(std::to_underlying(Component2::Y), 1u);
    EXPECT_EQ(std::to_underlying(Component3::Z), 2u);
    EXPECT_EQ(std::to_underlying(Component4::W), 3u);

    const Float3F a{ 1.0f, 2.0f, 3.0f };
    const Float3F b{ 1.0f, 2.0f, 3.0f };
    const Float3F c{ 1.0f, 2.0f, 4.0f };
    EXPECT_EQ(a, b);
    EXPECT_NE(a, c);
}

TEST(SimdFoundationTest, UnalignedAndAlignedLoadStoreRoundTrip)
{
    alignas(16) gp::UInt8 buffer[64]{};

    const Float4F src{ 1.25f, -2.5f, 3.75f, 4.5f };

    // Unaligned offset (+3 bytes)
    unalignedStore(src, buffer + 3);
    const Float4F unalignedOut = unalignedLoad<Float4F>(buffer + 3);
    EXPECT_FLOAT_EQ(unalignedOut.x, src.x);
    EXPECT_FLOAT_EQ(unalignedOut.y, src.y);
    EXPECT_FLOAT_EQ(unalignedOut.z, src.z);
    EXPECT_FLOAT_EQ(unalignedOut.w, src.w);

    // Aligned offset (0 bytes, 16-byte aligned)
    EXPECT_TRUE(isAlignedTo(buffer, 16u));
    EXPECT_FALSE(isAlignedTo(buffer + 3, 16u));

    gp::UInt8* const alignedPtr = alignTo(buffer + 3, 16u);
    EXPECT_EQ(alignedPtr, buffer + 16);
    EXPECT_TRUE(isAlignedTo(alignedPtr, 16u));

    alignedStore(src, alignedPtr);
    const Float4F alignedOut = alignedLoad<Float4F>(alignedPtr);
    EXPECT_EQ(alignedOut, src);
}

TEST(SimdFoundationTest, ConstantsMatchIeee754AndTrigIdentities)
{
    EXPECT_FLOAT_EQ(constants::kHalfPi<gp::Float32> * 2.0f, constants::kPi<gp::Float32>);
    EXPECT_DOUBLE_EQ(constants::kHalfPi<gp::Float64> * 2.0, constants::kPi<gp::Float64>);
    EXPECT_NEAR(constants::kTwoPi<gp::Float64> * constants::kOneDivTwoPi<gp::Float64>, 1.0, 1.0e-15);
    EXPECT_NEAR(180.0 * constants::kPiDivOneEighty<gp::Float64>, constants::kPi<gp::Float64>, 1.0e-15);
    EXPECT_NEAR(constants::kPi<gp::Float64> * constants::kOneEightyDivPi<gp::Float64>, 180.0, 1.0e-12);

    const gp::Float32 posInfF = bitCast<gp::Float32>(constants::kInfinityBitsF);
    const gp::Float32 qNanF = bitCast<gp::Float32>(constants::kQuietNaNBitsF);
    EXPECT_TRUE(std::isinf(posInfF));
    EXPECT_GT(posInfF, 0.0f);
    EXPECT_TRUE(gp::math::isNaN(qNanF));

    const gp::Float64 posInfD = bitCast<gp::Float64>(constants::kInfinityBitsD);
    const gp::Float64 qNanD = bitCast<gp::Float64>(constants::kQuietNaNBitsD);
    EXPECT_TRUE(std::isinf(posInfD));
    EXPECT_GT(posInfD, 0.0);
    EXPECT_TRUE(gp::math::isNaN(qNanD));

    const gp::Float32 negValF = -42.5f;
    const gp::Float32 absValF = bitCast<gp::Float32>(bitCast<gp::UInt32>(negValF) & constants::kAbsMaskF);
    EXPECT_FLOAT_EQ(absValF, 42.5f);

    const gp::Float64 negValD = -42.5;
    const gp::Float64 absValD = bitCast<gp::Float64>(bitCast<gp::UInt64>(negValD) & constants::kAbsMaskD);
    EXPECT_DOUBLE_EQ(absValD, 42.5);
}

}   // namespace gp::simd::tests
