// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "lighting/lightgrid/LightGrid.hpp"
#include "../../support/ComputeTestBuffers.hpp"
#include "../../support/RendererTestRHI.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "maths/base/Arithmetic.hpp"
#include "maths/matrix/Matrix4x4.hpp"
#include "pipeline/ComputePipelineState.hpp"   // IWYU pragma: keep
#include "scene/GpuLight.hpp"
#include "scene/GpuMatrixPacking.hpp"
#include "shaders/ShaderParameters.hpp"
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

constexpr gp::Float32 kTestNear = 0.1f;
constexpr gp::Float32 kTestFar = 100.0f;
constexpr gp::UInt32 kTestExtent = 256u;   // 4 x 4 tiles x 32 slices = 512 cells.

/// @brief Builds a right-handed Reverse-Z view-projection (90 degree FOV, square) at the origin looking along `-Z`.
/// @param[out] outViewProjection Receives the view-projection: `clip = (x, y, a * z + b, -z)`.
/// @param[out] outInverse Receives its inverse: `world = (cx, cy, -cw, (cz + a * cw) / b)`.
void makeTestViewProjection(math::Matrix4x4F& outViewProjection, math::Matrix4x4F& outInverse) noexcept
{
    const gp::Float32 a = kTestNear / (kTestFar - kTestNear);
    const gp::Float32 b = (kTestNear * kTestFar) / (kTestFar - kTestNear);
    outViewProjection = math::Matrix4x4F::zero();
    outViewProjection.m00 = 1.0f;
    outViewProjection.m11 = 1.0f;
    outViewProjection.m22 = a;
    outViewProjection.m23 = b;
    outViewProjection.m32 = -1.0f;
    outInverse = math::Matrix4x4F::zero();
    outInverse.m00 = 1.0f;
    outInverse.m11 = 1.0f;
    outInverse.m23 = -1.0f;
    outInverse.m32 = 1.0f / b;
    outInverse.m33 = a / b;
}

/// @brief Returns a light of `type` with a recognizable `range` tag.
/// @param[in] type Light shape.
/// @param[in] tag Stored in `range` to identify the light after packing.
/// @return The light.
[[nodiscard]] GpuLight makeTaggedLight(const GpuLightType type, const gp::Float32 tag) noexcept
{
    GpuLight light{};
    light.type = type;
    light.range = tag;
    return light;
}

/// @brief Returns a point or spot light at `position` with `range`.
/// @param[in] type Point or spot.
/// @param[in] x World X.
/// @param[in] y World Y.
/// @param[in] z World Z.
/// @param[in] range Falloff range.
/// @return The light.
[[nodiscard]] GpuLight makeLocalLight(
    const GpuLightType type, const gp::Float32 x, const gp::Float32 y, const gp::Float32 z, const gp::Float32 range
) noexcept
{
    GpuLight light{};
    light.type = type;
    light.position[0] = x;
    light.position[1] = y;
    light.position[2] = z;
    light.range = range;
    return light;
}

/// @brief Builds `count` deterministic scene lights: 10% directional, 10% area, the rest alternating point and spot,
///        spread over the test frustum (some just outside it).
/// @param[in] count Lights to build.
/// @return The scene lights in scene order.
[[nodiscard]] gp::Vector<GpuLight> makeMixedSceneLights(const gp::UInt32 count)
{
    gp::Vector<GpuLight> lights{};
    lights.reserve(count);
    gp::UInt32 state = 0x2545F491u;
    const auto nextUnit = [&state]() -> gp::Float32
    {
        state = state * 1664525u + 1013904223u;
        return static_cast<gp::Float32>(state >> 8u) * (1.0f / 16777216.0f);
    };
    for (gp::UInt32 i = 0u; i < count; ++i)
    {
        const gp::UInt32 kind = i % 10u;
        const GpuLightType type = kind == 0u          ? GpuLightType::Directional
                                  : kind == 9u        ? GpuLightType::Area
                                  : (kind & 1u) != 0u ? GpuLightType::Spot
                                                      : GpuLightType::Point;
        const gp::Float32 depth = 0.5f + 79.5f * nextUnit();
        const gp::Float32 x = (nextUnit() * 2.0f - 1.0f) * depth * 1.2f;
        const gp::Float32 y = (nextUnit() * 2.0f - 1.0f) * depth * 1.2f;
        GpuLight light = makeLocalLight(type, x, y, -depth, 0.25f + 2.75f * nextUnit());
        light.direction[0] = 0.0f;
        light.direction[1] = 0.0f;
        light.direction[2] = -1.0f;
        light.spotCosInner = 0.9f;
        light.spotCosOuter = 0.8f;
        lights.pushBack(light);
    }
    return lights;
}

