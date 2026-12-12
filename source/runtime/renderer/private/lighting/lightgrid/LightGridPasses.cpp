// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "lighting/lightgrid/LightGridPasses.hpp"
#include "builder/RDGBuilder.hpp"
#include "commands/CommandList.hpp"
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "dispatch/RDGComputePass.hpp"
#include "lighting/lightgrid/LightGrid.hpp"
#include "maths/base/Arithmetic.hpp"
#include "memory/Memory.hpp"
#include "resources/RDGResourceResolver.hpp"
#include "shaders/ComputeShader.hpp"      // IWYU pragma: keep
#include "shaders/RDGShaderParameterMacros.hpp"
#include "shaders/ShaderParameters.hpp"   // IWYU pragma: keep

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

/// @brief Shader parameters of `LightGridBuild.hlsl`; each entry point binds a prefix of the buffers.
GP_BEGIN_SHADER_PARAMS(LightGridBuildParams)
GP_CONSTANTS(LightGridBuildGlobals, globals)
GP_UAV_BUFFER(gLightGridCells)
GP_SRV_BUFFER(gLights)
GP_UAV_BUFFER(gLightGridIndices)
GP_END_SHADER_PARAMS()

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
    LightGridBuildParams params{};
    params.globals = globals;
    params.gLightGridCells =
        builder.createUAV(grid.cells, makeStructuredBufferUAVDesc(sizeof(gp::UInt32) * 2u, grid.getCellEntryCount()));
    if (bindings != LightGridBuildBindings::CellsOnly)
    {
        params.gLights =
            builder.createSRV(grid.lights, makeStructuredBufferSRVDesc(sizeof(GpuLight), grid.lightCapacity));
    }
    if (bindings == LightGridBuildBindings::CellsLightsIndices)
    {
        params.gLightGridIndices =
            builder.createUAV(grid.indices, makeStructuredBufferUAVDesc(sizeof(gp::UInt32), grid.getIndexCapacity()));
    }
    const gp::rdg::RDGComputeShader computeShader{ passResources.shaders, passResources.pipelines, shader, pipeline };
    // No view: the edges stay declared and the empty dispatch records nothing.
    const gp::rdg::RDGGroupCount groups{ (view != nullptr) ? groupCount : 0u, 1u, 1u };
    static_cast<void>(
        gp::rdg::addComputePass(builder, passName, params, computeShader, groups, RDGPassFlags::AsyncCompute)
    );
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
        globals.grid =
            makeLightGridParams(inputs.width, inputs.height, 0.1f, 1000.0f, math::Matrix4x4F::identity(), counts);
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
