// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "ComputeTestBuffers.hpp"
#include "containers/arrays/Vector.hpp"        // IWYU pragma: keep
#include "containers/views/VectorView.hpp"     // IWYU pragma: keep
#include "maths/base/Arithmetic.hpp"
#include "maths/color/PixelFormatEnums.hpp"    // IWYU pragma: keep
#include "pipeline/ComputePipelineState.hpp"   // IWYU pragma: keep
#include "pipeline/SamplerState.hpp"           // IWYU pragma: keep
#include "resources/Texture.hpp"               // IWYU pragma: keep
#include "resources/TextureCreateDesc.hpp"
#include "shaders/ShaderParameters.hpp"

// Runs a shader-function probe: a compute shader that evaluates shared HLSL functions on a list of test cases.
//
// Probe binding contract (every probe follows it, and its entry point must read every binding it declares):
//   $Globals (binding 0)          `uint uCaseCount; uint3 uPad;`
//   binding 1                     `ByteAddressBuffer gCases`: `inputsPerCase` float4 per case (raw, so the same bytes
//                                 also feed functions that take a `ByteAddressBuffer`).
//   binding 2                     `RWStructuredBuffer<float4> gResults`: `resultsPerCase` float4 per case.
//   bindings 3 .. 3 + n - 1       The textures, in order.
//   binding 3 + n                 The sampler, when one is given.
// One thread runs one case (`[numthreads(64, 1, 1)]`).

