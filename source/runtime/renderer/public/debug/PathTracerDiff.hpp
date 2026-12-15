// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "core/RDGHandle.hpp"
#include "CoreMinimal.hpp"
#include "dispatch/RDGComputePass.hpp"
#include "Renderer.hpp"
#include <type_traits>

namespace gp::rdg
{
class RDGBuilder;
}   // namespace gp::rdg

namespace gp::renderer
{

/// @brief GPU-visible constant buffer for `PathTracerDiff.hlsl` (32 bytes).
struct alignas(16) PathTracerDiffParamsGpu
{
    UInt32 imageDims[4]{};   ///< `xy` = width/height, `z` = visualization mode (0=heatmap, 1=absRGB), `w`=0.
    Float32 scaleAndTolerance[4]{ 4.0f, 0.05f, 1.0f, 0.0f };   ///< `x`=gain, `y`=tolerance, `z`=exposure, `w`=reserved.
};

static_assert(sizeof(PathTracerDiffParamsGpu) == 32u, "PathTracerDiffParamsGpu must be 32 bytes.");
static_assert(std::is_trivially_copyable_v<PathTracerDiffParamsGpu>, "PathTracerDiffParamsGpu is uploaded raw.");

/// @brief GPU-accumulated fixed-point error metrics written by `PathTracerDiff.hlsl` (16 bytes).
struct PathTracerDiffMetricsGpu
{
    UInt32 sumAbsErrorFixed{ 0u };     ///< Sum of per-pixel L1 RGB error scaled by `1024`.
    UInt32 sumSqErrorFixed{ 0u };      ///< Sum of per-pixel squared L2 error scaled by `1024`.
    UInt32 maxErrorFixed{ 0u };        ///< Max per-pixel RGB channel error scaled by `65535`.
    UInt32 comparedPixelCount{ 0u };   ///< Number of finite pixels compared.
};

static_assert(sizeof(PathTracerDiffMetricsGpu) == 16u, "PathTracerDiffMetricsGpu must be 16 bytes.");

/// @brief Decoded CPU summary of an image-difference-vs-path-tracer comparison.
struct PathTracerDiffSummary
{
    Float32 meanAbsError{ 0.0f };   ///< Mean absolute per-channel error (MAE).
    Float32 rmse{ 0.0f };           ///< Root mean squared error (RMSE).
    Float32 maxAbsError{ 0.0f };    ///< Maximum per-channel error across all compared pixels.
    UInt32 pixelCount{ 0u };        ///< Number of valid pixels evaluated.
};

/// @brief Decodes GPU fixed-point error counters into floating-point MAE, RMSE, and max error.
/// @param[in] gpuMetrics Raw metrics read back from `PathTracerDiff.hlsl`.
/// @return Decoded `PathTracerDiffSummary`.
[[nodiscard]] GP_RENDERER_API PathTracerDiffSummary
    decodePathTracerDiffMetrics(const PathTracerDiffMetricsGpu& gpuMetrics) noexcept;

/// @brief Inputs for the P6.1 image-difference-vs-path-tracer debug pass.
struct PathTracerDiffInputs
{
    rdg::RDGTextureHandle candidateImage{};   ///< Real-time GI / lit image to validate.
    rdg::RDGTextureHandle referenceImage{};   ///< Converged path-traced reference image.
    UInt32 width{ 1u };                       ///< Image width in pixels.
    UInt32 height{ 1u };                      ///< Image height in pixels.
    Float32 errorGain{ 4.0f };                ///< Visual amplification factor for the error heatmap.
    Float32 tolerance{ 0.05f };               ///< Acceptable error threshold (pixels below show cool blue/green).
    UInt32 visualizationMode{ 0u };           ///< `0` = heatmap, `1` = amplified absolute RGB difference.
    rdg::RDGComputeShader shader{};           ///< `PathTracerDiff.hlsl:mainCS`.
};

/// @brief Outputs of `addPathTracerDiffPass()`.
struct PathTracerDiffOutputs
{
    rdg::RDGTextureHandle diffImage{};      ///< `R16G16B16A16_Float` visual difference heatmap texture.
    rdg::RDGBufferHandle metricsBuffer{};   ///< `StructuredBuffer<PathTracerDiffMetricsGpu>` (1 element).
};

/// @brief Adds the `PathTracerDiff` compute pass comparing `candidateImage` against `referenceImage`.
/// @param[in,out] builder Active render graph builder.
/// @param[in] inputs Candidate/reference textures, dimensions, and compute shader.
/// @return Visual diff texture and GPU metrics buffer.
[[nodiscard]] GP_RENDERER_API PathTracerDiffOutputs
    addPathTracerDiffPass(rdg::RDGBuilder& builder, const PathTracerDiffInputs& inputs) noexcept;

}   // namespace gp::renderer
