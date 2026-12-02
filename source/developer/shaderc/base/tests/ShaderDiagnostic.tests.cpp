// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "ShaderDiagnostic.hpp"
#include <gtest/gtest.h>

namespace gp::shaderc::tests
{

TEST(ShaderDiagnosticTest, FormatWithFileLineColumnAndGlobalVariants)
{
    ShaderDiagnostic full{};
    full.severity = ShaderDiagnosticSeverity::Error;
    full.filePath = gp::String("/Engine/Shaders/GBuffer.hlsl");
    full.line = 42u;
    full.column = 17u;
    full.message = gp::String("undeclared identifier 'normalWS'");

    EXPECT_TRUE(full.isError());
    EXPECT_FALSE(full.isWarning());
    EXPECT_FALSE(full.isNote());
    EXPECT_EQ(
        full.format().view(),
        gp::StringView("/Engine/Shaders/GBuffer.hlsl(42,17): error: undeclared identifier 'normalWS'")
    );

    ShaderDiagnostic lineOnly{};
    lineOnly.severity = ShaderDiagnosticSeverity::Warning;
    lineOnly.filePath = gp::String("Test.hlsl");
    lineOnly.line = 8u;
    lineOnly.column = 0u;
    lineOnly.message = gp::String("truncation of vector");

    EXPECT_TRUE(lineOnly.isWarning());
    EXPECT_EQ(lineOnly.format().view(), gp::StringView("Test.hlsl(8): warning: truncation of vector"));

    ShaderDiagnostic globalNote{};
    globalNote.severity = ShaderDiagnosticSeverity::Note;
    globalNote.message = gp::String("compiling entry point 'mainPS'");

    EXPECT_TRUE(globalNote.isNote());
    EXPECT_EQ(globalNote.format().view(), gp::StringView("note: compiling entry point 'mainPS'"));
}

TEST(ShaderDiagnosticListTest, AddMergeFormatAllAndClearTrackCounts)
{
    ShaderDiagnosticList listA{};
    EXPECT_TRUE(listA.isEmpty());
    EXPECT_FALSE(listA.hasErrors());
    EXPECT_FALSE(listA.hasWarnings());

    listA.addWarning(gp::StringView("unused variable"), gp::StringView("A.hlsl"), 10u, 3u);
    listA.addNote(gp::StringView("expanded from macro"), gp::StringView("A.hlsl"), 2u, 1u);

    EXPECT_FALSE(listA.isEmpty());
    EXPECT_FALSE(listA.hasErrors());
    EXPECT_TRUE(listA.hasWarnings());
    EXPECT_EQ(listA.getErrorCount(), 0u);
    EXPECT_EQ(listA.getWarningCount(), 1u);
    EXPECT_EQ(listA.getTotalCount(), 2u);

    ShaderDiagnosticList listB{};
    listB.addError(gp::StringView("syntax error"), gp::StringView("B.hlsl"), 5u, 9u);

    listA.merge(listB);
    EXPECT_TRUE(listA.hasErrors());
    EXPECT_EQ(listA.getErrorCount(), 1u);
    EXPECT_EQ(listA.getWarningCount(), 1u);
    EXPECT_EQ(listA.getTotalCount(), 3u);

    const gp::String allFormatted = listA.formatAll();
    EXPECT_EQ(
        allFormatted.view(),
        gp::StringView(
            "A.hlsl(10,3): warning: unused variable\n" "A.hlsl(2,1): note: expanded from macro\n" "B.hlsl(5,9): error: syntax error"
        )
    );

    listA.clear();
    EXPECT_TRUE(listA.isEmpty());
    EXPECT_EQ(listA.getErrorCount(), 0u);
    EXPECT_EQ(listA.getWarningCount(), 0u);
    EXPECT_EQ(listA.getTotalCount(), 0u);
}

}   // namespace gp::shaderc::tests
