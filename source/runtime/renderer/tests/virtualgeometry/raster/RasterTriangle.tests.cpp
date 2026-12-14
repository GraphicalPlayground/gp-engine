// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "../../support/ComputeTestBuffers.hpp"
#include "../../support/RendererTestRHI.hpp"
#include "containers/arrays/Vector.hpp"
#include "maths/base/Arithmetic.hpp"
#include "maths/base/FloatingPoint.hpp"
#include "pipeline/ComputePipelineState.hpp"   // IWYU pragma: keep
#include "shaders/ShaderParameters.hpp"
#include "templates/NumericLimits.hpp"
#include <bit>
#include <gtest/gtest.h>

// Tests of `/Engine/Shaders/private/virtualgeometry/raster/RasterTriangle.hlsli`, the exact software triangle
// rasterizer of `MicropolyRaster.hlsl`. The shipped HLSL runs through two probes:
//   - `RasterTriangleSetupProbe.hlsl`    snapping, setup fields, plane depth and row spans of one triangle per lane.
//   - `RasterTriangleCoverageProbe.hlsl` the Rect / Scanline / adaptive loops, counting every pixel write.
// The CPU oracle restates the definitions in absolute 64-bit coordinates (no rebasing, no stepping, no spans), so a
// rebasing, overflow, stepping or span error in the shader shows up as a mismatch.