/// @brief Returns `light` with its range scaled, to test a cell decision with a float tolerance on either side.
/// @param[in] light Source light.
/// @param[in] scale Range multiplier.
/// @return The scaled light.
[[nodiscard]] GpuLight scaleLightRange(const GpuLight& light, const gp::Float32 scale) noexcept
{
    GpuLight scaled = light;
    scaled.range = light.range * scale;
    return scaled;
}

/// @brief `$Globals` of `LightGridBuild.hlsl`.
struct LightGridBuildTestGlobals
{
    LightGridParams grid;
    LightGridFrustum frustum;
};

static_assert(sizeof(LightGridBuildTestGlobals) == 160u);

/// @brief What the GPU grid build wrote.
struct LightGridGpuOutput
{
    gp::Vector<gp::UInt32> cells{};     //<! `{offset, count}` per cell, then the `{requested, stored}` header.
    gp::Vector<gp::UInt32> indices{};   //<! Light index list.
};

/// @brief Runs `countCS -> prefixSumCS -> scatterCS` of the shipped `LightGridBuild.hlsl` and reads the result back.
/// @param[in] params Grid layout (`lights.z` is the index capacity used).
/// @param[in] frustum Grid frustum.
/// @param[in] lights Raster light buffer (directional lights first).
/// @param[out] outOutput Receives the cells and indices.
/// @return True when every resource was created and read back.
[[nodiscard]] bool runLightGridBuildOnGpu(
    const LightGridParams& params,
    const LightGridFrustum& frustum,
    const gp::ConstVectorView<GpuLight> lights,
    LightGridGpuOutput& outOutput
)
{
    const rhi::shader::ComputeShaderRef countCS = createComputeTestShader("lighting/LightGridBuild.hlsl", "countCS");
    const rhi::shader::ComputeShaderRef prefixCS =
        createComputeTestShader("lighting/LightGridBuild.hlsl", "prefixSumCS");
    const rhi::shader::ComputeShaderRef scatterCS =
        createComputeTestShader("lighting/LightGridBuild.hlsl", "scatterCS");
    if (!countCS.isValid() || !prefixCS.isValid() || !scatterCS.isValid())
    {
        return false;
    }
    rhi::DynamicRHI* const rhi = rhi::getDynamicRHI();
    const rhi::pipeline::ComputePipelineStateRef countPso = rhi->createComputePipelineState(countCS.get());
    const rhi::pipeline::ComputePipelineStateRef prefixPso = rhi->createComputePipelineState(prefixCS.get());
    const rhi::pipeline::ComputePipelineStateRef scatterPso = rhi->createComputePipelineState(scatterCS.get());
    if (!countPso.isValid() || !prefixPso.isValid() || !scatterPso.isValid())
    {
        return false;
    }

    const rhi::sync::ResourceAccess kUav = rhi::sync::ResourceAccess::UAVCompute;
    const gp::UInt32 cellEntries = params.lights[3] + 1u;
    const gp::UInt32 capacity = gp::math::max(params.lights[2], 1u);
    const gp::UInt32 lightCount = static_cast<gp::UInt32>(lights.size());
    const rhi::resource::BufferRef cellsBuffer =
        createComputeTestBuffer("TestLightGridCells", cellEntries * 8u, 8u, nullptr, kUav);
    const rhi::resource::BufferRef lightsBuffer = createComputeTestBuffer(
        "TestRasterLights",
        lightCount * static_cast<gp::UInt32>(sizeof(GpuLight)),
        sizeof(GpuLight),
        lights.data(),
        rhi::sync::ResourceAccess::SRVCompute
    );
    const rhi::resource::BufferRef indicesBuffer =
        createComputeTestBuffer("TestLightGridIndices", capacity * 4u, 4u, nullptr, kUav);
    if (!cellsBuffer.isValid() || !lightsBuffer.isValid() || !indicesBuffer.isValid())
    {
        return false;
    }
    const rhi::view::UnorderedAccessViewRef cellsUav = createComputeTestUav(cellsBuffer.get(), 8u, cellEntries);
    const rhi::view::ShaderResourceViewRef lightsSrv =
        createComputeTestSrv(lightsBuffer.get(), sizeof(GpuLight), lightCount);
    const rhi::view::UnorderedAccessViewRef indicesUav = createComputeTestUav(indicesBuffer.get(), 4u, capacity);

    LightGridBuildTestGlobals globals{};
    globals.grid = params;
    globals.frustum = frustum;
    const gp::UInt32 cellGroups = gp::math::divideAndRoundUp(params.lights[3], kLightGridBuildGroupSize);

    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    const rhi::sync::TransitionInfo cellsBarrier(cellsBuffer.get(), kUav, kUav);
    {
        cmdList.setComputePipelineState(countPso.get());
        rhi::shader::BatchedShaderParameters& p = cmdList.getScratchShaderParameters();
        p.setShaderParameter(0u, 0u, sizeof(globals), &globals);
        p.setUAVParameter(1u, cellsUav.get());
        p.setShaderResourceViewParameter(2u, lightsSrv.get());
        cmdList.setBatchedShaderParameters(countCS.get(), p);
        cmdList.dispatchComputeShader(cellGroups, 1u, 1u);
    }
    cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&cellsBarrier, 1u));
    {
        cmdList.setComputePipelineState(prefixPso.get());
        rhi::shader::BatchedShaderParameters& p = cmdList.getScratchShaderParameters();
        p.setShaderParameter(0u, 0u, sizeof(globals), &globals);
        p.setUAVParameter(1u, cellsUav.get());
        cmdList.setBatchedShaderParameters(prefixCS.get(), p);
        cmdList.dispatchComputeShader(1u, 1u, 1u);
    }
    cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&cellsBarrier, 1u));
    {
        cmdList.setComputePipelineState(scatterPso.get());
        rhi::shader::BatchedShaderParameters& p = cmdList.getScratchShaderParameters();
        p.setShaderParameter(0u, 0u, sizeof(globals), &globals);
        p.setUAVParameter(1u, cellsUav.get());
        p.setShaderResourceViewParameter(2u, lightsSrv.get());
        p.setUAVParameter(3u, indicesUav.get());
        cmdList.setBatchedShaderParameters(scatterCS.get(), p);
        cmdList.dispatchComputeShader(cellGroups, 1u, 1u);
    }
    {
        const rhi::sync::TransitionInfo toRead[2] = {
            rhi::sync::TransitionInfo(cellsBuffer.get(), kUav, rhi::sync::ResourceAccess::CopySrc),
            rhi::sync::TransitionInfo(indicesBuffer.get(), kUav, rhi::sync::ResourceAccess::CopySrc),
        };
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(toRead, 2u));
    }
    cmdList.blockUntilGPUIdle(true);

    outOutput.cells.resize(static_cast<gp::USize>(cellEntries) * 2u);
    outOutput.indices.resize(capacity);
    return readComputeTestBuffer(cellsBuffer.get(), outOutput.cells.data(), cellEntries * 8u) &&
           readComputeTestBuffer(indicesBuffer.get(), outOutput.indices.data(), capacity * 4u);
}

