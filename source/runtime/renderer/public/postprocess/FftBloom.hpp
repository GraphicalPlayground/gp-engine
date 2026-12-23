// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "core/RDGHandle.hpp"
#include "CoreMinimal.hpp"
#include "dispatch/RDGComputePass.hpp"
#include "postprocess/CachedTexture.hpp"
#include "Renderer.hpp"

namespace gp::rdg
{
class RDGBuilder;
}   // namespace gp::rdg

namespace gp::renderer
{

/// @brief Largest image `addFftBloomPasses` accepts per axis: half the longest line `GpuFft.hlsli` transforms, so the
///        glare of one edge never wraps around onto the other.
inline constexpr gp::UInt32 kFftBloomMaxImageSize = 512u;

/// @brief Inputs of `addFftBloomPasses`.
struct FftBloomInputs
{
    gp::rdg::RDGTextureHandle image{};            ///< HDR color to convolve.
    gp::UInt32 width{ 0u };                       ///< Width of `image` (`<= kFftBloomMaxImageSize`).
    gp::UInt32 height{ 0u };                      ///< Height of `image` (`<= kFftBloomMaxImageSize`).
    rhi::pipeline::SamplerState* sampler{};       ///< Linear clamp sampler.
    gp::rdg::RDGComputeShader kernelShader{};     ///< `FftBloom.hlsl` `kernelCS`.
    gp::rdg::RDGComputeShader spectrumShader{};   ///< `FftBloom.hlsl` `spectrumCS`.
    gp::rdg::RDGComputeShader resolveShader{};    ///< `FftBloom.hlsl` `resolveCS`.
};

/// @brief Adds the passes that convolve an image with the glare of a lens in the frequency domain (async compute).
/// @note Call it only when the shaders resolve: the cache takes the glare as drawn once its passes are added.
/// @param[in,out] builder The frame's graph builder.
/// @param[in,out] kernelSpectrum Persistent spectrum of the glare, transformed again only when the size changes.
/// @param[in] inputs Image and shaders.
/// @return The blurred image, same size and same total light as `inputs.image`; invalid when it cannot be created.
[[nodiscard]] GP_RENDERER_API gp::rdg::RDGTextureHandle addFftBloomPasses(
    gp::rdg::RDGBuilder& builder, CachedTexture& kernelSpectrum, const FftBloomInputs& inputs
) noexcept;

}   // namespace gp::renderer