namespace gp::renderer::tests
{

namespace
{

constexpr gp::Int64 kSubpixelsPerPixel = 256;         ///< 16.8 fixed point, as `kRasterSubpixelsPerPixel`.
constexpr gp::Int64 kMaxExtentSubpixels = 64 * 256;   ///< `kRasterTriangleMaxExtentPx` in subpixels.
constexpr gp::UInt32 k4kWidth = 3840u;
constexpr gp::UInt32 k4kHeight = 2160u;
constexpr gp::UInt32 kSetupResultsPerTriangle = 8u;   ///< `int4` results per triangle in the setup probe.

/// @brief Raster loop forced by `RasterTriangleCoverageProbe.hlsl` (`uParams.w`).
enum class RasterMode : gp::UInt32
{
    Adaptive = 0u,   ///< `rasterizeTriangle`: Rect or Scanline chosen per wave.
    Rect = 1u,       ///< `rasterizeTriangleRows(tri, false, ...)`.
    Scanline = 2u    ///< `rasterizeTriangleRows(tri, true, ...)`.
};

constexpr RasterMode kAllRasterModes[] = { RasterMode::Adaptive, RasterMode::Rect, RasterMode::Scanline };

/// @brief One probe vertex (`gVertices` element): pixel position, depth, and the cull flag on vertex 0.
struct ProbeVertex
{
    gp::Float32 x{ 0.0f };
    gp::Float32 y{ 0.0f };
    gp::Float32 z{ 0.5f };
    gp::Float32 w{ 0.0f };   ///< On vertex 0: non-zero culls back faces.
};

/// @brief One probe triangle.
struct ProbeTriangle
{
    ProbeVertex v[3]{};
};

static_assert(sizeof(ProbeTriangle) == 48u, "Must match 3 float4 per triangle in the probes.");

/// @brief `$Globals` of both probes.
struct RasterProbeParams
{
    gp::UInt32 triangleCount{ 0u };
    gp::UInt32 width{ 0u };
    gp::UInt32 height{ 0u };
    gp::UInt32 mode{ 0u };
};

static_assert(sizeof(RasterProbeParams) == 16u);

/// @brief Setup probe output of one triangle (8 `int4`, see `RasterTriangleSetupProbe.hlsl`).
struct SetupResult
{
    gp::Int32 snapped[6];
    gp::Int32 isValid;
    gp::Int32 pad0;
    gp::Int32 minPixel[2];
    gp::Int32 maxPixel[2];
    gp::Int32 edgeAtMin[3];
    gp::Int32 pad1;
    gp::Int32 edgeStepX[3];
    gp::Int32 pad2;
    gp::Int32 edgeStepY[3];
    gp::Int32 pad3;
    gp::Float32 depthPlane[3];
    gp::Float32 depthAtOneTwo;
    gp::Int32 firstRowSpan[2];
    gp::Int32 lastRowSpan[2];
};

static_assert(sizeof(SetupResult) == kSetupResultsPerTriangle * 16u);

/// @brief Coverage probe outputs over a `width x height` target.
struct CoverageResult
{
    gp::Vector<gp::UInt32> overdraw;         ///< Writes per pixel.
    gp::Vector<gp::UInt32> depthBits;        ///< Max `asuint(depth)` per pixel, 0 when never written.
    gp::Vector<gp::UInt32> scanlineChosen;   ///< Per triangle: 1 when its wave walked spans.
};

/// @brief Builds a triangle from three pixel positions.
/// @param[in] x0 Vertex 0 X (pixels).
/// @param[in] y0 Vertex 0 Y (pixels).
/// @param[in] x1 Vertex 1 X.
/// @param[in] y1 Vertex 1 Y.
/// @param[in] x2 Vertex 2 X.
/// @param[in] y2 Vertex 2 Y.
/// @param[in] cullBackFace True to cull a positive signed area.
/// @return The triangle, depths 0.25 / 0.5 / 0.75.
[[nodiscard]] ProbeTriangle makeTriangle(
    const gp::Float32 x0,
    const gp::Float32 y0,
    const gp::Float32 x1,
    const gp::Float32 y1,
    const gp::Float32 x2,
    const gp::Float32 y2,
    const bool cullBackFace = false
) noexcept
{
    ProbeTriangle tri{};
    tri.v[0] = ProbeVertex{ x0, y0, 0.25f, cullBackFace ? 1.0f : 0.0f };
    tri.v[1] = ProbeVertex{ x1, y1, 0.5f, 0.0f };
    tri.v[2] = ProbeVertex{ x2, y2, 0.75f, 0.0f };
    return tri;
}

/// @brief CPU oracle of `snapToSubpixel` for inputs that are not exactly halfway between two subpixels.
/// @param[in] pixels Screen position in pixels.
/// @return The 16.8 fixed-point position, clamped to +-2^28.
[[nodiscard]] gp::Int64 snapOracle(const gp::Float32 pixels) noexcept
{
    const gp::Float64 scaled = gp::math::clamp(
        static_cast<gp::Float64>(pixels) * static_cast<gp::Float64>(kSubpixelsPerPixel), -268435456.0, 268435456.0
    );
    return static_cast<gp::Int64>(gp::math::floor(scaled + 0.5));
}

/// @brief Floor division for a positive divisor.
/// @param[in] value Dividend.
/// @param[in] divisor Positive divisor.
/// @return `floor(value / divisor)`.
[[nodiscard]] constexpr gp::Int64 floorDivide(const gp::Int64 value, const gp::Int64 divisor) noexcept
{
    const gp::Int64 quotient = value / divisor;
    return (value % divisor != 0 && value < 0) ? quotient - 1 : quotient;
}

/// @brief A triangle snapped and normalized to a positive area, in absolute 64-bit subpixels.
struct OracleTriangle
{
    gp::Int64 x[3]{};
    gp::Int64 y[3]{};
    bool isValid{ false };
};

/// @brief CPU oracle of the culling part of `setupRasterTriangle` (extent, zero area, back face, orientation).
/// @param[in] tri Probe triangle.
/// @return The snapped triangle with vertices 1 and 2 swapped when its signed area was negative.
[[nodiscard]] OracleTriangle makeOracleTriangle(const ProbeTriangle& tri) noexcept
{
    OracleTriangle out{};
    for (gp::UInt32 k = 0u; k < 3u; ++k)
    {
        out.x[k] = snapOracle(tri.v[k].x);
        out.y[k] = snapOracle(tri.v[k].y);
    }
    const gp::Int64 extentX = gp::math::max(out.x[0], gp::math::max(out.x[1], out.x[2])) -
                              gp::math::min(out.x[0], gp::math::min(out.x[1], out.x[2]));
    const gp::Int64 extentY = gp::math::max(out.y[0], gp::math::max(out.y[1], out.y[2])) -
                              gp::math::min(out.y[0], gp::math::min(out.y[1], out.y[2]));
    const gp::Int64 area2 =
        (out.x[1] - out.x[0]) * (out.y[2] - out.y[0]) - (out.y[1] - out.y[0]) * (out.x[2] - out.x[0]);
    const bool cullBackFace = tri.v[0].w != 0.0f;
    if (extentX >= kMaxExtentSubpixels || extentY >= kMaxExtentSubpixels || area2 == 0 || (cullBackFace && area2 > 0))
    {
        return out;
    }
    if (area2 < 0)
    {
        const gp::Int64 swapX = out.x[1];
        const gp::Int64 swapY = out.y[1];
        out.x[1] = out.x[2];
        out.y[1] = out.y[2];
        out.x[2] = swapX;
        out.y[2] = swapY;
    }
    out.isValid = true;
    return out;
}

/// @brief CPU oracle of one edge function with its top-left bias, at an absolute subpixel point.
/// @param[in] tri Normalized oracle triangle.
/// @param[in] edge 0: (v1 -> v2), 1: (v2 -> v0), 2: (v0 -> v1), as in `setupRasterTriangle`.
/// @param[in] px Point X in subpixels.
/// @param[in] py Point Y in subpixels.
/// @return The biased edge value: inside when `>= 0`.
[[nodiscard]] gp::Int64 evaluateOracleEdge(
    const OracleTriangle& tri, const gp::UInt32 edge, const gp::Int64 px, const gp::Int64 py
) noexcept
{
    const gp::UInt32 a = (edge + 1u) % 3u;
    const gp::UInt32 b = (edge + 2u) % 3u;
    const gp::Int64 dx = tri.x[b] - tri.x[a];
    const gp::Int64 dy = tri.y[b] - tri.y[a];
    const bool isTopLeft = dy < 0 || (dy == 0 && dx > 0);
    return dx * (py - tri.y[a]) - dy * (px - tri.x[a]) - (isTopLeft ? 0 : 1);
}

/// @brief CPU oracle of coverage: is the center of pixel `(px, py)` inside the triangle under the top-left rule?
/// @param[in] tri Normalized oracle triangle.
/// @param[in] px Pixel X.
/// @param[in] py Pixel Y.
/// @return True when covered.
[[nodiscard]] bool isPixelCoveredByOracle(const OracleTriangle& tri, const gp::Int64 px, const gp::Int64 py) noexcept
{
    if (!tri.isValid)
    {
        return false;
    }
    const gp::Int64 cx = px * kSubpixelsPerPixel + kSubpixelsPerPixel / 2;
    const gp::Int64 cy = py * kSubpixelsPerPixel + kSubpixelsPerPixel / 2;
    return evaluateOracleEdge(tri, 0u, cx, cy) >= 0 && evaluateOracleEdge(tri, 1u, cx, cy) >= 0 &&
           evaluateOracleEdge(tri, 2u, cx, cy) >= 0;
}

/// @brief CPU oracle of the plane through the three snapped vertices, at the center of pixel `(px, py)`.
/// @param[in] tri Probe triangle (depths in `z`).
/// @param[in] px Pixel X.
/// @param[in] py Pixel Y.
/// @return The interpolated depth.
[[nodiscard]] gp::Float64 evaluateOracleDepth(const ProbeTriangle& tri, const gp::Int64 px, const gp::Int64 py) noexcept
{
    gp::Float64 x[3];
    gp::Float64 y[3];
    for (gp::UInt32 k = 0u; k < 3u; ++k)
    {
        x[k] = static_cast<gp::Float64>(snapOracle(tri.v[k].x)) / 256.0;
        y[k] = static_cast<gp::Float64>(snapOracle(tri.v[k].y)) / 256.0;
    }
    const gp::Float64 cx = static_cast<gp::Float64>(px) + 0.5;
    const gp::Float64 cy = static_cast<gp::Float64>(py) + 0.5;
    const gp::Float64 area = (x[1] - x[0]) * (y[2] - y[0]) - (y[1] - y[0]) * (x[2] - x[0]);
    const gp::Float64 b1 = ((cx - x[0]) * (y[2] - y[0]) - (cy - y[0]) * (x[2] - x[0])) / area;
    const gp::Float64 b2 = ((x[1] - x[0]) * (cy - y[0]) - (y[1] - y[0]) * (cx - x[0])) / area;
    return tri.v[0].z + b1 * (tri.v[1].z - tri.v[0].z) + b2 * (tri.v[2].z - tri.v[0].z);
}

/// @brief Deterministic 32-bit generator (LCG), so every run rasterizes the same scene.
class TestRandom
{
public:
    /// @brief Returns the next raw value.
    /// @return 32 pseudo-random bits.
    [[nodiscard]] gp::UInt32 next() noexcept
    {
        m_state = m_state * 1664525u + 1013904223u;
        return m_state;
    }

