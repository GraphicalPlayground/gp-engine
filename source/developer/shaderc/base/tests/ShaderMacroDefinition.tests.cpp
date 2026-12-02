// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "ShaderMacroDefinition.hpp"
#include "hashing/Sha256.hpp"
#include <gtest/gtest.h>

namespace gp::shaderc::tests
{

TEST(ShaderMacroDefinitionTest, FormatAsDefineStringHandlesValuedAndValuelessMacros)
{
    const ShaderMacroDefinition valued(gp::StringView("USE_SHADOWS"), gp::StringView("1"));
    EXPECT_EQ(valued.formatAsDefineString().view(), gp::StringView("USE_SHADOWS=1"));

    const ShaderMacroDefinition valueless(gp::StringView("ENABLE_DEBUG"), gp::StringView{});
    EXPECT_EQ(valueless.formatAsDefineString().view(), gp::StringView("ENABLE_DEBUG"));
}

TEST(ShaderMacroSetTest, DefineOverwriteUndefineAndLookup)
{
    ShaderMacroSet macros{};
    EXPECT_TRUE(macros.isEmpty());
    EXPECT_EQ(macros.getCount(), 0u);

    macros.define(gp::StringView("USE_NORMAL_MAP"), gp::StringView("1"));
    macros.defineInt(gp::StringView("MSAA_SAMPLES"), 4);
    macros.defineBool(gp::StringView("USE_IBL"), false);
    macros.define(gp::StringView(""), gp::StringView("ignored"));

    EXPECT_FALSE(macros.isEmpty());
    EXPECT_EQ(macros.getCount(), 3u);
    EXPECT_TRUE(macros.contains(gp::StringView("USE_NORMAL_MAP")));
    EXPECT_TRUE(macros.contains(gp::StringView("MSAA_SAMPLES")));
    EXPECT_TRUE(macros.contains(gp::StringView("USE_IBL")));
    EXPECT_FALSE(macros.contains(gp::StringView("MISSING")));

    gp::StringView value{};
    ASSERT_TRUE(macros.findValue(gp::StringView("MSAA_SAMPLES"), value));
    EXPECT_EQ(value, gp::StringView("4"));

    ASSERT_TRUE(macros.findValue(gp::StringView("USE_IBL"), value));
    EXPECT_EQ(value, gp::StringView("0"));

    // Overwrite existing macro in place
    macros.defineInt(gp::StringView("MSAA_SAMPLES"), -2);
    EXPECT_EQ(macros.getCount(), 3u);
    ASSERT_TRUE(macros.findValue(gp::StringView("MSAA_SAMPLES"), value));
    EXPECT_EQ(value, gp::StringView("-2"));

    // Undefine existing and missing macros
    EXPECT_TRUE(macros.undefine(gp::StringView("USE_IBL")));
    EXPECT_FALSE(macros.undefine(gp::StringView("USE_IBL")));
    EXPECT_EQ(macros.getCount(), 2u);

    macros.clear();
    EXPECT_TRUE(macros.isEmpty());
}

TEST(ShaderMacroSetTest, SortAndHashAreOrderIndependent)
{
    ShaderMacroSet setA{};
    setA.define(gp::StringView("Z_MACRO"), gp::StringView("10"));
    setA.define(gp::StringView("A_MACRO"), gp::StringView("1"));
    setA.define(gp::StringView("M_MACRO"), gp::StringView("2"));

    ShaderMacroSet setB{};
    setB.define(gp::StringView("A_MACRO"), gp::StringView("1"));
    setB.define(gp::StringView("M_MACRO"), gp::StringView("2"));
    setB.define(gp::StringView("Z_MACRO"), gp::StringView("10"));

    EXPECT_EQ(setA, setB);

    gp::hashing::Sha256 hasherA{};
    setA.hashInto(hasherA);
    const gp::hashing::Hash256 digestA = hasherA.finalize();

    gp::hashing::Sha256 hasherB{};
    setB.hashInto(hasherB);
    const gp::hashing::Hash256 digestB = hasherB.finalize();

    EXPECT_EQ(digestA, digestB);

    setA.sortAndDeduplicate();
    ASSERT_EQ(setA.getCount(), 3u);
    EXPECT_EQ(setA.getMacros()[0u].name.view(), gp::StringView("A_MACRO"));
    EXPECT_EQ(setA.getMacros()[1u].name.view(), gp::StringView("M_MACRO"));
    EXPECT_EQ(setA.getMacros()[2u].name.view(), gp::StringView("Z_MACRO"));
}

TEST(ShaderMacroSetTest, DifferentMacroValuesProduceDifferentHashes)
{
    ShaderMacroSet setA{};
    setA.define(gp::StringView("QUALITY"), gp::StringView("1"));

    ShaderMacroSet setB{};
    setB.define(gp::StringView("QUALITY"), gp::StringView("2"));

    EXPECT_FALSE(setA == setB);

    gp::hashing::Sha256 hasherA{};
    setA.hashInto(hasherA);

    gp::hashing::Sha256 hasherB{};
    setB.hashInto(hasherB);

    EXPECT_NE(hasherA.finalize(), hasherB.finalize());
}

}   // namespace gp::shaderc::tests