/// @brief Packs `sceneLights` into raster order and builds the test view's grid layout and frustum.
/// @param[in] sceneLights Scene lights.
/// @param[out] outLights Receives the raster light buffer.
/// @param[out] outParams Receives the grid layout.
/// @param[out] outFrustum Receives the grid frustum.
void makeTestGrid(
    const gp::Vector<GpuLight>& sceneLights,
    gp::Vector<GpuLight>& outLights,
    LightGridParams& outParams,
    LightGridFrustum& outFrustum
)
{
    const gp::ConstVectorView<GpuLight> sceneView(sceneLights.data(), sceneLights.size());
    outLights.resize(countRasterLights(sceneView).getTotal());
    const RasterLightCounts counts =
        packRasterLights(sceneView, gp::VectorView<GpuLight>(outLights.data(), outLights.size()));
    math::Matrix4x4F viewProjection{};
    math::Matrix4x4F inverse{};
    makeTestViewProjection(viewProjection, inverse);
    const gp::Float32 eye[3] = { 0.0f, 0.0f, 0.0f };
    outParams = makeLightGridParams(kTestExtent, kTestExtent, kTestNear, kTestFar, viewProjection, counts);
    outFrustum = makeLightGridFrustum(inverse, eye, kTestExtent, kTestExtent);
}

}   // namespace