    /// @brief Returns a value on the 1/256 grid in `[0, maxPixels)`.
    /// @param[in] maxPixels Exclusive upper bound in pixels.
    /// @return The value in pixels.
    [[nodiscard]] gp::Float32 nextSubpixel(const gp::UInt32 maxPixels) noexcept
    {
        return static_cast<gp::Float32>((next() >> 8u) % (maxPixels * 256u)) / 256.0f;
    }

private:
    gp::UInt32 m_state{ 12345u };
};

/// @brief Uploads the triangles, runs one probe dispatch, and transitions the outputs for reading.
/// @param[in] path Probe shader path.
/// @param[in] triangles Probe triangles.
/// @param[in] width Target (scissor) width.
/// @param[in] height Target (scissor) height.
/// @param[in] mode Raster mode (coverage probe only).
/// @param[in] outputs Output buffers bound from binding 2 on, in order.
/// @param[in] outputCounts Element count (4-byte or 16-byte, see `outputStrides`) of each output.
/// @param[in] outputStrides Element stride of each output.
/// @return True when the probe compiled and ran.
[[nodiscard]] bool dispatchRasterProbe(
    const char* const path,
    const gp::Vector<ProbeTriangle>& triangles,
    const gp::UInt32 width,
    const gp::UInt32 height,
    const RasterMode mode,
    const gp::Vector<rhi::resource::Buffer*>& outputs,
    const gp::Vector<gp::UInt32>& outputCounts,
    const gp::Vector<gp::UInt32>& outputStrides
)
{
    const rhi::shader::ComputeShaderRef shader = createComputeTestShader(path, "mainCS");
    if (!shader.isValid())
    {
        return false;
    }
    const gp::UInt32 triangleCount = static_cast<gp::UInt32>(triangles.size());
    const rhi::pipeline::ComputePipelineStateRef pso = rhi::getDynamicRHI()->createComputePipelineState(shader.get());
    const rhi::resource::BufferRef vertexBuffer = createComputeTestBuffer(
        "RasterProbeVertices",
        triangleCount * static_cast<gp::UInt32>(sizeof(ProbeTriangle)),
        16u,
        triangles.data(),
        rhi::sync::ResourceAccess::SRVCompute
    );
    if (!pso.isValid() || !vertexBuffer.isValid())
    {
        return false;
    }
    const rhi::view::ShaderResourceViewRef vertexSrv =
        createComputeTestSrv(vertexBuffer.get(), 16u, triangleCount * 3u);
    gp::Vector<rhi::view::UnorderedAccessViewRef> outputUavs;
    for (gp::USize i = 0u; i < outputs.size(); ++i)
    {
        outputUavs.pushBack(createComputeTestUav(outputs[i], outputStrides[i], outputCounts[i]));
    }

    RasterProbeParams params{};
    params.triangleCount = triangleCount;
    params.width = width;
    params.height = height;
    params.mode = static_cast<gp::UInt32>(mode);
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    cmdList.setComputePipelineState(pso.get());
    rhi::shader::BatchedShaderParameters& p = cmdList.getScratchShaderParameters();
    p.setShaderParameter(0u, 0u, sizeof(params), &params);
    p.setShaderResourceViewParameter(1u, vertexSrv.get());
    for (gp::USize i = 0u; i < outputUavs.size(); ++i)
    {
        p.setUAVParameter(2u + static_cast<gp::UInt32>(i), outputUavs[i].get());
    }
    cmdList.setBatchedShaderParameters(shader.get(), p);
    cmdList.dispatchComputeShader(gp::math::divideAndRoundUp(triangleCount, 64u), 1u, 1u);
    for (rhi::resource::Buffer* const output: outputs)
    {
        const rhi::sync::TransitionInfo toRead(
            output, rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc
        );
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&toRead, 1u));
    }
    cmdList.blockUntilGPUIdle(true);
    return true;
}

