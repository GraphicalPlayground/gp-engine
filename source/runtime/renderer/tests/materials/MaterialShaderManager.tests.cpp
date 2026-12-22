// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "materials/MaterialShaderManager.hpp"
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

/// @brief Builds a one-parameter material shader keyed by `shaderHash`.
MaterialShaderDesc makeShaderDesc(const UInt64 shaderHash)
{
    MaterialShaderDesc desc{};
    desc.key.shaderHash = shaderHash;
    desc.key.parameterVectorCount = 1u;
    desc.key.textureParameterCount = 1u;
    desc.hlsl = gp::String("void evaluateMaterialPixel() {}");
    desc.parameters.pushBack(
        MaterialShaderParameter{ gp::String("Roughness"), MaterialShaderParameterType::Scalar, 0u }
    );
    desc.parameters.pushBack(
        MaterialShaderParameter{
          gp::String("Normal"), MaterialShaderParameterType::Texture, 0u, FallbackTexture::FlatNormal }
    );
    return desc;
}

}   // namespace

TEST(MaterialShaderManagerTest, SameShaderHashSharesOneParent)
{
    MaterialShaderManager manager{};

    const MaterialShaderId first = manager.registerShader(makeShaderDesc(0x1234u));
    const MaterialShaderId again = manager.registerShader(makeShaderDesc(0x1234u));
    const MaterialShaderId other = manager.registerShader(makeShaderDesc(0x5678u));

    EXPECT_NE(first, kInvalidMaterialShaderId);
    EXPECT_EQ(first, again);
    EXPECT_NE(first, other);
    EXPECT_EQ(manager.getShaderCount(), 2u);
}

TEST(MaterialShaderManagerTest, RejectsShaderWithoutHlsl)
{
    MaterialShaderManager manager{};
    MaterialShaderDesc desc = makeShaderDesc(0x1234u);
    desc.hlsl = gp::String();

    EXPECT_EQ(manager.registerShader(desc), kInvalidMaterialShaderId);
    EXPECT_EQ(manager.getShaderCount(), 0u);
}

TEST(MaterialShaderManagerTest, CompilesPendingShadersInOrderAndExposesReadyOnes)
{
    MaterialShaderManager manager{};
    const MaterialShaderId first = manager.registerShader(makeShaderDesc(0x1u));
    const MaterialShaderId second = manager.registerShader(makeShaderDesc(0x2u));
    MaterialShaderStages compiled{};
    compiled.shade.index = 7u;
    compiled.shade.generation = 1u;
    compiled.rasterVS.index = 8u;
    compiled.rasterVS.generation = 1u;

    EXPECT_EQ(manager.getState(first), MaterialShaderState::Pending);
    EXPECT_FALSE(manager.getShader(first).isValid());
    EXPECT_EQ(manager.getStages(first), nullptr);
    EXPECT_EQ(manager.getNextPendingShader(), first);

    manager.setCompiled(first, compiled);
    EXPECT_EQ(manager.getState(first), MaterialShaderState::Ready);
    EXPECT_EQ(manager.getShader(first).index, 7u);
    ASSERT_NE(manager.getStages(first), nullptr);
    EXPECT_EQ(manager.getStages(first)->rasterVS.index, 8u);
    EXPECT_EQ(manager.getNextPendingShader(), second);

    manager.setFailed(second);
    EXPECT_EQ(manager.getState(second), MaterialShaderState::Failed);
    EXPECT_FALSE(manager.getShader(second).isValid());
    EXPECT_EQ(manager.getStages(second), nullptr);
    EXPECT_EQ(manager.getNextPendingShader(), kInvalidMaterialShaderId);
}

