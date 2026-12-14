// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "shaders/RDGShaderParameterMacros.hpp"
#include <gtest/gtest.h>

namespace gp::rdg::tests
{

namespace
{

/// @brief Loose globals block mirrored by `GP_CONSTANTS`.
struct CullGlobals
{
    gp::Float32 viewProj[16];
    gp::UInt32 drawCount;
};

GP_BEGIN_SHADER_PARAMS(EveryKindParams)
GP_CONSTANTS(CullGlobals, globals)
GP_TEXTURE(gHZB)
GP_SAMPLER(gPointClampSampler)
GP_SRV_BUFFER(gInstanceBounds)
GP_SRV_TEXTURE(gSceneColorMip)
GP_UAV_BUFFER(gIndirectArgs)
GP_UAV_TEXTURE(gOutput)
GP_END_SHADER_PARAMS()

GP_BEGIN_SHADER_PARAMS(SingleUavParams)
GP_UAV_BUFFER(gCounter)
GP_END_SHADER_PARAMS()

}   // namespace

static_assert(IsShaderParameterStruct<EveryKindParams>);
static_assert(IsShaderParameterStruct<SingleUavParams>);
static_assert(EveryKindParams::kShaderParameterCount == 7u);
static_assert(SingleUavParams::kShaderParameterCount == 1u);
static_assert(sizeof(SingleUavParams) == sizeof(RDGUAVHandle), "The DSL adds no per-instance storage.");

TEST(RDGShaderParameterMacrosTest, TableListsEveryMemberInDeclarationOrder)
{
    const RDGShaderParameterTable table = EveryKindParams::getShaderParameterTable();

    ASSERT_EQ(table.size(), 7u);
    EXPECT_STREQ(table[0].name, "globals");
    EXPECT_STREQ(table[1].name, "gHZB");
    EXPECT_STREQ(table[2].name, "gPointClampSampler");
    EXPECT_STREQ(table[3].name, "gInstanceBounds");
    EXPECT_STREQ(table[4].name, "gSceneColorMip");
    EXPECT_STREQ(table[5].name, "gIndirectArgs");
    EXPECT_STREQ(table[6].name, "gOutput");
}

TEST(RDGShaderParameterMacrosTest, EachMacroRecordsItsKind)
{
    const RDGShaderParameterTable table = EveryKindParams::getShaderParameterTable();

    ASSERT_EQ(table.size(), 7u);
    EXPECT_EQ(table[0].kind, RDGShaderParameterKind::Constants);
    EXPECT_EQ(table[1].kind, RDGShaderParameterKind::Texture);
    EXPECT_EQ(table[2].kind, RDGShaderParameterKind::Sampler);
    EXPECT_EQ(table[3].kind, RDGShaderParameterKind::BufferSRV);
    EXPECT_EQ(table[4].kind, RDGShaderParameterKind::TextureSRV);
    EXPECT_EQ(table[5].kind, RDGShaderParameterKind::BufferUAV);
    EXPECT_EQ(table[6].kind, RDGShaderParameterKind::TextureUAV);
}

TEST(RDGShaderParameterMacrosTest, ResourcesHashTheirNameAndConstantsHashTheGlobalsBlock)
{
    const RDGShaderParameterTable table = EveryKindParams::getShaderParameterTable();

    ASSERT_EQ(table.size(), 7u);
    EXPECT_EQ(table[0].nameHash, hashShaderParameterName(kShaderGlobalConstantsName));
    EXPECT_EQ(table[1].nameHash, hashShaderParameterName("gHZB"));
    EXPECT_EQ(table[3].nameHash, hashShaderParameterName("gInstanceBounds"));
    EXPECT_EQ(table[6].nameHash, hashShaderParameterName("gOutput"));
}

TEST(RDGShaderParameterMacrosTest, OffsetsAndSizesAddressTheFields)
{
    EveryKindParams params{};
    params.globals.drawCount = 42u;
    params.gIndirectArgs = RDGUAVHandle::make(5u, 3u);
    const gp::UInt8* const base = reinterpret_cast<const gp::UInt8*>(&params);
    const RDGShaderParameterTable table = EveryKindParams::getShaderParameterTable();

    ASSERT_EQ(table.size(), 7u);
    EXPECT_EQ(table[0].size, sizeof(CullGlobals));
    EXPECT_EQ(base + table[0].offset, reinterpret_cast<const gp::UInt8*>(&params.globals));
    EXPECT_EQ(table[2].size, sizeof(rhi::pipeline::SamplerState*));
    EXPECT_EQ(table[5].size, sizeof(RDGUAVHandle));
    EXPECT_EQ(base + table[5].offset, reinterpret_cast<const gp::UInt8*>(&params.gIndirectArgs));
    EXPECT_EQ(base + table[6].offset, reinterpret_cast<const gp::UInt8*>(&params.gOutput));
}

TEST(RDGShaderParameterMacrosTest, FieldsAreValueInitialized)
{
    const EveryKindParams params{};

    EXPECT_FALSE(params.gHZB.isValid());
    EXPECT_EQ(params.gPointClampSampler, nullptr);
    EXPECT_FALSE(params.gInstanceBounds.isValid());
    EXPECT_FALSE(params.gOutput.isValid());
    EXPECT_EQ(params.globals.drawCount, 0u);
}

TEST(RDGShaderParameterMacrosTest, TableIsTheSameStorageOnEveryCall)
{
    EXPECT_EQ(EveryKindParams::getShaderParameterTable().data(), EveryKindParams::getShaderParameterTable().data());
    EXPECT_EQ(SingleUavParams::getShaderParameterTable().size(), 1u);
}

}   // namespace gp::rdg::tests