/// @brief Runs `RasterTriangleSetupProbe.hlsl`.
/// @param[in] triangles Probe triangles.
/// @param[in] width Scissor width.
/// @param[in] height Scissor height.
/// @param[out] outResults Receives one result per triangle.
/// @return True when the probe ran and was read back.
[[nodiscard]] bool runSetupProbe(
    const gp::Vector<ProbeTriangle>& triangles,
    const gp::UInt32 width,
    const gp::UInt32 height,
    gp::Vector<SetupResult>& outResults
)
{
    const gp::UInt32 count = static_cast<gp::UInt32>(triangles.size()) * kSetupResultsPerTriangle;
    const rhi::resource::BufferRef results =
        createComputeTestBuffer("RasterSetupResults", count * 16u, 16u, nullptr, rhi::sync::ResourceAccess::UAVCompute);
    if (!results.isValid() || !dispatchRasterProbe(
                                  "/Engine/RendererTests/virtualgeometry/raster/RasterTriangleSetupProbe.hlsl",
                                  triangles,
                                  width,
                                  height,
                                  RasterMode::Adaptive,
                                  gp::Vector<rhi::resource::Buffer*>{ results.get() },
                                  gp::Vector<gp::UInt32>{ count },
                                  gp::Vector<gp::UInt32>{ 16u }
                              ))
    {
        return false;
    }
    outResults.resize(triangles.size());
    return readComputeTestBuffer(results.get(), outResults.data(), count * 16u);
}

/// @brief Runs `RasterTriangleCoverageProbe.hlsl`.
/// @param[in] triangles Probe triangles.
/// @param[in] width Target width.
/// @param[in] height Target height.
/// @param[in] mode Raster loop to run.
/// @param[out] outResult Receives the per-pixel counters and per-triangle loop choice.
/// @return True when the probe ran and was read back.
[[nodiscard]] bool runCoverageProbe(
    const gp::Vector<ProbeTriangle>& triangles,
    const gp::UInt32 width,
    const gp::UInt32 height,
    const RasterMode mode,
    CoverageResult& outResult
)
{
    const gp::UInt32 pixelCount = width * height;
    const gp::UInt32 triangleCount = static_cast<gp::UInt32>(triangles.size());
    const rhi::sync::ResourceAccess kUav = rhi::sync::ResourceAccess::UAVCompute;
    const rhi::resource::BufferRef overdraw =
        createComputeTestBuffer("RasterOverdraw", pixelCount * 4u, 4u, nullptr, kUav);
    const rhi::resource::BufferRef depth = createComputeTestBuffer("RasterDepth", pixelCount * 4u, 4u, nullptr, kUav);
    const rhi::resource::BufferRef chosen =
        createComputeTestBuffer("RasterScanlineChosen", triangleCount * 4u, 4u, nullptr, kUav);
    if (!overdraw.isValid() || !depth.isValid() || !chosen.isValid() ||
        !dispatchRasterProbe(
            "/Engine/RendererTests/virtualgeometry/raster/RasterTriangleCoverageProbe.hlsl",
            triangles,
            width,
            height,
            mode,
            gp::Vector<rhi::resource::Buffer*>{ overdraw.get(), depth.get(), chosen.get() },
            gp::Vector<gp::UInt32>{ pixelCount, pixelCount, triangleCount },
            gp::Vector<gp::UInt32>{ 4u, 4u, 4u }
        ))
    {
        return false;
    }
    outResult.overdraw.resize(pixelCount);
    outResult.depthBits.resize(pixelCount);
    outResult.scanlineChosen.resize(triangleCount);
    return readComputeTestBuffer(overdraw.get(), outResult.overdraw.data(), pixelCount * 4u) &&
           readComputeTestBuffer(depth.get(), outResult.depthBits.data(), pixelCount * 4u) &&
           readComputeTestBuffer(chosen.get(), outResult.scanlineChosen.data(), triangleCount * 4u);
}