namespace gp::renderer::tests
{

/// @brief Inputs of one probe dispatch.
struct ShaderProbeDesc
{
public:
    const char* path{ nullptr };                                   ///< Virtual path of the probe shader.
    gp::UInt32 caseCount{ 0u };                                    ///< Test cases (one thread each).
    gp::UInt32 inputsPerCase{ 0u };                                ///< float4 inputs per case.
    gp::UInt32 resultsPerCase{ 0u };                               ///< float4 results per case.
    gp::ConstVectorView<gp::rhi::resource::Texture*> textures{};   ///< Textures bound from binding 3.
    gp::rhi::pipeline::SamplerState* sampler{ nullptr };           ///< Sampler bound after the textures, or null.
};

/// @brief `$Globals` of every probe.
struct ShaderProbeParams
{
public:
    gp::UInt32 caseCount{ 0u };   ///< Cases in the dispatch.
    gp::UInt32 pad[3]{};          ///< Pads the block to 16 bytes.
};

static_assert(sizeof(ShaderProbeParams) == 16u);

/// @brief Runs a probe and reads its results back.
/// @param[in] desc Probe shader, case shape, and optional textures and sampler.
/// @param[in] inputs `caseCount * inputsPerCase * 4` floats.
/// @param[out] outResults Receives `caseCount * resultsPerCase * 4` floats.
/// @return True when the probe compiled, every resource was created, and the results were read back.
[[nodiscard]] inline bool runShaderProbe(
    const ShaderProbeDesc& desc, const gp::Vector<gp::Float32>& inputs, gp::Vector<gp::Float32>& outResults
)
{
    const gp::UInt32 inputBytes = desc.caseCount * desc.inputsPerCase * 16u;
    const gp::UInt32 resultCount = desc.caseCount * desc.resultsPerCase;
    if (desc.caseCount == 0u || inputs.size() * sizeof(gp::Float32) != inputBytes)
    {
        return false;
    }

    const gp::rhi::shader::ComputeShaderRef shader = createComputeTestShader(desc.path, "mainCS");
    if (!shader.isValid())
    {
        return false;
    }
    gp::rhi::DynamicRHI* const rhi = gp::rhi::getDynamicRHI();
    gp::rhi::command::CommandListImmediate& cmdList = gp::rhi::command::getImmediateCommandList();
    const gp::rhi::pipeline::ComputePipelineStateRef pso = rhi->createComputePipelineState(shader.get());

    const gp::rhi::sync::ResourceAccess kUav = gp::rhi::sync::ResourceAccess::UAVCompute;
    const gp::rhi::resource::BufferUsageFlags rawUsage = gp::rhi::resource::BufferUsageFlags::Static |
                                                         gp::rhi::resource::BufferUsageFlags::ByteAddressBuffer |
                                                         gp::rhi::resource::BufferUsageFlags::ShaderResource;
    gp::rhi::resource::BufferRef caseBuffer = cmdList.createBuffer(
        gp::rhi::resource::BufferCreateDesc::create("ProbeCases", inputBytes, 4u, rawUsage)
            .setInitialState(gp::rhi::sync::ResourceAccess::CopyDest)
    );
    const gp::rhi::resource::BufferRef resultBuffer =
        createComputeTestBuffer("ProbeResults", resultCount * 16u, 16u, nullptr, kUav);
    if (!pso.isValid() || !caseBuffer.isValid() || !resultBuffer.isValid())
    {
        return false;
    }
    void* const mapped =
        cmdList.lockBuffer(caseBuffer.get(), 0u, inputBytes, gp::rhi::resource::ResourceLockMode::WriteOnly);
    if (mapped == nullptr)
    {
        return false;
    }
    gp::memory::copyMemory(mapped, inputs.data(), inputBytes);
    cmdList.unlockBuffer(caseBuffer.get());
    const gp::rhi::sync::TransitionInfo toSrv(
        caseBuffer.get(), gp::rhi::sync::ResourceAccess::CopyDest, gp::rhi::sync::ResourceAccess::SRVCompute
    );
    cmdList.transition(gp::ConstVectorView<gp::rhi::sync::TransitionInfo>(&toSrv, 1u));

    const gp::rhi::view::ShaderResourceViewRef caseSrv = rhi->createShaderResourceView(
        cmdList,
        caseBuffer.get(),
        gp::rhi::view::ViewDesc::createBufferSRV().setType(gp::rhi::view::BufferViewType::Raw).asViewDesc()
    );
    const gp::rhi::view::UnorderedAccessViewRef resultUav = createComputeTestUav(resultBuffer.get(), 16u, resultCount);
    if (!caseSrv.isValid() || !resultUav.isValid())
    {
        return false;
    }

    ShaderProbeParams params{};
    params.caseCount = desc.caseCount;
    cmdList.setComputePipelineState(pso.get());
    gp::rhi::shader::BatchedShaderParameters& p = cmdList.getScratchShaderParameters();
    p.setShaderParameter(0u, 0u, sizeof(params), &params);
    p.setShaderResourceViewParameter(1u, caseSrv.get());
    p.setUAVParameter(2u, resultUav.get());
    const gp::UInt32 textureCount = static_cast<gp::UInt32>(desc.textures.size());
    for (gp::UInt32 i = 0u; i < textureCount; ++i)
    {
        p.setShaderTexture(3u + i, desc.textures[i]);
    }
    if (desc.sampler != nullptr)
    {
        p.setShaderSampler(3u + textureCount, desc.sampler);
    }
    cmdList.setBatchedShaderParameters(shader.get(), p);
    cmdList.dispatchComputeShader(gp::math::divideAndRoundUp(desc.caseCount, 64u), 1u, 1u);
    const gp::rhi::sync::TransitionInfo toRead(resultBuffer.get(), kUav, gp::rhi::sync::ResourceAccess::CopySrc);
    cmdList.transition(gp::ConstVectorView<gp::rhi::sync::TransitionInfo>(&toRead, 1u));
    cmdList.blockUntilGPUIdle(true);

    outResults.resize(static_cast<gp::USize>(resultCount) * 4u);
    return readComputeTestBuffer(resultBuffer.get(), outResults.data(), resultCount * 16u);
}

/// @brief Creates a sampled 2D texture from tightly packed texels, mip 0 first.
/// @param[in] name Debug name.
/// @param[in] width Mip-0 width in texels.
/// @param[in] height Mip-0 height in texels.
/// @param[in] format `R32_Float` or `R32G32B32A32_Float`.
/// @param[in] texels Every mip in order, each `max(width >> m, 1) * max(height >> m, 1)` texels (1 or 4 floats each).
/// @param[in] mipCount Mips stored in `texels`.
/// @return The texture in `SRVCompute`; invalid when creation failed or `texels` has the wrong size.
[[nodiscard]] inline gp::rhi::resource::TextureRef createShaderProbeTexture(
    const char* const name,
    const gp::UInt32 width,
    const gp::UInt32 height,
    const gp::rhi::PixelFormat format,
    const gp::Vector<gp::Float32>& texels,
    const gp::UInt32 mipCount = 1u
)
{
    const gp::UInt32 texelFloats = (format == gp::rhi::PixelFormat::R32G32B32A32_Float) ? 4u : 1u;
    gp::USize expectedFloats = 0u;
    for (gp::UInt32 mip = 0u; mip < mipCount; ++mip)
    {
        expectedFloats +=
            static_cast<gp::USize>(gp::math::max(width >> mip, 1u)) * gp::math::max(height >> mip, 1u) * texelFloats;
    }
    if (mipCount == 0u || texels.size() != expectedFloats)
    {
        return gp::rhi::resource::TextureRef{};
    }
    gp::rhi::command::CommandListImmediate& cmdList = gp::rhi::command::getImmediateCommandList();
    gp::rhi::resource::TextureRef texture = cmdList.createTexture(
        gp::rhi::resource::TextureCreateDesc::create2D(
            name, static_cast<gp::Int32>(width), static_cast<gp::Int32>(height), format
        )
            .setNumMips(static_cast<gp::UInt8>(mipCount))
            .setFlags(gp::rhi::resource::TextureCreateFlags::ShaderResource)
            .setInitialState(gp::rhi::sync::ResourceAccess::SRVCompute)
    );
    if (!texture.isValid())
    {
        return texture;
    }
    gp::USize offset = 0u;
    for (gp::UInt32 mip = 0u; mip < mipCount; ++mip)
    {
        gp::rhi::resource::UpdateTextureRegion2D region{};
        region.width = gp::math::max(width >> mip, 1u);
        region.height = gp::math::max(height >> mip, 1u);
        gp::rhi::getDynamicRHI()->updateTexture2D(
            cmdList,
            texture.get(),
            mip,
            region,
            region.width * texelFloats * static_cast<gp::UInt32>(sizeof(gp::Float32)),
            reinterpret_cast<const gp::UInt8*>(texels.data() + offset)
        );
        offset += static_cast<gp::USize>(region.width) * region.height * texelFloats;
    }
    return texture;
}

/// @brief Appends one float4 to a probe input or expectation list.
/// @param[in,out] values List to extend.
/// @param[in] x First component.
/// @param[in] y Second component.
/// @param[in] z Third component.
/// @param[in] w Fourth component.
inline void appendFloat4(
    gp::Vector<gp::Float32>& values,
    const gp::Float32 x,
    const gp::Float32 y = 0.0f,
    const gp::Float32 z = 0.0f,
    const gp::Float32 w = 0.0f
)
{
    values.pushBack(x);
    values.pushBack(y);
    values.pushBack(z);
    values.pushBack(w);
}

}   // namespace gp::renderer::tests