static_assert(RasterLightCounts{ 2u, 5u }.getTotal() == 7u);
static_assert(RasterLightCounts{}.getTotal() == 0u);

TEST(LightGridTest, CountRasterLightsSplitsDirectionalAndLocalAndSkipsArea)
{
    const GpuLight lights[5] = { makeTaggedLight(GpuLightType::Point, 1.0f),
                                 makeTaggedLight(GpuLightType::Directional, 2.0f),
                                 makeTaggedLight(GpuLightType::Area, 3.0f),
                                 makeTaggedLight(GpuLightType::Spot, 4.0f),
                                 makeTaggedLight(GpuLightType::Directional, 5.0f) };
    const RasterLightCounts counts = countRasterLights(gp::ConstVectorView<GpuLight>(lights, 5u));
    EXPECT_EQ(counts.directionalCount, 2u);
    EXPECT_EQ(counts.localCount, 2u);
    EXPECT_EQ(counts.getTotal(), 4u);
    EXPECT_EQ(countRasterLights(gp::ConstVectorView<GpuLight>()).getTotal(), 0u);
}

TEST(LightGridTest, PackRasterLightsPutsDirectionalFirstInSceneOrder)
{
    const GpuLight lights[5] = { makeTaggedLight(GpuLightType::Point, 1.0f),
                                 makeTaggedLight(GpuLightType::Directional, 2.0f),
                                 makeTaggedLight(GpuLightType::Area, 3.0f),
                                 makeTaggedLight(GpuLightType::Spot, 4.0f),
                                 makeTaggedLight(GpuLightType::Directional, 5.0f) };
    GpuLight packed[4]{};
    const RasterLightCounts counts =
        packRasterLights(gp::ConstVectorView<GpuLight>(lights, 5u), gp::VectorView<GpuLight>(packed, 4u));
    EXPECT_EQ(counts.directionalCount, 2u);
    EXPECT_EQ(counts.localCount, 2u);
    const gp::Float32 expectedTags[4] = { 2.0f, 5.0f, 1.0f, 4.0f };
    for (gp::UInt32 i = 0u; i < 4u; ++i)
    {
        EXPECT_FLOAT_EQ(packed[i].range, expectedTags[i]) << "slot " << i;
    }
}

TEST(LightGridTest, PackRasterLightsStopsWhenTheOutputIsFull)
{
    const GpuLight lights[3] = { makeTaggedLight(GpuLightType::Point, 1.0f),
                                 makeTaggedLight(GpuLightType::Directional, 2.0f),
                                 makeTaggedLight(GpuLightType::Spot, 3.0f) };
    GpuLight packed[2]{};
    const RasterLightCounts counts =
        packRasterLights(gp::ConstVectorView<GpuLight>(lights, 3u), gp::VectorView<GpuLight>(packed, 2u));
    EXPECT_EQ(counts.directionalCount, 1u);
    EXPECT_EQ(counts.localCount, 1u);
    EXPECT_FLOAT_EQ(packed[0].range, 2.0f);
    EXPECT_FLOAT_EQ(packed[1].range, 1.0f);

    const RasterLightCounts none =
        packRasterLights(gp::ConstVectorView<GpuLight>(lights, 3u), gp::VectorView<GpuLight>());
    EXPECT_EQ(none.getTotal(), 0u);
}