/// @brief Appends the fan of one `40 x 40` px square: a center vertex joined to 32 rim vertices (8 per side, corners
///        included). The rim lies on pixel boundaries, so neighbouring squares share no pixel center, while the 32
///        spokes are edges shared inside the fan.
/// @param[in,out] triangles Receives 32 triangles.
/// @param[in] originX Square left edge (integer pixels).
/// @param[in] originY Square top edge (integer pixels).
/// @param[in] isTieHeavy True to put the center and rim points on pixel centers, so spokes cross pixel centers.
/// @param[in,out] random Jitter source when `isTieHeavy` is false.
void appendSquareFan(
    gp::Vector<ProbeTriangle>& triangles,
    const gp::Float32 originX,
    const gp::Float32 originY,
    const bool isTieHeavy,
    TestRandom& random
)
{
    constexpr gp::UInt32 kPointsPerSide = 8u;
    constexpr gp::Float32 kSide = 40.0f;
    gp::Float32 rimX[4u * kPointsPerSide];
    gp::Float32 rimY[4u * kPointsPerSide];
    for (gp::UInt32 k = 0u; k < kPointsPerSide; ++k)
    {
        const gp::Float32 jitter = isTieHeavy ? 0.5f : random.nextSubpixel(1u);
        const gp::Float32 along = (k == 0u) ? 0.0f : static_cast<gp::Float32>(k) * 5.0f + jitter;
        rimX[k] = originX + along;                                 // Top, left to right.
        rimY[k] = originY;
        rimX[kPointsPerSide + k] = originX + kSide;                // Right, top to bottom.
        rimY[kPointsPerSide + k] = originY + along;
        rimX[2u * kPointsPerSide + k] = originX + kSide - along;   // Bottom, right to left.
        rimY[2u * kPointsPerSide + k] = originY + kSide;
        rimX[3u * kPointsPerSide + k] = originX;                   // Left, bottom to top.
        rimY[3u * kPointsPerSide + k] = originY + kSide - along;
    }
    const gp::Float32 centerX = originX + (isTieHeavy ? 20.5f : 12.0f + random.nextSubpixel(16u));
    const gp::Float32 centerY = originY + (isTieHeavy ? 20.5f : 12.0f + random.nextSubpixel(16u));
    for (gp::UInt32 k = 0u; k < 4u * kPointsPerSide; ++k)
    {
        const gp::UInt32 next = (k + 1u) % (4u * kPointsPerSide);
        triangles.pushBack(makeTriangle(centerX, centerY, rimX[k], rimY[k], rimX[next], rimY[next]));
    }
}

/// @brief Counts the pixels whose coverage count differs from the oracle's.
/// @param[in] triangles Rasterized triangles (each confined to its own tile).
/// @param[in] tileSize Tile edge in pixels; triangle `i` lives in tile `i`, row-major over the target.
/// @param[in] width Target width.
/// @param[in] height Target height.
/// @param[in] overdraw Probe write counts.
/// @param[out] outCoveredPixels Receives the number of pixels the oracle covers.
/// @return Mismatching pixels.
[[nodiscard]] gp::UInt32 countTileCoverageMismatches(
    const gp::Vector<ProbeTriangle>& triangles,
    const gp::UInt32 tileSize,
    const gp::UInt32 width,
    const gp::UInt32 height,
    const gp::Vector<gp::UInt32>& overdraw,
    gp::UInt32& outCoveredPixels
)
{
    const gp::UInt32 tilesX = width / tileSize;
    gp::UInt32 mismatches = 0u;
    outCoveredPixels = 0u;
    for (gp::UInt32 i = 0u; i < static_cast<gp::UInt32>(triangles.size()); ++i)
    {
        const OracleTriangle oracle = makeOracleTriangle(triangles[i]);
        const gp::UInt32 tileX = (i % tilesX) * tileSize;
        const gp::UInt32 tileY = (i / tilesX) * tileSize;
        for (gp::UInt32 y = tileY; y < gp::math::min(tileY + tileSize, height); ++y)
        {
            for (gp::UInt32 x = tileX; x < tileX + tileSize; ++x)
            {
                const gp::UInt32 expected = isPixelCoveredByOracle(oracle, x, y) ? 1u : 0u;
                outCoveredPixels += expected;
                mismatches += (overdraw[y * width + x] != expected) ? 1u : 0u;
            }
        }
    }
    return mismatches;
}

}   // namespace

/// @brief `snapToSubpixel` rounds to the nearest 1/256 px (also for negative positions) and clamps far-off positions
///        to +-2^28 subpixels so vertex differences stay in int32.
TEST(RasterTriangleTest, SnapToSubpixelRoundsToTheNearest256thAndClampsFarPositionsOnVulkan)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(rhi::kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }
    gp::Vector<ProbeTriangle> triangles;
    triangles.pushBack(makeTriangle(10.3f, -5.6f, 1.0e9f, -1.0e9f, 7.0f, 3.99f));
    triangles.pushBack(makeTriangle(3839.3f, 2159.001f, 0.0f, 0.0f, -0.001f, 0.25f));

    gp::Vector<SetupResult> results;
    ASSERT_TRUE(runSetupProbe(triangles, k4kWidth, k4kHeight, results));
    for (gp::UInt32 i = 0u; i < 2u; ++i)
    {
        for (gp::UInt32 k = 0u; k < 3u; ++k)
        {
            EXPECT_EQ(results[i].snapped[k * 2u], snapOracle(triangles[i].v[k].x)) << "tri " << i << " v" << k;
            EXPECT_EQ(results[i].snapped[k * 2u + 1u], snapOracle(triangles[i].v[k].y)) << "tri " << i << " v" << k;
        }
    }
    EXPECT_EQ(results[0].snapped[0], 2637);        // 10.3 * 256 = 2636.8.
    EXPECT_EQ(results[0].snapped[1], -1434);       // -5.6 * 256 = -1433.6.
    EXPECT_EQ(results[0].snapped[2], 268435456);   // Clamped to 2^28.
    EXPECT_EQ(results[0].snapped[3], -268435456);
    EXPECT_EQ(results[0].isValid, 0);              // Far wider than 64 px.

    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

