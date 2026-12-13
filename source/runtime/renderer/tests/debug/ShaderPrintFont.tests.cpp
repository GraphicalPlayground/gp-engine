// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "debug/ShaderPrintFont.hpp"
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

TEST(ShaderPrintFontTest, GlyphIndexCoversPrintableAsciiAndFoldsLowercase)
{
    EXPECT_EQ(getShaderPrintGlyphIndex(' '), 0u);
    EXPECT_EQ(getShaderPrintGlyphIndex('0'), 16u);
    EXPECT_EQ(getShaderPrintGlyphIndex('A'), 33u);
    EXPECT_EQ(getShaderPrintGlyphIndex('a'), 33u);
    EXPECT_EQ(getShaderPrintGlyphIndex('z'), getShaderPrintGlyphIndex('Z'));
    EXPECT_EQ(getShaderPrintGlyphIndex('_'), kShaderPrintCharacterCount - 1u);
}

TEST(ShaderPrintFontTest, GlyphIndexMapsCharactersOutsideTheFontToQuestionMark)
{
    const gp::UInt32 questionMark = getShaderPrintGlyphIndex('?');

    EXPECT_EQ(questionMark, 31u);
    EXPECT_EQ(getShaderPrintGlyphIndex(0u), questionMark);
    EXPECT_EQ(getShaderPrintGlyphIndex('~'), questionMark);
    EXPECT_EQ(getShaderPrintGlyphIndex('`'), questionMark);
    EXPECT_EQ(getShaderPrintGlyphIndex(1000u), questionMark);
}

TEST(ShaderPrintFontTest, GlyphColumnReturnsTheBitmapColumns)
{
    // '1': a full-height stem in the middle column, with a serif at the top left.
    EXPECT_EQ(getShaderPrintGlyphColumn('1', 2u), 0x7Fu);
    EXPECT_EQ(getShaderPrintGlyphColumn('1', 1u), 0x42u);
    // Space is blank; '_' lights only the bottom row.
    for (gp::UInt32 column = 0u; column < kShaderPrintGlyphColumns; ++column)
    {
        EXPECT_EQ(getShaderPrintGlyphColumn(' ', column), 0u);
        EXPECT_EQ(getShaderPrintGlyphColumn('_', column), 1u << (kShaderPrintGlyphRows - 1u));
        EXPECT_EQ(getShaderPrintGlyphColumn('q', column), getShaderPrintGlyphColumn('Q', column));
    }
    EXPECT_EQ(getShaderPrintGlyphColumn('1', kShaderPrintGlyphColumns), 0u);
}

TEST(ShaderPrintFontTest, EveryGlyphFitsSevenRows)
{
    for (gp::UInt32 character = kShaderPrintFirstCharacter;
         character < kShaderPrintFirstCharacter + kShaderPrintCharacterCount;
         ++character)
    {
        for (gp::UInt32 column = 0u; column < kShaderPrintGlyphColumns; ++column)
        {
            EXPECT_EQ(getShaderPrintGlyphColumn(character, column) >> kShaderPrintGlyphRows, 0u)
                << "character " << character << " column " << column;
        }
    }
}

TEST(ShaderPrintFontTest, PackPlacesGlyphColumnsByteByByte)
{
    gp::UInt32 words[kShaderPrintFontWords];
    for (gp::UInt32& word: words)
    {
        word = 0xFFFFFFFFu;
    }

    packShaderPrintFont(words);

    for (gp::UInt32 glyph = 0u; glyph < kShaderPrintCharacterCount; ++glyph)
    {
        for (gp::UInt32 column = 0u; column < kShaderPrintGlyphColumns; ++column)
        {
            const gp::UInt32 index = glyph * kShaderPrintGlyphColumns + column;
            const gp::UInt32 packed = (words[index / 4u] >> (8u * (index % 4u))) & 0xFFu;
            ASSERT_EQ(packed, getShaderPrintGlyphColumn(kShaderPrintFirstCharacter + glyph, column))
                << "glyph " << glyph << " column " << column;
        }
    }
}

}   // namespace gp::renderer::tests