TEST(LightGridTest, CellCountRoundsTilesUpAndMultipliesBySlices)
{
    EXPECT_EQ(getLightGridCellCount(1920u, 1080u), 30u * 17u * kLightGridSliceCount);
    EXPECT_EQ(getLightGridCellCount(64u, 64u), kLightGridSliceCount);
    EXPECT_EQ(getLightGridCellCount(65u, 1u), 2u * kLightGridSliceCount);
    EXPECT_EQ(getLightGridCellCount(0u, 0u), 0u);
}

TEST(LightGridTest, IndexCapacityIsTheAverageBudgetPerCell)
{
    EXPECT_EQ(getLightGridIndexCapacity(512u), 512u * kLightGridAverageLightsPerCell);
    EXPECT_EQ(getLightGridIndexCapacity(0u), 0u);
}

TEST(LightGridTest, MakeParamsPacksDepthRowTilesSlicesAndLights)
{
    math::Matrix4x4F viewProjection{};
    math::Matrix4x4F inverse{};
    makeTestViewProjection(viewProjection, inverse);
    const LightGridParams params =
        makeLightGridParams(130u, 64u, kTestNear, kTestFar, viewProjection, RasterLightCounts{ 2u, 7u });

    const gp::Float32 expectedDepthRow[4] = { 0.0f, 0.0f, -1.0f, 0.0f };
    for (gp::UInt32 i = 0u; i < 4u; ++i)
    {
        EXPECT_FLOAT_EQ(params.depthRow[i], expectedDepthRow[i]);
    }
    EXPECT_EQ(params.gridSize[0], 3u);
    EXPECT_EQ(params.gridSize[1], 1u);
    EXPECT_EQ(params.gridSize[2], kLightGridSliceCount);
    EXPECT_EQ(params.gridSize[3], kLightGridTileSize);
    EXPECT_FLOAT_EQ(params.zParams[2], kTestNear);
    EXPECT_FLOAT_EQ(params.zParams[3], kTestFar);
    EXPECT_EQ(params.lights[0], 2u);
    EXPECT_EQ(params.lights[1], 9u);
    EXPECT_EQ(params.lights[3], 3u * kLightGridSliceCount);
    EXPECT_EQ(params.lights[2], getLightGridIndexCapacity(params.lights[3]));
}

TEST(LightGridTest, MakeParamsKeepsADegenerateDepthRangeFinite)
{
    math::Matrix4x4F viewProjection{};
    math::Matrix4x4F inverse{};
    makeTestViewProjection(viewProjection, inverse);
    const LightGridParams params = makeLightGridParams(64u, 64u, 0.0f, 0.0f, viewProjection, RasterLightCounts{});
    EXPECT_GT(params.zParams[2], 0.0f);
    EXPECT_GT(params.zParams[3], params.zParams[2]);
    EXPECT_TRUE(params.zParams[0] > 0.0f && params.zParams[0] < 1.0e30f);
}

TEST(LightGridTest, MakeFrustumCopiesMatrixEyeAndTargetSize)
{
    math::Matrix4x4F viewProjection{};
    math::Matrix4x4F inverse{};
    makeTestViewProjection(viewProjection, inverse);
    const gp::Float32 eye[3] = { 1.0f, 2.0f, 3.0f };
    const LightGridFrustum frustum = makeLightGridFrustum(inverse, eye, 320u, 200u);
    gp::Float32 expectedColumnMajor[16]{};
    rendercore::toGpuColumnMajor(inverse, expectedColumnMajor);
    for (gp::UInt32 i = 0u; i < 16u; ++i)
    {
        EXPECT_FLOAT_EQ(frustum.inverseViewProjection[i], expectedColumnMajor[i]);
    }
    EXPECT_FLOAT_EQ(frustum.cameraPosition[0], 1.0f);
    EXPECT_FLOAT_EQ(frustum.cameraPosition[1], 2.0f);
    EXPECT_FLOAT_EQ(frustum.cameraPosition[2], 3.0f);
    EXPECT_FLOAT_EQ(frustum.targetSize[0], 320.0f);
    EXPECT_FLOAT_EQ(frustum.targetSize[1], 200.0f);
}