/// @brief `setupRasterTriangle` at 4K coordinates (vertices near 2^20 subpixels): the box holds exactly the pixel
///        centers inside the vertex bounds (clamped to the scissor), and the int32 edge functions rebased to the min
///        pixel equal the 64-bit absolute ones bit for bit. Also checks the steps, the plane depth
///        (`evaluateRasterTriangleDepth`) and that `getRasterTriangleRowSpan` holds every covered pixel of a row.
TEST(RasterTriangleTest, SetupRebasesExactEdgeFunctionsToTheMinPixelAt4KOnVulkan)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(rhi::kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }
    gp::Vector<ProbeTriangle> triangles;
    triangles.pushBack(makeTriangle(3800.25f, 2100.5f, 3830.75f, 2101.0f, 3810.5f, 2130.125f));    // Far corner.
    triangles.pushBack(makeTriangle(3800.25f, 2100.5f, 3810.5f, 2130.125f, 3830.75f, 2101.0f));    // Other winding.
    triangles.pushBack(makeTriangle(0.5f, 0.5f, 20.5f, 0.5f, 0.5f, 20.5f));                        // Ties on centers.
    triangles.pushBack(makeTriangle(3830.3f, 2150.7f, 3870.1f, 2155.2f, 3845.6f, 2190.4f));        // Past the scissor.
    triangles.pushBack(makeTriangle(1000.0f, 500.0f, 1063.99609375f, 530.5f, 1010.25f, 563.5f));   // Extent 64 - 1/256.

    gp::Vector<SetupResult> results;
    ASSERT_TRUE(runSetupProbe(triangles, k4kWidth, k4kHeight, results));
    for (gp::UInt32 i = 0u; i < static_cast<gp::UInt32>(triangles.size()); ++i)
    {
        SCOPED_TRACE(::testing::Message() << "triangle " << i);
        const SetupResult& r = results[i];
        const OracleTriangle oracle = makeOracleTriangle(triangles[i]);
        ASSERT_TRUE(oracle.isValid);
        ASSERT_EQ(r.isValid, 1);

        const gp::Int64 minX = gp::math::min(oracle.x[0], gp::math::min(oracle.x[1], oracle.x[2]));
        const gp::Int64 minY = gp::math::min(oracle.y[0], gp::math::min(oracle.y[1], oracle.y[2]));
        const gp::Int64 maxX = gp::math::max(oracle.x[0], gp::math::max(oracle.x[1], oracle.x[2]));
        const gp::Int64 maxY = gp::math::max(oracle.y[0], gp::math::max(oracle.y[1], oracle.y[2]));
        EXPECT_EQ(r.minPixel[0], gp::math::max<gp::Int64>(-floorDivide(128 - minX, 256), 0));
        EXPECT_EQ(r.minPixel[1], gp::math::max<gp::Int64>(-floorDivide(128 - minY, 256), 0));
        EXPECT_EQ(r.maxPixel[0], gp::math::min<gp::Int64>(floorDivide(maxX - 128, 256), k4kWidth - 1));
        EXPECT_EQ(r.maxPixel[1], gp::math::min<gp::Int64>(floorDivide(maxY - 128, 256), k4kHeight - 1));

        const gp::Int64 centerX = static_cast<gp::Int64>(r.minPixel[0]) * 256 + 128;
        const gp::Int64 centerY = static_cast<gp::Int64>(r.minPixel[1]) * 256 + 128;
        for (gp::UInt32 e = 0u; e < 3u; ++e)
        {
            const gp::UInt32 a = (e + 1u) % 3u;
            const gp::UInt32 b = (e + 2u) % 3u;
            EXPECT_EQ(r.edgeAtMin[e], evaluateOracleEdge(oracle, e, centerX, centerY)) << "edge " << e;
            EXPECT_EQ(r.edgeStepX[e], -(oracle.y[b] - oracle.y[a]) * 256) << "edge " << e;
            EXPECT_EQ(r.edgeStepY[e], (oracle.x[b] - oracle.x[a]) * 256) << "edge " << e;
        }

        EXPECT_NEAR(r.depthPlane[0], evaluateOracleDepth(triangles[i], r.minPixel[0], r.minPixel[1]), 1.0e-6);
        EXPECT_NEAR(r.depthAtOneTwo, evaluateOracleDepth(triangles[i], r.minPixel[0] + 1, r.minPixel[1] + 2), 1.0e-6);

        const gp::Int32 lastColumn = r.maxPixel[0] - r.minPixel[0];
        const gp::Int32 rows[2] = { r.minPixel[1], r.maxPixel[1] };
        const gp::Int32* const spans[2] = { r.firstRowSpan, r.lastRowSpan };
        for (gp::UInt32 row = 0u; row < 2u; ++row)
        {
            EXPECT_GE(spans[row][0], 0);
            EXPECT_LE(spans[row][1], lastColumn);
            for (gp::Int32 column = 0; column <= lastColumn; ++column)
            {
                if (isPixelCoveredByOracle(oracle, r.minPixel[0] + column, rows[row]))
                {
                    EXPECT_GE(column, spans[row][0]) << "row " << rows[row];
                    EXPECT_LE(column, spans[row][1]) << "row " << rows[row];
                }
            }
        }
    }
    EXPECT_EQ(results[3].maxPixel[0], static_cast<gp::Int32>(k4kWidth - 1u));   // Scissored.
    EXPECT_EQ(results[3].maxPixel[1], static_cast<gp::Int32>(k4kHeight - 1u));

    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

