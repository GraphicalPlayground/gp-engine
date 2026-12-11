// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "lighting/lightgrid/LightGridPasses.hpp"
#include "builder/RDGBuilder.hpp"
#include "commands/CommandList.hpp"
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "lighting/lightgrid/LightGrid.hpp"
#include "maths/base/Arithmetic.hpp"
#include "memory/Memory.hpp"
#include "resources/RDGResourceResolver.hpp"
#include "shaders/ComputeShader.hpp"
#include "shaders/ShaderParameters.hpp"

namespace gp::renderer::deferred
{

namespace
{

/// @brief `$Globals` of `LightGridBuild.hlsl`.
struct LightGridBuildGlobals
{
    LightGridParams grid{};
    LightGridFrustum frustum{};
};

static_assert(sizeof(LightGridBuildGlobals) == 160u, "Must match `uLightGrid` + `uLightGridFrustum`.");

/// @brief Pass data of the raster light upload.
struct RasterLightsPassData
{
    RDGBufferHandle lights{};
    const GpuLight* source{ nullptr };
    gp::UInt32 count{ 0u };
};

/// @brief Pass data shared by the three grid build passes.
struct LightGridBuildPassData
{
    PassResources resources{};
    const ShadedView* view{ nullptr };
    PipelineHandle pipeline{};
    ShaderAssetHandle shader{};
    LightGridBuildGlobals globals{};
    RDGUAVHandle cells{};
    RDGSRVHandle lights{};
    RDGUAVHandle indices{};
    gp::UInt32 groupCount{ 1u };
};

/// @brief Which buffers one grid build pass binds besides the cells (binding 1).
enum class LightGridBuildBindings : gp::UInt8
{
    CellsOnly,           ///< `prefixSumCS`.
    CellsAndLights,      ///< `countCS`: lights at binding 2.
    CellsLightsIndices   ///< `scatterCS`: lights at 2, indices at 3.
};

/// @brief Adds one `LightGridBuild.hlsl` dispatch on async compute.
/// @param[in,out] builder Graph the pass is added to.
/// @param[in] passName Static pass name.
/// @param[in] pipeline Compute pipeline of the entry point.
/// @param[in] shader Compute shader of the entry point.
/// @param[in] bindings Buffers the entry point binds.
/// @param[in] passResources Shader and pipeline registries.
/// @param[in] view View being lit (the pass records nothing when null).
/// @param[in] globals Grid layout and frustum.
/// @param[in] grid Buffers and element counts.
/// @param[in] groupCount Thread groups along X.
void addLightGridBuildPass(
    gp::rdg::RDGBuilder& builder,
    const char* const passName,
    const PipelineHandle pipeline,
    const ShaderAssetHandle shader,
    const LightGridBuildBindings bindings,
    const PassResources& passResources,
    const ShadedView* const view,
    const LightGridBuildGlobals& globals,
    const LightGridData& grid,
    const gp::UInt32 groupCount
) noexcept
{
    static_cast<void>(builder.addPass<LightGridBuildPassData>(
        passName,
        RDGPassFlags::Compute | RDGPassFlags::AsyncCompute,
        [pipeline, shader, bindings, &passResources, view, &globals, &grid, groupCount](
            RDGPassBuilder& passBuilder, LightGridBuildPassData& passData
        ) -> void
    {
        static_cast<void>(passBuilder.writeBuffer(grid.cells, ResourceAccess::UAVCompute));
        passData.cells = passBuilder.createUAV(
            grid.cells, makeStructuredBufferUAVDesc(sizeof(gp::UInt32) * 2u, grid.getCellEntryCount())
        );
        if (bindings != LightGridBuildBindings::CellsOnly)
        {
            static_cast<void>(passBuilder.readBuffer(grid.lights, ResourceAccess::SRVCompute));
            passData.lights =
                passBuilder.createSRV(grid.lights, makeStructuredBufferSRVDesc(sizeof(GpuLight), grid.lightCapacity));
        }
        if (bindings == LightGridBuildBindings::CellsLightsIndices)
        {
            static_cast<void>(passBuilder.writeBuffer(grid.indices, ResourceAccess::UAVCompute));
            passData.indices = passBuilder.createUAV(
                grid.indices, makeStructuredBufferUAVDesc(sizeof(gp::UInt32), grid.getIndexCapacity())
            );
        }
        passData.resources = passResources;
        passData.view = view;
        passData.pipeline = pipeline;
        passData.shader = shader;
        passData.globals = globals;
        passData.groupCount = groupCount;
    },
        [](const RDGPassExecutionContext& ctx, const LightGridBuildPassData& passData) -> void
    {
        if (passData.view == nullptr)
        {
            return;
        }
        gp::rhi::pipeline::ComputePipelineState* const pipeline =
            passData.resources.pipelines->resolveComputePipeline(passData.pipeline);
        gp::rhi::shader::ComputeShader* const shader =
            passData.resources.shaders->getShaderAs<gp::rhi::shader::ComputeShader>(passData.shader);
        if (pipeline == nullptr || shader == nullptr)
        {
            return;
        }

        ctx.cmdList.setComputePipelineState(pipeline);
        gp::rhi::shader::BatchedShaderParameters& params = ctx.cmdList.getScratchShaderParameters();
        params.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(passData.globals)), &passData.globals);
        params.setUAVParameter(1u, ctx.resources.getUAV(passData.cells));
        if (passData.lights.isValid())
        {
            params.setShaderResourceViewParameter(2u, ctx.resources.getSRV(passData.lights));
        }
        if (passData.indices.isValid())
        {
            params.setUAVParameter(3u, ctx.resources.getUAV(passData.indices));
        }
        ctx.cmdList.setBatchedShaderParameters(shader, params);
        ctx.cmdList.dispatchComputeShader(passData.groupCount, 1u, 1u);
    }
    ));
}

}   // namespace