TEST(MaterialShaderManagerTest, SwitchHasOneCasePerReadyShaderAndGoesStaleWithTheSet)
{
    MaterialShaderManager manager{};
    EXPECT_FALSE(manager.isSwitchStale());
    const MaterialShaderId first = manager.registerShader(makeShaderDesc(0x1234u));
    const MaterialShaderId failed = manager.registerShader(makeShaderDesc(0x5678u));
    const MaterialShaderId last = manager.registerShader(makeShaderDesc(0x9abcu));

    manager.setCompiled(first, MaterialShaderStages{});
    EXPECT_FALSE(manager.isSwitchStale()) << "The host must not rebuild the switch while shaders are still pending.";
    EXPECT_EQ(manager.getSwitchState(), MaterialShaderState::Pending);
    manager.setFailed(failed);
    manager.setCompiled(last, MaterialShaderStages{});
    ASSERT_TRUE(manager.isSwitchStale());

    gp::String hlsl{};
    const gp::UInt64 hash = manager.buildSwitchHlsl(hlsl);
    const gp::StringView text = hlsl.view();
    EXPECT_NE(text.find("#define GP_MATERIAL_SYMBOL(name) name##_0000000000001234"), gp::StringView::npos);
    EXPECT_NE(text.find("#include \"/Engine/Generated/Material_0000000000001234.hlsli\""), gp::StringView::npos);
    EXPECT_NE(text.find("case 1u:\n        evaluateMaterialPixel_0000000000001234("), gp::StringView::npos);
    EXPECT_NE(text.find("case 3u:\n        evaluateMaterialPixel_0000000000009abc("), gp::StringView::npos);
    EXPECT_EQ(text.find("5678"), gp::StringView::npos) << "A shader that failed to compile must stay on the uber path.";
    gp::String again{};
    EXPECT_EQ(manager.buildSwitchHlsl(again), hash);
    EXPECT_EQ(again, hlsl);

    MaterialSwitchStages stages{};
    stages.cardCapturePS = rdg::ShaderAssetHandle{ 7u, 1u };
    manager.setSwitchCompiled(stages);
    EXPECT_FALSE(manager.isSwitchStale());
    EXPECT_EQ(manager.getSwitchState(), MaterialShaderState::Ready);

    // A new shader: the old programs stay usable, also when the rebuild fails.
    const MaterialShaderId added = manager.registerShader(makeShaderDesc(0xdef0u));
    manager.setCompiled(added, MaterialShaderStages{});
    EXPECT_TRUE(manager.isSwitchStale());
    EXPECT_NE(manager.buildSwitchHlsl(again), hash);
    manager.setSwitchFailed();
    EXPECT_FALSE(manager.isSwitchStale()) << "A failed build must not be retried every frame.";
    EXPECT_EQ(manager.getSwitchState(), MaterialShaderState::Failed);
    EXPECT_EQ(manager.getSwitchStages().cardCapturePS, stages.cardCapturePS);
}

TEST(MaterialShaderManagerTest, OnlyMaskedOrWpoShadersNeedCompiledRaster)
{
    rendercore::MaterialPermutationKey key{};
    EXPECT_FALSE(needsCompiledRaster(key));
    key.flags = rendercore::MaterialPermutationFlags::TwoSided;
    EXPECT_FALSE(needsCompiledRaster(key));
    key.flags = rendercore::MaterialPermutationFlags::Masked;
    EXPECT_TRUE(needsCompiledRaster(key));
    key.flags = rendercore::MaterialPermutationFlags::WorldPositionOffset;
    EXPECT_TRUE(needsCompiledRaster(key));
}

TEST(MaterialShaderManagerTest, FindsParametersByNameAndRejectsUnknownIds)
{
    MaterialShaderManager manager{};
    const MaterialShaderId id = manager.registerShader(makeShaderDesc(0x1u));

    const MaterialShaderParameter* const normal = manager.findParameter(id, "Normal");
    ASSERT_NE(normal, nullptr);
    EXPECT_EQ(normal->type, MaterialShaderParameterType::Texture);
    EXPECT_EQ(normal->fallback, FallbackTexture::FlatNormal);
    EXPECT_EQ(manager.findParameter(id, "Missing"), nullptr);

    EXPECT_EQ(manager.getDesc(kInvalidMaterialShaderId), nullptr);
    EXPECT_EQ(manager.getDesc(99u), nullptr);
    EXPECT_EQ(manager.getState(99u), MaterialShaderState::Failed);
}

}   // namespace gp::renderer::tests