/// @brief `setupRasterTriangle` rejects what it cannot or must not draw: zero area, back faces when culling, a
///        64 px extent (past the exact int32 range), a box fully outside the scissor, and a sub-pixel triangle
///        between pixel centers. The same back face is kept without culling.
TEST(RasterTriangleTest, SetupRejectsDegenerateCulledOversizedAndEmptyTrianglesOnVulkan)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(rhi::kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }
    gp::Vector<ProbeTriangle> triangles;
    triangles.pushBack(makeTriangle(10.0f, 10.0f, 20.0f, 20.0f, 30.0f, 30.0f));          // Zero area.
    triangles.pushBack(makeTriangle(10.0f, 10.0f, 20.0f, 10.0f, 10.0f, 20.0f, true));    // Positive area, culled.
    triangles.pushBack(makeTriangle(10.0f, 10.0f, 20.0f, 10.0f, 10.0f, 20.0f, false));   // Same, kept.
    triangles.pushBack(makeTriangle(10.0f, 10.0f, 10.0f, 20.0f, 20.0f, 10.0f, true));    // Front face, kept.
    triangles.pushBack(makeTriangle(100.0f, 100.0f, 164.0f, 100.0f, 100.0f, 110.0f));    // 64 px wide.
    triangles.pushBack(makeTriangle(100.0f, 100.0f, 100.0f, 164.0f, 110.0f, 100.0f));    // 64 px tall.
    triangles.pushBack(makeTriangle(-50.0f, -50.0f, -20.0f, -50.0f, -50.0f, -20.0f));    // Off screen.
    triangles.pushBack(makeTriangle(10.6f, 10.6f, 10.9f, 10.6f, 10.6f, 10.9f));          // No pixel center.
    const gp::Int32 expectedValid[] = { 0, 0, 1, 1, 0, 0, 0, 0 };

    gp::Vector<SetupResult> results;
    ASSERT_TRUE(runSetupProbe(triangles, k4kWidth, k4kHeight, results));
    for (gp::UInt32 i = 0u; i < static_cast<gp::UInt32>(triangles.size()); ++i)
    {
        EXPECT_EQ(results[i].isValid, expectedValid[i]) << "triangle " << i;
        EXPECT_EQ(results[i].isValid != 0, makeOracleTriangle(triangles[i]).isValid && expectedValid[i] != 0)
            << "triangle " << i;
    }

    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

/// @brief D-T3 watertightness at 4K: the whole 3840 x 2160 target is tiled with 96 x 54 square fans (165,888
///        triangles, half with every spoke crossing pixel centers). Rect, Scanline and adaptive loops must each
///        write every pixel exactly once: no crack, no double hit on a shared edge, no rebasing error far from 0.
TEST(RasterTriangleTest, FourKTriangleFanTilingHitsEveryPixelExactlyOnceOnVulkan)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(rhi::kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }
    constexpr gp::UInt32 kSquare = 40u;
    TestRandom random{};
    gp::Vector<ProbeTriangle> triangles;
    for (gp::UInt32 fy = 0u; fy < k4kHeight / kSquare; ++fy)
    {
        for (gp::UInt32 fx = 0u; fx < k4kWidth / kSquare; ++fx)
        {
            appendSquareFan(
                triangles,
                static_cast<gp::Float32>(fx * kSquare),
                static_cast<gp::Float32>(fy * kSquare),
                ((fx + fy) & 1u) == 0u,
                random
            );
        }
    }
    ASSERT_EQ(triangles.size(), 165888u);

    for (const RasterMode mode: kAllRasterModes)
    {
        SCOPED_TRACE(::testing::Message() << "mode " << static_cast<gp::UInt32>(mode));
        CoverageResult result;
        ASSERT_TRUE(runCoverageProbe(triangles, k4kWidth, k4kHeight, mode, result));
        gp::UInt32 missed = 0u;
        gp::UInt32 doubleHit = 0u;
        gp::UInt32 firstBadPixel = gp::NumericLimits<gp::UInt32>::max();
        for (gp::UInt32 i = 0u; i < k4kWidth * k4kHeight; ++i)
        {
            missed += (result.overdraw[i] == 0u) ? 1u : 0u;
            doubleHit += (result.overdraw[i] > 1u) ? 1u : 0u;
            if (result.overdraw[i] != 1u && firstBadPixel == gp::NumericLimits<gp::UInt32>::max())
            {
                firstBadPixel = i;
            }
        }
        EXPECT_EQ(missed, 0u) << "first bad pixel (" << firstBadPixel % k4kWidth << ", " << firstBadPixel / k4kWidth
                              << ")";
        EXPECT_EQ(doubleHit, 0u);
    }

    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

