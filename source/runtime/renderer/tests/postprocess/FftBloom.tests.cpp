// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "postprocess/FftBloom.hpp"
#include "../support/RendererTestRHI.hpp"
#include "../support/ShaderProbe.hpp"
#include "../support/TestShaderCompiler.hpp"
#include "builder/RDGBuilder.hpp"
#include "execution/RDGHost.hpp"
#include "maths/base/Arithmetic.hpp"
#include "maths/simd/packing/PackVector4F.hpp"
#include "reflection/ShaderReflectionBridge.hpp"
#include "resources/RDGResourcePool.hpp"
#include "transfer/RDGCopyPasses.hpp"
#include <cmath>
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

constexpr gp::UInt32 kWidth = 40u;
constexpr gp::UInt32 kHeight = 24u;
constexpr gp::UInt32 kSizeX = 128u;   ///< Transform size `addFftBloomPasses` picks for `kWidth`.
constexpr gp::UInt32 kSizeY = 64u;    ///< Transform size `addFftBloomPasses` picks for `kHeight`.

/// @brief Compiles, registers and builds a pipeline for one entry point of `FftBloom.hlsl`.
[[nodiscard]] gp::rdg::RDGComputeShader makeShader(gp::rdg::RDGHost& host, const char* const entryPoint)
{
    gp::shaderc::ShaderCompileResult result{};
    if (!compileTestShaderResult(
            "postprocess/FftBloom.hlsl",
            entryPoint,
            gp::rhi::shader::ShaderFrequency::Compute,
            gp::shaderc::ShaderModel::SM_6_0,
            gp::StringView{},
            result
        ))
    {
        return gp::rdg::RDGComputeShader{};
    }
    gp::rdg::RDGShaderBindingTable bindings{};
    gp::shaderc::ShaderReflectionBridge::buildBindingTable(result.reflection, bindings);
    const gp::rdg::ShaderAssetHandle shader = host.getShaderRegistry().registerShader(
        gp::rhi::shader::ShaderFrequency::Compute,
        gp::ConstVectorView<gp::UInt8>(result.bytecode.data(), result.bytecode.size()),
        result.codeHash,
        bindings
    );
    return gp::rdg::RDGComputeShader{
        &host.getShaderRegistry(), &host.getPSOCache(), shader, host.getPSOCache().registerComputePipeline(shader)
    };
}

/// @brief The glare `kernelCS` draws, not normalized.
[[nodiscard]] gp::Float64 glare(const gp::Int32 dx, const gp::Int32 dy, const gp::Float64 wavelengthScale)
{
    const gp::Float64 distanceSquared = static_cast<gp::Float64>(dx * dx + dy * dy);
    const gp::Float64 core = 1.5 * wavelengthScale;
    const gp::Float64 radius = static_cast<gp::Float64>(gp::math::min(kSizeX - kWidth, kSizeY - kHeight));
    const gp::Float64 window = gp::math::max(1.0 - distanceSquared / (radius * radius), 0.0);
    return std::pow(core * core + distanceSquared, -1.5) * core * window * window;
}

}   // namespace