TEST(LightGridTest, SliceDepthSpansNearToFarExponentially)
{
    gp::Vector<GpuLight> lights{};
    LightGridParams params{};
    LightGridFrustum frustum{};
    makeTestGrid(gp::Vector<GpuLight>{}, lights, params, frustum);

    EXPECT_NEAR(computeLightGridSliceDepth(params, 0u), kTestNear, 1.0e-5f);
    EXPECT_NEAR(computeLightGridSliceDepth(params, kLightGridSliceCount), kTestFar, 1.0e-3f);
    const gp::Float32 ratio = computeLightGridSliceDepth(params, 1u) / computeLightGridSliceDepth(params, 0u);
    for (gp::UInt32 slice = 1u; slice < kLightGridSliceCount; ++slice)
    {
        EXPECT_NEAR(
            computeLightGridSliceDepth(params, slice + 1u) / computeLightGridSliceDepth(params, slice), ratio, 1.0e-4f
        );
    }
}

TEST(LightGridTest, SliceOfADepthIsTheSliceWhoseRangeHoldsIt)
{
    gp::Vector<GpuLight> lights{};
    LightGridParams params{};
    LightGridFrustum frustum{};
    makeTestGrid(gp::Vector<GpuLight>{}, lights, params, frustum);

    for (gp::UInt32 slice = 0u; slice < kLightGridSliceCount; ++slice)
    {
        const gp::Float32 middle =
            0.5f * (computeLightGridSliceDepth(params, slice) + computeLightGridSliceDepth(params, slice + 1u));
        EXPECT_EQ(computeLightGridSlice(params, middle), slice);
    }
    EXPECT_EQ(computeLightGridSlice(params, 0.0f), 0u);
    EXPECT_EQ(computeLightGridSlice(params, -5.0f), 0u);
    EXPECT_EQ(computeLightGridSlice(params, 1.0e6f), kLightGridSliceCount - 1u);
}

TEST(LightGridTest, CellIndexIsSliceMajorThenRowThenColumn)
{
    gp::Vector<GpuLight> lights{};
    LightGridParams params{};
    LightGridFrustum frustum{};
    makeTestGrid(gp::Vector<GpuLight>{}, lights, params, frustum);

    EXPECT_EQ(computeLightGridCellIndex(params, 0u, 0u, 0u), 0u);
    EXPECT_EQ(computeLightGridCellIndex(params, 3u, 0u, 0u), 3u);
    EXPECT_EQ(computeLightGridCellIndex(params, 0u, 1u, 0u), 4u);
    EXPECT_EQ(computeLightGridCellIndex(params, 0u, 0u, 1u), 16u);
    EXPECT_EQ(computeLightGridCellIndex(params, 3u, 3u, kLightGridSliceCount - 1u), params.lights[3] - 1u);
}

TEST(LightGridTest, CellIndexAtPixelUsesTheTileAndTheWorldDepthAndClamps)
{
    gp::Vector<GpuLight> lights{};
    LightGridParams params{};
    LightGridFrustum frustum{};
    makeTestGrid(gp::Vector<GpuLight>{}, lights, params, frustum);

    const gp::Float32 depth = 5.0f;
    const gp::Float32 worldPosition[3] = { 0.0f, 0.0f, -depth };
    const gp::UInt32 slice = computeLightGridSlice(params, depth);
    EXPECT_EQ(
        computeLightGridCellIndexAtPixel(params, 70u, 130u, worldPosition),
        computeLightGridCellIndex(params, 1u, 2u, slice)
    );
    EXPECT_EQ(
        computeLightGridCellIndexAtPixel(params, 9999u, 9999u, worldPosition),
        computeLightGridCellIndex(params, 3u, 3u, slice)
    );
    const gp::Float32 behind[3] = { 0.0f, 0.0f, 1.0f };
    EXPECT_EQ(computeLightGridCellIndexAtPixel(params, 0u, 0u, behind), 0u);
}

