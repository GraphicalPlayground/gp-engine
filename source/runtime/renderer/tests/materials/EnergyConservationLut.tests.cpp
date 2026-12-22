// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "materials/EnergyConservationLut.hpp"
#include "../support/EnergyLutTestBuilder.hpp"
#include "../support/RendererTestRHI.hpp"
#include "../support/ShaderProbe.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "device/DynamicRHI.hpp"
#include "pipeline/SamplerStateDesc.hpp"
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

/// @brief Closure types of `debug/FurnaceTest.hlsl` (`FURNACE_CLOSURE_*`).
enum class FurnaceClosure : UInt32
{
    MetalSpecular = 0u,
    DielectricDiffuse = 1u,
    DualSpecular = 2u,
    Anisotropic = 3u,
    ClearCoat = 4u,
    Sheen = 5u,
    ThinFilm = 6u,
    Glass = 7u,
    Count = 8u
};

/// @brief View angles (`N.V`) of the furnace sweep.
constexpr Float32 kFurnaceNoV[] = { 0.1f, 0.25f, 0.5f, 0.75f, 1.0f };

/// @brief Perceptual roughnesses of the furnace sweep.
constexpr Float32 kFurnaceRoughness[] = { 0.05f, 0.25f, 0.5f, 0.75f, 1.0f };

/// @brief Lowest energy a white closure may return (the done gate of the layered BSDF).
constexpr Float32 kMinFurnaceEnergy = 0.97f;

/// @brief Highest energy a white closure may return: `1` plus the furnace quadrature's own error.
constexpr Float32 kMaxFurnaceEnergy = 1.01f;

/// @brief Largest gap between the path tracers' sampled estimate and the MIS estimate of the same closure energy.
constexpr Float32 kMaxSampledEnergyError = 0.02f;

/// @brief Runs `debug/FurnaceTest.hlsl` on every closure x `N.V` x roughness case against `lut`.
/// @param[in] lut The built tables.
/// @param[out] outResults Receives one float4 per case, in `(closure, N.V, roughness)` order.
/// @return True when the probe ran.
[[nodiscard]] bool runFurnace(EnergyConservationLut& lut, gp::Vector<Float32>& outResults)
{
    gp::Vector<Float32> inputs{};
    for (UInt32 closure = 0u; closure < static_cast<UInt32>(FurnaceClosure::Count); ++closure)
    {
        for (const Float32 noV: kFurnaceNoV)
        {
            for (const Float32 roughness: kFurnaceRoughness)
            {
                inputs.pushBack(static_cast<Float32>(closure));
                inputs.pushBack(noV);
                inputs.pushBack(roughness);
                inputs.pushBack(0.0f);
            }
        }
    }
    const rhi::pipeline::SamplerStateRef linearClamp = rhi::getDynamicRHI()->createSamplerState(
        rhi::pipeline::SamplerStateDesc(
            rhi::pipeline::SamplerFilter::Bilinear,
            rhi::pipeline::SamplerAddressMode::Clamp,
            rhi::pipeline::SamplerAddressMode::Clamp,
            rhi::pipeline::SamplerAddressMode::Clamp
        )
    );
    rhi::resource::Texture* const textures[1] = { lut.getTexture() };
    ShaderProbeDesc desc{};
    desc.path = "debug/FurnaceTest.hlsl";
    desc.caseCount = static_cast<UInt32>(inputs.size() / 4u);
    desc.inputsPerCase = 1u;
    desc.resultsPerCase = 1u;
    desc.textures = gp::ConstVectorView<rhi::resource::Texture*>(textures, 1u);
    desc.sampler = linearClamp.get();
    return linearClamp.isValid() && runShaderProbe(desc, inputs, outResults);
}

}   // namespace

/// @brief The first frame records the build and marks the tables built; a later frame only imports them.
TEST(EnergyConservationLutTest, BuildsOnFirstFrameOnly)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(rhi::kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }
    EnergyLutTestBuilder lutBuilder{};
    EXPECT_FALSE(lutBuilder.getLut().isBuilt());
    ASSERT_TRUE(lutBuilder.build());
    EXPECT_TRUE(lutBuilder.getLut().isBuilt());
    ASSERT_NE(lutBuilder.getLut().getTexture(), nullptr);
    EXPECT_TRUE(lutBuilder.runFrame());
    EXPECT_TRUE(lutBuilder.getLut().isBuilt());

    lutBuilder.getLut().release();
    EXPECT_FALSE(lutBuilder.getLut().isBuilt());
    EXPECT_EQ(lutBuilder.getLut().getTexture(), nullptr);
}

/// @brief White furnace: every closure of a white layered stack returns its incoming energy, within `[0.97, 1.01]`,
///        at every view angle and roughness; the baked glass table matches a finer re-integration as closely, and the
///        path tracers' lobe sampler re-estimates the same energy.
TEST(EnergyConservationLutTest, WhiteFurnaceConservesEnergyForEveryClosure)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(rhi::kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }
    EnergyLutTestBuilder lutBuilder{};
    ASSERT_TRUE(lutBuilder.build());
    gp::Vector<Float32> results{};
    ASSERT_TRUE(runFurnace(lutBuilder.getLut(), results));

    constexpr UInt32 kNoVCount = sizeof(kFurnaceNoV) / sizeof(kFurnaceNoV[0]);
    constexpr UInt32 kRoughnessCount = sizeof(kFurnaceRoughness) / sizeof(kFurnaceRoughness[0]);
    UInt32 caseIndex = 0u;
    for (UInt32 closure = 0u; closure < static_cast<UInt32>(FurnaceClosure::Count); ++closure)
    {
        for (UInt32 v = 0u; v < kNoVCount; ++v)
        {
            for (UInt32 r = 0u; r < kRoughnessCount; ++r, ++caseIndex)
            {
                const Float32* const energy = results.data() + static_cast<USize>(caseIndex) * 4u;
                // Glass rows hold the entering and exiting ratios in x, y; every other row is rgb energy.
                const UInt32 channelCount = (closure == static_cast<UInt32>(FurnaceClosure::Glass)) ? 2u : 3u;
                for (UInt32 c = 0u; c < channelCount; ++c)
                {
                    EXPECT_GE(energy[c], kMinFurnaceEnergy) << "closure " << closure << " NoV " << kFurnaceNoV[v]
                                                            << " roughness " << kFurnaceRoughness[r] << " ch " << c;
                    EXPECT_LE(energy[c], kMaxFurnaceEnergy) << "closure " << closure << " NoV " << kFurnaceNoV[v]
                                                            << " roughness " << kFurnaceRoughness[r] << " ch " << c;
                }
                // The lobe sampler and its pdf (`sampleMaterialLayers`) integrate the same stack to the same energy.
                if (closure != static_cast<UInt32>(FurnaceClosure::Glass))
                {
                    EXPECT_NEAR(energy[3], energy[1], kMaxSampledEnergyError)
                        << "sampled, closure " << closure << " NoV " << kFurnaceNoV[v] << " roughness "
                        << kFurnaceRoughness[r];
                }
            }
        }
    }
}

}   // namespace gp::renderer::tests