/// @brief Pixel-exact coverage against the 64-bit oracle (top-left rule, culling, scissor) for 2,040 random
///        triangles, one per 64 px tile of a 4K target (the last tile row crosses the bottom edge). A third are
///        tiny (box <= 4 px) and a quarter snap to pixel centers, so the adaptive loop takes both paths and ties
///        are frequent.
TEST(RasterTriangleTest, CoverageMatchesTheTopLeftRuleOracleInEveryModeOnVulkan)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(rhi::kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }
    constexpr gp::UInt32 kTile = 64u;
    constexpr gp::UInt32 kTilesX = k4kWidth / kTile;
    constexpr gp::UInt32 kTilesY = 34u;   // 34 * 64 = 2176 > 2160: the last row is scissored.
    TestRandom random{};
    gp::Vector<ProbeTriangle> triangles;
    for (gp::UInt32 t = 0u; t < kTilesX * kTilesY; ++t)
    {
        const gp::Float32 originX = static_cast<gp::Float32>((t % kTilesX) * kTile);
        const gp::Float32 originY = static_cast<gp::Float32>((t / kTilesX) * kTile);
        const gp::UInt32 reach = (t % 3u == 0u) ? 4u : kTile;
        const bool isOnCenters = (t % 4u) == 1u;
        gp::Float32 coords[6];
        for (gp::Float32& coord: coords)
        {
            coord = isOnCenters ? static_cast<gp::Float32>(random.next() % reach) + 0.5f : random.nextSubpixel(reach);
            coord = gp::math::min(coord, static_cast<gp::Float32>(kTile) - 1.0f / 256.0f);
        }
        triangles.pushBack(makeTriangle(
            originX + coords[0],
            originY + coords[1],
            originX + coords[2],
            originY + coords[3],
            originX + coords[4],
            originY + coords[5],
            (t % 2u) == 1u
        ));
    }

    for (const RasterMode mode: kAllRasterModes)
    {
        SCOPED_TRACE(::testing::Message() << "mode " << static_cast<gp::UInt32>(mode));
        CoverageResult result;
        ASSERT_TRUE(runCoverageProbe(triangles, k4kWidth, k4kHeight, mode, result));
        gp::UInt32 coveredPixels = 0u;
        EXPECT_EQ(
            countTileCoverageMismatches(triangles, kTile, k4kWidth, k4kHeight, result.overdraw, coveredPixels), 0u
        );
        EXPECT_GT(coveredPixels, 100000u);
    }

    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

/// @brief Every written pixel of a 4K far-corner triangle gets the plane-equation depth at its center (no drift
///        across the box, unlike an accumulated `+= dzDx`).
TEST(RasterTriangleTest, WrittenDepthMatchesThePlaneAtEveryPixelCenterOnVulkan)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(rhi::kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }
    gp::Vector<ProbeTriangle> triangles;
    triangles.pushBack(makeTriangle(3777.25f, 2097.5f, 3838.75f, 2104.0f, 3786.5f, 2159.25f));

    for (const RasterMode mode: kAllRasterModes)
    {
        SCOPED_TRACE(::testing::Message() << "mode " << static_cast<gp::UInt32>(mode));
        CoverageResult result;
        ASSERT_TRUE(runCoverageProbe(triangles, k4kWidth, k4kHeight, mode, result));
        const OracleTriangle oracle = makeOracleTriangle(triangles[0]);
        gp::UInt32 written = 0u;
        gp::Float64 maxError = 0.0;
        for (gp::UInt32 y = 2090u; y < k4kHeight; ++y)
        {
            for (gp::UInt32 x = 3770u; x < k4kWidth; ++x)
            {
                const gp::UInt32 index = y * k4kWidth + x;
                ASSERT_EQ(result.overdraw[index], isPixelCoveredByOracle(oracle, x, y) ? 1u : 0u);
                if (result.overdraw[index] == 0u)
                {
                    continue;
                }
                ++written;
                const gp::Float64 depth = std::bit_cast<gp::Float32>(result.depthBits[index]);
                maxError = gp::math::max(maxError, gp::math::abs(depth - evaluateOracleDepth(triangles[0], x, y)));
            }
        }
        EXPECT_GT(written, 1000u);
        EXPECT_LT(maxError, 1.0e-6);
    }

    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

/// @brief `shouldRasterizeTriangleScanline` is wave-uniform: a wave of boxes at most 4 px wide walks whole rows, and
///        one box wider than 4 px switches every lane of its wave to spans (checked on lanes 64 and 65, which share a
///        wave at sizes 32 and 64).
TEST(RasterTriangleTest, AdaptiveLoopSwitchesTheWholeWaveToScanlineForOneWideBoxOnVulkan)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(rhi::kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }
    constexpr gp::UInt32 kTriangleCount = 128u;
    gp::Vector<ProbeTriangle> triangles;
    for (gp::UInt32 t = 0u; t < kTriangleCount; ++t)
    {
        const gp::Float32 x = static_cast<gp::Float32>((t % 64u) * 32u);
        const gp::Float32 y = static_cast<gp::Float32>((t / 64u) * 32u);
        const gp::Float32 size = (t == 64u) ? 20.0f : 3.0f;   // Box of 4 centers, or 21.
        triangles.pushBack(makeTriangle(x + 0.5f, y + 0.5f, x + 0.5f + size, y + 0.5f, x + 0.5f, y + 0.5f + size));
    }

    CoverageResult result;
    ASSERT_TRUE(runCoverageProbe(triangles, 2048u, 64u, RasterMode::Adaptive, result));
    for (gp::UInt32 t = 0u; t < 64u; ++t)
    {
        EXPECT_EQ(result.scanlineChosen[t], 0u) << "triangle " << t;
    }
    EXPECT_EQ(result.scanlineChosen[64], 1u);
    EXPECT_EQ(result.scanlineChosen[65], 1u);

    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

}   // namespace gp::renderer::tests
