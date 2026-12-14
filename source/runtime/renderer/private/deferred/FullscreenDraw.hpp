// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "builder/RDGBuilder.hpp"
#include "builder/RDGPassBuilder.hpp"
#include "deferred/DeferredRendererInternal.hpp"
#include "shaders/RDGShaderParameterTable.hpp"
#include "shaders/RuntimeShaderRegistry.hpp"   // IWYU pragma: keep

namespace gp::renderer::deferred
{

/// @brief One fullscreen-triangle draw: the output pipeline, its pixel shader, and the viewport it covers.
struct FullscreenDraw
{
    /// @brief Shader and pipeline registries.
    PassResources resources{};

    /// @brief Graphics pipeline (fullscreen vertex shader + `pixelShader`); invalid when nothing is drawn.
    PipelineHandle pipeline{};

    /// @brief Pixel shader whose binding table drives the pass's edges and bindings.
    ShaderAssetHandle pixelShader{};

    /// @brief Viewport width in pixels.
    gp::UInt32 outputWidth{ 0u };

    /// @brief Viewport height in pixels.
    gp::UInt32 outputHeight{ 0u };
};

/// @brief Records `draw`: viewport, pipeline, shader parameters bound by name, then one fullscreen triangle.
/// @details Records nothing when the pipeline, the pixel shader or its binding table does not resolve.
/// @param[in] ctx Execution context of the raster pass.
/// @param[in] draw Draw to record.
/// @param[in] table Member table of the parameter struct.
/// @param[in] params Pointer to the parameter struct described by `table`.
void recordFullscreenDraw(
    const gp::rdg::RDGPassExecutionContext& ctx,
    const FullscreenDraw& draw,
    gp::rdg::RDGShaderParameterTable table,
    const void* params
) noexcept;

/// @brief Typed overload of `recordFullscreenDraw()`.
/// @tparam InParams Struct declared with `GP_BEGIN_SHADER_PARAMS`.
/// @param[in] ctx Execution context of the raster pass.
/// @param[in] draw Draw to record.
/// @param[in] params Shader parameters.
template <gp::rdg::IsShaderParameterStruct InParams>
void recordFullscreenDraw(
    const gp::rdg::RDGPassExecutionContext& ctx, const FullscreenDraw& draw, const InParams& params
) noexcept
{
    recordFullscreenDraw(ctx, draw, InParams::getShaderParameterTable(), &params);
}

/// @brief Adds a raster pass that draws one fullscreen triangle into render target 0.
/// @details Setup writes `target` and declares the edges of `params` for the pixel shader of `draw` (members the
///          shader does not use declare nothing). Execute records the draw with `recordFullscreenDraw()`. When `draw`
///          has no pipeline the pass only performs `loadAction` on `target`, so null members are skipped instead of
///          rejecting the pass.
/// @tparam InParams Struct declared with `GP_BEGIN_SHADER_PARAMS`.
/// @param[in,out] builder Graph builder with an active graph.
/// @param[in] name Interned diagnostic name.
/// @param[in] draw Draw to record.
/// @param[in] params Shader parameters.
/// @param[in] target Render target 0.
/// @param[in] loadAction What happens to `target` before the draw.
/// @param[in] extraFlags Flags added to `Raster` (`NeverCull`).
/// @param[in] allowNullMembers True when some members are optional inputs the shader tolerates unbound.
/// @return Handle of the pass, or invalid if the pass could not be added.
template <gp::rdg::IsShaderParameterStruct InParams>
gp::rdg::RDGPassHandle addFullscreenPass(
    gp::rdg::RDGBuilder& builder,
    const gp::Name name,
    const FullscreenDraw& draw,
    const InParams& params,
    const RDGTextureHandle target,
    const RenderTargetLoadAction loadAction,
    const RDGPassFlags extraFlags = RDGPassFlags::None,
    const bool allowNullMembers = false
) noexcept
{
    /// @brief Arena payload of one draw.
    struct PassData
    {
        /// @brief Draw to record.
        FullscreenDraw draw;

        /// @brief Copy of the caller's parameter struct.
        InParams params;
    };

    const gp::rdg::RDGShaderBindingTable* const bindings =
        (draw.resources.shaders != nullptr) ? draw.resources.shaders->getBindingTable(draw.pixelShader) : nullptr;
    const gp::rdg::RDGNullParameterPolicy nullPolicy = (draw.pipeline.isValid() && !allowNullMembers)
                                                           ? gp::rdg::RDGNullParameterPolicy::Reject
                                                           : gp::rdg::RDGNullParameterPolicy::Skip;
    return builder.addPass<PassData>(
        name,
        RDGPassFlags::Raster | extraFlags,
        [&draw, &params, target, loadAction, bindings, nullPolicy](gp::rdg::RDGPassBuilder& passBuilder, PassData& data)
            -> void
    {
        data.draw = draw;
        data.params = params;
        static_cast<void>(passBuilder.writeRenderTarget(0u, target, loadAction, RenderTargetStoreAction::Store));
        static_cast<void>(passBuilder.declareShaderParameters(params, bindings, nullPolicy));
    },
        [](const gp::rdg::RDGPassExecutionContext& ctx, const PassData& data) -> void
    {
        recordFullscreenDraw(ctx, data.draw, data.params);
    }
    );
}

}   // namespace gp::renderer::deferred