TEST(LightGridTest, CellBoundsWrapTheTileFrustumBetweenTheSliceDepths)
{
    gp::Vector<GpuLight> lights{};
    LightGridParams params{};
    LightGridFrustum frustum{};
    makeTestGrid(gp::Vector<GpuLight>{}, lights, params, frustum);

    // Tile (0, 0) is the top-left quarter-width column: NDC x in [-1, -0.5], y in [0.5, 1] (90 degree FOV).
    const gp::UInt32 slice = 20u;
    const gp::Float32 nearDepth = computeLightGridSliceDepth(params, slice);
    const gp::Float32 farDepth = computeLightGridSliceDepth(params, slice + 1u);
    const LightGridCellBounds bounds = computeLightGridCellBounds(params, frustum, 0u, 0u, slice);
    const gp::Float32 tolerance = farDepth * 1.0e-4f;
    EXPECT_NEAR(bounds.minimum[0], -farDepth, tolerance);
    EXPECT_NEAR(bounds.maximum[0], -0.5f * nearDepth, tolerance);
    EXPECT_NEAR(bounds.minimum[1], 0.5f * nearDepth, tolerance);
    EXPECT_NEAR(bounds.maximum[1], farDepth, tolerance);
    EXPECT_NEAR(bounds.minimum[2], -farDepth, tolerance);
    EXPECT_NEAR(bounds.maximum[2], -nearDepth, tolerance);
}

TEST(LightGridTest, LightTouchesCellWhenItsRangeSphereOverlapsTheBox)
{
    LightGridCellBounds bounds{};
    for (gp::UInt32 axis = 0u; axis < 3u; ++axis)
    {
        bounds.minimum[axis] = 0.0f;
        bounds.maximum[axis] = 1.0f;
    }
    EXPECT_TRUE(doesLightTouchCellBounds(makeLocalLight(GpuLightType::Point, 0.5f, 0.5f, 0.5f, 0.1f), bounds));
    EXPECT_TRUE(doesLightTouchCellBounds(makeLocalLight(GpuLightType::Spot, 2.0f, 0.5f, 0.5f, 1.01f), bounds));
    EXPECT_FALSE(doesLightTouchCellBounds(makeLocalLight(GpuLightType::Point, 2.0f, 0.5f, 0.5f, 0.99f), bounds));
    EXPECT_FALSE(doesLightTouchCellBounds(makeLocalLight(GpuLightType::Point, 2.0f, 2.0f, 2.0f, 1.7f), bounds));
    EXPECT_TRUE(doesLightTouchCellBounds(makeLocalLight(GpuLightType::Point, 2.0f, 2.0f, 2.0f, 1.8f), bounds));
    EXPECT_FALSE(doesLightTouchCellBounds(makeLocalLight(GpuLightType::Directional, 0.5f, 0.5f, 0.5f, 9.0f), bounds));
    EXPECT_FALSE(doesLightTouchCellBounds(makeLocalLight(GpuLightType::Area, 0.5f, 0.5f, 0.5f, 9.0f), bounds));
}