/// @brief The frequency domain bloom is the direct convolution of the image with the normalized glare.
TEST(FftBloomTest, MatchesADirectConvolution)
{
    ValidationRHIScope rhi{};
    if (!rhi.initialize(kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }
    gp::rdg::RDGHost host{};
    gp::rdg::RDGHostDesc hostDesc{};
    hostDesc.width = 32u;
    hostDesc.height = 32u;
    hostDesc.backBufferFormat = gp::rhi::PixelFormat::R8G8B8A8_UNorm;
    hostDesc.createViewport = false;
    ASSERT_TRUE(host.initialize(hostDesc));

    // Uneven content in every channel, with a very bright texel in a corner: a wrap around would show on the far side.
    gp::Vector<gp::Float32> image{};
    image.resize(static_cast<gp::USize>(kWidth) * kHeight * 4u, 0.0f);
    for (gp::UInt32 y = 0u; y < kHeight; ++y)
    {
        for (gp::UInt32 x = 0u; x < kWidth; ++x)
        {
            gp::Float32* const texel = image.data() + (static_cast<gp::USize>(y) * kWidth + x) * 4u;
            texel[0] = static_cast<gp::Float32>((x * 7u + y * 3u) % 11u) * 0.1f;
            texel[1] = static_cast<gp::Float32>((x * 5u + y * 13u) % 17u) * 0.05f;
            texel[2] = (x == 20u && y == 12u) ? 100.0f : 0.02f;
        }
    }
    image[0] = 500.0f;
    const gp::rhi::resource::TextureRef source =
        createShaderProbeTexture("FftImage", kWidth, kHeight, gp::rhi::PixelFormat::R32G32B32A32_Float, image);
    gp::rhi::command::CommandListImmediate& cmdList = gp::rhi::command::getImmediateCommandList();
    const gp::rhi::resource::TextureRef target = cmdList.createTexture(
        gp::rhi::resource::TextureCreateDesc::create2D(
            "FftReadback",
            static_cast<gp::Int32>(kWidth),
            static_cast<gp::Int32>(kHeight),
            gp::rhi::PixelFormat::R16G16B16A16_Float
        )
            .setFlags(gp::rhi::resource::TextureCreateFlags::ShaderResource)
            .setInitialState(gp::rhi::sync::ResourceAccess::CopySrc)
    );
    const gp::rhi::pipeline::SamplerStateRef sampler = gp::rhi::getDynamicRHI()->createSamplerState(
        gp::rhi::pipeline::SamplerStateDesc(
            gp::rhi::pipeline::SamplerFilter::Bilinear,
            gp::rhi::pipeline::SamplerAddressMode::Clamp,
            gp::rhi::pipeline::SamplerAddressMode::Clamp,
            gp::rhi::pipeline::SamplerAddressMode::Clamp
        )
    );
    ASSERT_TRUE(source.isValid() && target.isValid() && sampler.isValid());

    FftBloomInputs inputs{};
    inputs.width = kWidth;
    inputs.height = kHeight;
    inputs.sampler = sampler.get();
    inputs.kernelShader = makeShader(host, "kernelCS");
    inputs.spectrumShader = makeShader(host, "spectrumCS");
    inputs.resolveShader = makeShader(host, "resolveCS");
    CachedTexture kernel{};
    gp::UInt32 passCounts[2]{};
    for (gp::UInt32& passCount: passCounts)
    {
        gp::rdg::RDGBuilder& builder = host.beginFrame();
        inputs.image = builder.importExternalTexture(
            "FftImage",
            source.get(),
            gp::rhi::sync::ResourceAccess::SRVCompute,
            gp::rhi::sync::ResourceAccess::SRVCompute
        );
        const gp::rdg::RDGTextureHandle bloom = addFftBloomPasses(builder, kernel, inputs);
        ASSERT_TRUE(bloom.isValid());
        passCount = builder.getPassCount();
        const gp::rdg::RDGTextureHandle readback = builder.importExternalTexture(
            "FftReadback", target.get(), gp::rhi::sync::ResourceAccess::CopySrc, gp::rhi::sync::ResourceAccess::CopySrc
        );
        static_cast<void>(gp::rdg::addCopyTexturePass(builder, bloom, readback));
        ASSERT_TRUE(host.endFrame(nullptr, false));
    }
    EXPECT_EQ(passCounts[0], passCounts[1] + 3u) << "The glare must be transformed on the first frame only.";
    cmdList.blockUntilGPUIdle(true);

    gp::Vector<gp::Float32> result{};
    result.resize(static_cast<gp::USize>(kWidth) * kHeight * 4u, 0.0f);
    gp::rhi::resource::TextureLockArgs lockArgs{};
    lockArgs.texture = target.get();
    lockArgs.lockMode = gp::rhi::resource::ResourceLockMode::ReadOnly;
    const gp::rhi::resource::TextureLockResult locked = gp::rhi::getDynamicRHI()->lockTexture(cmdList, lockArgs);
    ASSERT_NE(locked.data, nullptr);
    for (gp::UInt32 y = 0u; y < kHeight; ++y)
    {
        const gp::UInt16* const row = reinterpret_cast<const gp::UInt16*>(
            static_cast<const gp::UInt8*>(locked.data) + static_cast<gp::USize>(y) * locked.stride
        );
        for (gp::UInt32 i = 0u; i < kWidth * 4u; ++i)
        {
            result[static_cast<gp::USize>(y) * kWidth * 4u + i] = gp::simd::detail::halfToFloat(row[i]);
        }
    }
    gp::rhi::getDynamicRHI()->unlockTexture(cmdList, lockArgs);

    constexpr gp::Float64 kWavelengthScale[3] = { 1.15, 1.0, 0.85 };
    gp::Float64 maxError = 0.0;
    for (gp::UInt32 channel = 0u; channel < 3u; ++channel)
    {
        gp::Float64 total = 0.0;
        for (gp::Int32 dy = -static_cast<gp::Int32>(kSizeY / 2u); dy < static_cast<gp::Int32>(kSizeY / 2u); ++dy)
        {
            for (gp::Int32 dx = -static_cast<gp::Int32>(kSizeX / 2u); dx < static_cast<gp::Int32>(kSizeX / 2u); ++dx)
            {
                total += glare(dx, dy, kWavelengthScale[channel]);
            }
        }
        for (gp::UInt32 y = 0u; y < kHeight; ++y)
        {
            for (gp::UInt32 x = 0u; x < kWidth; ++x)
            {
                gp::Float64 expected = 0.0;
                for (gp::UInt32 sy = 0u; sy < kHeight; ++sy)
                {
                    for (gp::UInt32 sx = 0u; sx < kWidth; ++sx)
                    {
                        expected += static_cast<gp::Float64>(image[(sy * kWidth + sx) * 4u + channel]) *
                                    glare(
                                        static_cast<gp::Int32>(x) - static_cast<gp::Int32>(sx),
                                        static_cast<gp::Int32>(y) - static_cast<gp::Int32>(sy),
                                        kWavelengthScale[channel]
                                    );
                    }
                }
                expected /= total;
                const gp::Float64 actual = static_cast<gp::Float64>(result[(y * kWidth + x) * 4u + channel]);
                maxError = gp::math::max(maxError, gp::math::abs(actual - expected) / (expected + 1e-3));
            }
        }
    }
    GTEST_LOG_(INFO) << "measured largest relative error " << maxError;
    EXPECT_LT(maxError, 0.005);
    host.shutdown();
}

}   // namespace gp::renderer::tests
