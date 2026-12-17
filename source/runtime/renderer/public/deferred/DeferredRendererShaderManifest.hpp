// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "../Renderer.hpp"
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "deferred/DeferredRenderer.hpp"
#include "shaders/ShaderEnums.hpp"

namespace gp::renderer
{

/// @brief Device capability a manifest entry needs; an entry whose requirement is unmet is not compiled.
enum class DeferredShaderRequirement : gp::UInt8
{
    None = 0,            //<! Always compiled.
    BufferAtomicInt64,   //<! 64-bit buffer atomics (software rasterizer and its merge).
    MeshShaders,         //<! Mesh shader tier 0.
    InlineRayTracing     //<! Hardware ray tracing with inline ray queries.
};

/// @brief One shader `DeferredRenderer` consumes: where its source lives and which `DeferredRendererShaders` slot
///        receives the registered handle.
/// @details The manifest is the single list of the renderer's shaders. A host (the editor, the production-frame test
///          harness, later a cooker) walks it, compiles each entry with its own compiler and fills the slot, so no
///          host keeps a copy of the list that can drift from the renderer.
struct DeferredRendererShaderEntry
{
    /// @brief Slot of `DeferredRendererShaders` that receives the registered handle.
    gp::rdg::ShaderAssetHandle DeferredRendererShaders::* slot{ nullptr };

    /// @brief Source path relative to the engine shader root (`"culling/InstanceCull.hlsl"`).
    const char* path{ nullptr };

    /// @brief HLSL entry point.
    const char* entryPoint{ nullptr };

    /// @brief Pipeline stage of the entry point.
    gp::rhi::shader::ShaderFrequency frequency{ gp::rhi::shader::ShaderFrequency::Compute };

    /// @brief True when the entry needs shader model 6.6 (mesh stages always do; hosts force it for them).
    bool requiresShaderModel66{ false };

    /// @brief Macro defined to `1` to select the entry (`"GP_DAG_ENTRY_SEED"`), or `nullptr`.
    const char* defineName{ nullptr };

    /// @brief Capability the entry needs.
    DeferredShaderRequirement requirement{ DeferredShaderRequirement::None };
};

/// @brief Returns every shader `DeferredRenderer` consumes, in registration order.
/// @return View of a static table; each `DeferredRendererShaders` slot appears exactly once.
[[nodiscard]] GP_RENDERER_API gp::ConstVectorView<DeferredRendererShaderEntry>
    getDeferredRendererShaderManifest() noexcept;

/// @brief Tells whether the active RHI offers a capability.
/// @param[in] requirement Capability to test.
/// @return True for `None`, otherwise the matching `RHIGlobals` capability.
/// @note Reads the globals of the active RHI: call it after `rhiInit`.
[[nodiscard]] GP_RENDERER_API bool isShaderRequirementMet(DeferredShaderRequirement requirement) noexcept;

/// @brief Returns the device macro hosts define to `1` for every shader they compile, or `nullptr`.
/// @details `"GP_RT_CLUSTER_OPS"` when the active RHI builds cluster acceleration structures: `RayHitFetch.hlsli` then
///          adds a hit's CLAS id to its primitive index, so ray queries decode cut BLASes built from clusters.
/// @return The macro name, or `nullptr` when no device macro applies.
/// @note Reads the globals of the active RHI: call it after `rhiInit`.
[[nodiscard]] GP_RENDERER_API const char* getDeviceShaderDefine() noexcept;

}   // namespace gp::renderer