/// @brief Live Vulkan test: 1,000 mixed scene lights go through the shipped count -> prefix sum -> scatter build, and
///        every cell lists exactly the local lights touching it (within a float tolerance), in light order.
TEST(LightGridTest, ThousandMixedLightsAreListedInEveryCellTheyTouchOnVulkan)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(rhi::kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }

    gp::Vector<GpuLight> lights{};
    LightGridParams params{};
    LightGridFrustum frustum{};
    makeTestGrid(makeMixedSceneLights(1000u), lights, params, frustum);
    ASSERT_EQ(params.lights[0], 100u);
    ASSERT_EQ(params.lights[1], 900u);

    // CPU reference: every light touching with a slightly shrunk range must be listed.
    gp::UInt32 referenceTotal = 0u;
    for (gp::UInt32 slice = 0u; slice < params.gridSize[2]; ++slice)
    {
        for (gp::UInt32 tileY = 0u; tileY < params.gridSize[1]; ++tileY)
        {
            for (gp::UInt32 tileX = 0u; tileX < params.gridSize[0]; ++tileX)
            {
                const LightGridCellBounds bounds = computeLightGridCellBounds(params, frustum, tileX, tileY, slice);
                for (gp::UInt32 light = params.lights[0]; light < params.lights[1]; ++light)
                {
                    referenceTotal += doesLightTouchCellBounds(lights[light], bounds) ? 1u : 0u;
                }
            }
        }
    }
    ASSERT_GT(referenceTotal, params.lights[3]) << "The scene must fill the grid well past one light per cell.";
    ASSERT_LT(referenceTotal + referenceTotal / 8u, params.lights[2]) << "The scene must not overflow the budget.";

    LightGridGpuOutput output{};
    ASSERT_TRUE(
        runLightGridBuildOnGpu(params, frustum, gp::ConstVectorView<GpuLight>(lights.data(), lights.size()), output)
    );

    const gp::UInt32 cellCount = params.lights[3];
    EXPECT_EQ(output.cells[cellCount * 2u], output.cells[cellCount * 2u + 1u]) << "No cell may overflow here.";

    gp::UInt32 missed = 0u;
    gp::UInt32 spurious = 0u;
    gp::UInt32 unordered = 0u;
    for (gp::UInt32 slice = 0u; slice < params.gridSize[2]; ++slice)
    {
        for (gp::UInt32 tileY = 0u; tileY < params.gridSize[1]; ++tileY)
        {
            for (gp::UInt32 tileX = 0u; tileX < params.gridSize[0]; ++tileX)
            {
                const gp::UInt32 cell = computeLightGridCellIndex(params, tileX, tileY, slice);
                const gp::UInt32 offset = output.cells[cell * 2u];
                const gp::UInt32 count = output.cells[cell * 2u + 1u];
                ASSERT_LE(offset + count, params.lights[2]);
                const LightGridCellBounds bounds = computeLightGridCellBounds(params, frustum, tileX, tileY, slice);

                gp::UInt32 cursor = 0u;
                for (gp::UInt32 light = params.lights[0]; light < params.lights[1]; ++light)
                {
                    const bool isListed = cursor < count && output.indices[offset + cursor] == light;
                    if (isListed)
                    {
                        ++cursor;
                        spurious += doesLightTouchCellBounds(scaleLightRange(lights[light], 1.001f), bounds) ? 0u : 1u;
                    }
                    else
                    {
                        missed += doesLightTouchCellBounds(scaleLightRange(lights[light], 0.999f), bounds) ? 1u : 0u;
                    }
                }
                unordered += count - cursor;   // Listed entries not matched in ascending light order.
            }
        }
    }
    EXPECT_EQ(missed, 0u);
    EXPECT_EQ(spurious, 0u);
    EXPECT_EQ(unordered, 0u);

    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

/// @brief Live Vulkan test: with an index budget far below demand, the prefix sum keeps every cell inside the budget,
///        fills it exactly, and reports requested vs. stored entries in the header.
TEST(LightGridTest, OverflowingCellsKeepOnlyWhatFitsTheBudgetOnVulkan)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(rhi::kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }

    gp::Vector<GpuLight> lights{};
    LightGridParams params{};
    LightGridFrustum frustum{};
    makeTestGrid(makeMixedSceneLights(1000u), lights, params, frustum);
    constexpr gp::UInt32 kTinyCapacity = 64u;
    params.lights[2] = kTinyCapacity;

    LightGridGpuOutput output{};
    ASSERT_TRUE(
        runLightGridBuildOnGpu(params, frustum, gp::ConstVectorView<GpuLight>(lights.data(), lights.size()), output)
    );

    const gp::UInt32 cellCount = params.lights[3];
    EXPECT_GT(output.cells[cellCount * 2u], kTinyCapacity);
    EXPECT_EQ(output.cells[cellCount * 2u + 1u], kTinyCapacity);
    gp::UInt32 stored = 0u;
    gp::UInt32 nextOffset = 0u;
    for (gp::UInt32 cell = 0u; cell < cellCount; ++cell)
    {
        const gp::UInt32 offset = output.cells[cell * 2u];
        const gp::UInt32 count = output.cells[cell * 2u + 1u];
        EXPECT_LE(offset + count, kTinyCapacity);
        if (count > 0u)
        {
            EXPECT_EQ(offset, nextOffset) << "Stored ranges must pack the list without gaps, cell " << cell;
            nextOffset = offset + count;
        }
        stored += count;
    }
    EXPECT_EQ(stored, kTinyCapacity);

    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

}   // namespace gp::renderer::tests