LightGridShaderViews
    readLightGrid(RDGPassBuilder& passBuilder, const LightGridData& grid, const ResourceAccess access) noexcept
{
    static_cast<void>(passBuilder.readBuffer(grid.cells, access));
    static_cast<void>(passBuilder.readBuffer(grid.indices, access));
    static_cast<void>(passBuilder.readBuffer(grid.lights, access));
    LightGridShaderViews views{};
    views.cells = passBuilder.createSRV(
        grid.cells, makeStructuredBufferSRVDesc(sizeof(gp::UInt32) * 2u, grid.getCellEntryCount())
    );
    views.indices =
        passBuilder.createSRV(grid.indices, makeStructuredBufferSRVDesc(sizeof(gp::UInt32), grid.getIndexCapacity()));
    views.lights =
        passBuilder.createSRV(grid.lights, makeStructuredBufferSRVDesc(sizeof(GpuLight), grid.lightCapacity));
    return views;
}

LightGridData addLightGridPasses(
    gp::rdg::RDGBuilder& builder,
    const LightGridShaders& shaders,
    const PassResources& passResources,
    const LightGridViewInputs& inputs,
    gp::Vector<GpuLight>& lightStaging
) noexcept
{
    const ShadedView* const view = inputs.view;
    RasterLightCounts counts{};
    if (view != nullptr)
    {
        counts = countRasterLights(view->analyticLights);
        lightStaging.resize(counts.getTotal());
        counts =
            packRasterLights(view->analyticLights, gp::VectorView<GpuLight>(lightStaging.data(), lightStaging.size()));
    }

    LightGridBuildGlobals globals{};
    if (view != nullptr)
    {
        globals.grid = makeLightGridParams(
            inputs.width, inputs.height, view->nearPlane, view->farPlane, inputs.viewProjection, counts
        );
        globals.frustum =
            makeLightGridFrustum(inputs.inverseViewProjection, view->cameraPosition, inputs.width, inputs.height);
    }
    else
    {
        const gp::Float32 identity[16] = { 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f,
                                           0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f };
        globals.grid = makeLightGridParams(inputs.width, inputs.height, 0.1f, 1000.0f, identity, counts);
    }

    LightGridData grid{};
    grid.params = globals.grid;
    grid.lightCapacity = gp::math::max(counts.getTotal(), 1u);
    grid.lights = builder.createBuffer(
        "RasterLights",
        gp::rhi::resource::BufferCreateDesc::create(
            "RasterLights",
            grid.lightCapacity * static_cast<gp::UInt32>(sizeof(GpuLight)),
            static_cast<gp::UInt32>(sizeof(GpuLight)),
            kStructuredRW
        )
    );
    grid.cells = builder.createBuffer(
        "LightGridCells",
        gp::rhi::resource::BufferCreateDesc::create(
            "LightGridCells",
            grid.getCellEntryCount() * static_cast<gp::UInt32>(sizeof(gp::UInt32) * 2u),
            static_cast<gp::UInt32>(sizeof(gp::UInt32) * 2u),
            kStructuredRW
        )
    );
    grid.indices = builder.createBuffer(
        "LightGridIndices",
        gp::rhi::resource::BufferCreateDesc::create(
            "LightGridIndices",
            grid.getIndexCapacity() * static_cast<gp::UInt32>(sizeof(gp::UInt32)),
            static_cast<gp::UInt32>(sizeof(gp::UInt32)),
            kStructuredRW
        )
    );

    // Wave 0: CPU-packed lights -> GPU light buffer.
    const RDGBufferHandle lights = grid.lights;
    const GpuLight* const source = lightStaging.data();
    const gp::UInt32 lightCount = counts.getTotal();
    static_cast<void>(builder.addPass<RasterLightsPassData>(
        "RasterLights",
        RDGPassFlags::Copy,
        [lights, source, lightCount](RDGPassBuilder& passBuilder, RasterLightsPassData& passData) -> void
    {
        static_cast<void>(passBuilder.writeBuffer(lights, ResourceAccess::CopyDest));
        passData.lights = lights;
        passData.source = source;
        passData.count = lightCount;
    },
        [](const RDGPassExecutionContext& ctx, const RasterLightsPassData& passData) -> void
    {
        gp::rhi::resource::Buffer* const buffer = ctx.resources.getBuffer(passData.lights);
        if (buffer == nullptr || passData.count == 0u || passData.source == nullptr)
        {
            return;
        }
        const gp::UInt32 bytes = passData.count * static_cast<gp::UInt32>(sizeof(GpuLight));
        void* const mapped = ctx.cmdList.lockBuffer(buffer, 0u, bytes, gp::rhi::resource::ResourceLockMode::WriteOnly);
        if (mapped != nullptr)
        {
            gp::memory::copyMemory(mapped, passData.source, bytes);
            ctx.cmdList.unlockBuffer(buffer);
        }
    }
    ));

    // Waves 1-3: count -> prefix sum -> scatter on async compute; nothing reads depth, so they overlap geometry.
    const gp::UInt32 cellGroups = gp::math::divideAndRoundUp(grid.params.lights[3], kLightGridBuildGroupSize);
    addLightGridBuildPass(
        builder,
        "LightGridCount",
        shaders.countPipeline,
        shaders.countShader,
        LightGridBuildBindings::CellsAndLights,
        passResources,
        view,
        globals,
        grid,
        cellGroups
    );
    addLightGridBuildPass(
        builder,
        "LightGridPrefixSum",
        shaders.prefixSumPipeline,
        shaders.prefixSumShader,
        LightGridBuildBindings::CellsOnly,
        passResources,
        view,
        globals,
        grid,
        1u
    );
    addLightGridBuildPass(
        builder,
        "LightGridScatter",
        shaders.scatterPipeline,
        shaders.scatterShader,
        LightGridBuildBindings::CellsLightsIndices,
        passResources,
        view,
        globals,
        grid,
        cellGroups
    );
    return grid;
}

}   // namespace gp::renderer::deferred
