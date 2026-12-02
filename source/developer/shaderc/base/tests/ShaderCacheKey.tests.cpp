// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "ShaderCacheKey.hpp"
#include "ShaderCTypes.hpp"
#include "ShaderMacroDefinition.hpp"
#include <gtest/gtest.h>

namespace gp::shaderc::tests
{

TEST(ShaderCacheKeyTest, DefaultKeyIsZeroAndInvalid)
{
    const ShaderCacheKey key{};
    EXPECT_TRUE(key.isZero());
    EXPECT_FALSE(key.isValid());
    EXPECT_EQ(key.toHexString().size(), 64u);
}

TEST(ShaderCacheKeyTest, HexRoundTripAndInvalidInputRejection)
{
    ShaderCacheKeyBuilder builder{};
    builder.appendString(gp::StringView("/Engine/Shaders/Lighting.hlsl"));
    builder.appendUInt32(1u);
    const ShaderCacheKey key = builder.finalize();

    EXPECT_TRUE(key.isValid());
    EXPECT_NE(key.foldTo64(), 0ULL);
    EXPECT_TRUE(key.foldTo128().isValid());

    const gp::String hexLower = key.toHexString(false);
    const gp::String hexUpper = key.toHexString(true);
    EXPECT_EQ(hexLower.size(), 64u);
    EXPECT_EQ(hexUpper.size(), 64u);

    ShaderCacheKey parsedLower{};
    ASSERT_TRUE(ShaderCacheKey::tryParseHex(hexLower.view(), parsedLower));
    EXPECT_EQ(parsedLower, key);

    ShaderCacheKey parsedUpper{};
    ASSERT_TRUE(ShaderCacheKey::tryParseHex(hexUpper.view(), parsedUpper));
    EXPECT_EQ(parsedUpper, key);

    ShaderCacheKey invalidOut{};
    EXPECT_FALSE(ShaderCacheKey::tryParseHex(gp::StringView("short"), invalidOut));
    EXPECT_FALSE(
        ShaderCacheKey::tryParseHex(
            gp::StringView("zzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzz"), invalidOut
        )
    );
}

TEST(ShaderCacheKeyBuilderTest, LengthPrefixedFramingPreventsBoundaryCollisions)
{
    ShaderCacheKeyBuilder builderA{};
    builderA.appendString(gp::StringView("ab"));
    builderA.appendString(gp::StringView("c"));
    const ShaderCacheKey keyA = builderA.finalize();

    ShaderCacheKeyBuilder builderB{};
    builderB.appendString(gp::StringView("a"));
    builderB.appendString(gp::StringView("bc"));
    const ShaderCacheKey keyB = builderB.finalize();

    EXPECT_NE(keyA, keyB);
}

TEST(ShaderCacheKeyBuilderTest, ResetAndMacroOrderIndependenceProduceIdenticalKeys)
{
    ShaderMacroSet macrosA{};
    macrosA.define(gp::StringView("B"), gp::StringView("2"));
    macrosA.define(gp::StringView("A"), gp::StringView("1"));

    ShaderMacroSet macrosB{};
    macrosB.define(gp::StringView("A"), gp::StringView("1"));
    macrosB.define(gp::StringView("B"), gp::StringView("2"));

    ShaderSourceDependency dep{};
    dep.virtualPath = gp::String("/Engine/Shaders/Common.hlsli");
    dep.contentHash = gp::hashing::Hash256(1ULL, 2ULL, 3ULL, 4ULL);

    ShaderCacheKeyBuilder builder{};
    builder.appendString(gp::StringView("mainVS"));
    builder.appendMacroSet(macrosA);
    builder.appendDependency(dep);
    const ShaderCacheKey keyA = builder.finalize();

    builder.reset();
    builder.appendString(gp::StringView("mainVS"));
    builder.appendMacroSet(macrosB);
    builder.appendDependency(dep);
    const ShaderCacheKey keyB = builder.finalize();

    EXPECT_EQ(keyA, keyB);
}

}   // namespace gp::shaderc::tests
