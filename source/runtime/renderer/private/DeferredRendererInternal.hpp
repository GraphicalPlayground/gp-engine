// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"   // IWYU pragma: keep
#include "DeferredRenderer.hpp"
#include "pipeline/SamplerState.hpp"
#include "RDGBlackboard.hpp"
#include "RDGHandle.hpp"
#include "RDGPassBuilder.hpp"
#include "resources/BufferCreateDesc.hpp"   // IWYU pragma: keep
#include "resources/RuntimePSOCache.hpp"
#include "resources/RuntimeShaderRegistry.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "RHIPixelFormat.hpp"
#include "SceneRenderView.hpp"
#include "SceneTextures.hpp"   // IWYU pragma: keep
#include "views/ViewDesc.hpp"

/// @file DeferredRendererInternal.hpp
/// @brief Types shared by the deferred renderer's stage translation units (`DeferredRenderer.cpp`, `passes/*.cpp`).
/// @details Each stage is one `RDGPassRegistry` callback registered by `DeferredRenderer::registerPasses()`, in this
///          order. Stages exchange per-frame data only through POD blackboard contracts; `DeferredRenderer` itself only
///          carries what outlives a frame (pipelines, samplers, extracted histories).
///
///          | Stage (TU)                          | Reads                                    | Publishes           |
///          | :---------------------------------- | :--------------------------------------- | :------------------ |
///          | `addFrameSetup` (DeferredRenderer)  | `SceneRenderView`                        | `DeferredViewData`  |
///          | `addCullingPasses` (Culling)        | `DeferredViewData`                       | `CullingData`       |
///          | `addShadowPasses` (Shadow)          | `DeferredViewData`, `CullingData`        | `ShadowData`        |
///          | `addGeometryPasses` (Geometry)      | `DeferredViewData`, `CullingData`        | `SceneTextures`     |
///          | `addHZBPasses` (Culling)            | `DeferredViewData`, `SceneTextures`      |                     |
///          | `addLightingPasses` (Lighting)      | view, `SceneTextures`, `ShadowData`      | `LightingData`      |
///          | `addPostProcessPasses` (PostProcess)| view, `SceneTextures`, `LightingData`    | `PostProcessData`   |
///          | `addOutputPasses` (DebugOutput)     | every contract above, `SceneViewOutput`  | `SceneTextures` color |
///
///          A stage adds its passes after every producer it reads, which is all RDG needs to derive the edges; the
///          waves (and async overlap) come from those edges, not from the order of the stages.

namespace gp::renderer::deferred
{

using gp::rdg::PipelineHandle;
using gp::rdg::RDGBufferHandle;
using gp::rdg::RDGPassBuilder;
using gp::rdg::RDGPassExecutionContext;
using gp::rdg::RDGPassFlags;
using gp::rdg::RDGSRVHandle;
using gp::rdg::RDGTextureHandle;
using gp::rdg::RDGUAVHandle;
using gp::rdg::RuntimePSOCache;
using gp::rdg::RuntimeShaderRegistry;
using gp::rdg::ShaderAssetHandle;
using gp::rhi::command::RenderTargetLoadAction;
using gp::rhi::command::RenderTargetStoreAction;
using gp::rhi::resource::TextureCreateDesc;
using gp::rhi::resource::TextureCreateFlags;
using gp::rhi::sync::ResourceAccess;

/// @brief Screen tile edge, in pixels, of the light culling grid (`GP_LIGHT_TILE_SIZE`).
inline constexpr gp::UInt32 kLightTileSize = 16u;

/// @brief `UInt32` slots per tile: slot 0 holds the count, the rest light indices (`GP_MAX_LIGHTS_PER_TILE`).
inline constexpr gp::UInt32 kMaxLightsPerTile = 64u;

/// @brief Formats of the four G-buffer targets, in MRT order (A: albedo, B: normal, C: metallic/roughness/AO, D:
/// emissive).
inline constexpr gp::rhi::PixelFormat kGBufferFormats[4u] = { gp::rhi::PixelFormat::R8G8B8A8_UNorm,
                                                              gp::rhi::PixelFormat::R10G10B10A2_UNorm,
                                                              gp::rhi::PixelFormat::R8G8B8A8_UNorm,
                                                              gp::rhi::PixelFormat::R16G16B16A16_Float };

/// @brief Color targets sampled later (`RenderTargetable | ShaderResource`).
inline constexpr TextureCreateFlags kRenderTarget =
    TextureCreateFlags::RenderTargetable | TextureCreateFlags::ShaderResource;

/// @brief Compute-written textures sampled later (`ShaderResource | UAV`).
inline constexpr TextureCreateFlags kStorage = TextureCreateFlags::ShaderResource | TextureCreateFlags::UAV;

/// @brief Read-write structured buffers.
inline constexpr gp::rhi::resource::BufferUsageFlags kStructuredRW =
    gp::rhi::resource::BufferUsageFlags::StructuredBuffer | gp::rhi::resource::BufferUsageFlags::UnorderedAccess |
    gp::rhi::resource::BufferUsageFlags::ShaderResource;

/// @brief Read-write structured buffers also consumed as indirect draw arguments.
inline constexpr gp::rhi::resource::BufferUsageFlags kIndirectRW =
    kStructuredRW | gp::rhi::resource::BufferUsageFlags::DrawIndirect;

/// @brief Everything a pass body needs to resolve shaders and pipelines; pointers into the persistent host.
struct PassResources
{
    const RuntimeShaderRegistry* shaders{ nullptr };
    RuntimePSOCache* pipelines{ nullptr };
};

/// @brief Pass data of the scene-geometry passes (shadow cascades, depth pre-pass, G-buffer).
struct GeometryPassData
{
    PassResources resources{};
    const SceneRenderView* view{ nullptr };
    gp::Float32 viewProjection[16]{};
    PipelineHandle pipeline{};
    ShaderAssetHandle vertexShader{};
    ShaderAssetHandle pixelShader{};
    gp::rhi::pipeline::SamplerState* sampler{ nullptr };
    RDGBufferHandle indirectArgs{};
    RDGSRVHandle drawData{};
    gp::UInt32 indirectBaseSlot{ 0u };
    gp::UInt32 width{ 0u };
    gp::UInt32 height{ 0u };
};

/// @brief Per-frame view contract published by `addFrameSetup`, read by every other stage.
/// @details `view` is null when the frame cannot shade (no `SceneRenderView`, or incomplete shaders); the stages then
///          keep the graph shape and record clears.
struct DeferredViewData
{
    GP_RDG_BLACKBOARD_STRUCT(DeferredViewData);

    /// @brief Settings snapshot taken once per frame, so every stage sees the same values.
    DeferredRendererSettings settings{};

    /// @brief Shader registry and PSO cache, or nulls when not shading.
    PassResources resources{};

    /// @brief Scene view to shade, or null.
    const SceneRenderView* view{ nullptr };

    /// @brief Render width in pixels (at least 1).
    gp::UInt32 width{ 1u };

    /// @brief Render height in pixels (at least 1).
    gp::UInt32 height{ 1u };

    /// @brief Pipeline variant index: solid (`0`) or wireframe (`1`).
    gp::UInt32 fill{ 0u };

    /// @brief Shadow cascade edge in texels (at least 64).
    gp::UInt32 shadowMapSize{ 256u };

    /// @brief True when the Halton sub-pixel jitter is applied this frame.
    bool useCameraJitter{ false };

    /// @brief True when `BufferVisualization` replaces `Tonemap`.
    bool isVisualizing{ false };

    /// @brief True when an RDG texture inspect was requested (and its shader exists).
    bool hasDebugInspectRequest{ false };

    /// @brief Jittered view-projection of the raster passes.
    gp::Float32 jitteredViewProj[16]{};

    /// @brief Inverse of `jitteredViewProj`.
    gp::Float32 invJitteredViewProj[16]{};

    /// @brief Unjittered inverse view-projection (TAA sky reprojection).
    gp::Float32 unjitteredInvViewProj[16]{};

    /// @brief Previous frame's unjittered view-projection (current when there is none).
    gp::Float32 prevUnjitteredViewProj[16]{};

    /// @brief Light view-projection of each shadow cascade (also used by GPU culling, which runs before the shadows).
    gp::Float32 cascadeViewProj[DeferredRenderer::kShadowCascadeCount][16]{};

    /// @brief View-space far distance of each cascade.
    gp::Float32 cascadeSplits[4]{};
};

/// @brief GPU culling output published by `addCullingPasses`.
struct CullingData
{
    GP_RDG_BLACKBOARD_STRUCT(CullingData);

    /// @brief `DrawIndexedIndirectParameters`: main view at `[0, kMaxCulledDraws)`, cascade `c` at
    ///        `[(1 + c) * kMaxCulledDraws, ...)`. Each record's `startInstanceLocation` is its draw index.
    RDGBufferHandle indirectDrawArgs{};

    /// @brief `SceneDrawData` of every draw this frame, indexed by draw index.
    RDGBufferHandle drawData{};
};

/// @brief Upper bound of draws per frame (`SceneDrawData` records); draws past it are not rendered.
/// @note shortcut: fixed capacity, grow the buffer on demand once scenes exceed it.
inline constexpr gp::UInt32 kMaxSceneDraws = 4096u;

/// @brief One `DrawData` record of `SceneDrawData.hlsli` (std430): what a geometry pass reads per draw.
struct SceneDrawData
{
    gp::Float32 model[16];
    gp::Float32 prevModel[16];
    gp::Float32 baseColorFactor[4];
    gp::Float32 materialParams[4];      ///< x: metallic, y: roughness, z: alpha cutoff, w: normal scale.
    gp::Float32 emissiveOcclusion[4];   ///< xyz: emissive factor, w: occlusion strength.
    gp::UInt32 textures[4];             ///< Bindless slots: base color, metallic-roughness, normal, occlusion.
    gp::UInt32 emissiveTexture[4];      ///< x: bindless slot of the emissive texture.
};

static_assert(sizeof(SceneDrawData) == 208u, "SceneDrawData must match the HLSL DrawData std430 layout.");

/// @brief Returns the number of draws a frame renders: `view.draws` clamped to `kMaxSceneDraws`.
/// @param[in] view Shaded view.
/// @return Draw count.
[[nodiscard]] inline gp::UInt32 getSceneDrawCount(const SceneRenderView& view) noexcept
{
    return (view.draws.size() < kMaxSceneDraws) ? static_cast<gp::UInt32>(view.draws.size()) : kMaxSceneDraws;
}

/// @brief Returns the number of groups covering `pixels` for a group edge of `groupSize`.
[[nodiscard]] constexpr gp::UInt32 getGroupCount(const gp::UInt32 pixels, const gp::UInt32 groupSize) noexcept
{
    return (pixels + groupSize - 1u) / groupSize;
}

/// @brief Returns the number of tiles covering `pixels`.
[[nodiscard]] constexpr gp::UInt32 getTileCount(const gp::UInt32 pixels) noexcept
{
    return getGroupCount(pixels, kLightTileSize);
}

/// @brief Returns the Hi-Z pyramid mip-0 extent: half the render extent, rounded down to 16 texels, at least 16.
/// @param[in] pixels Render width or height.
/// @return HZB edge in texels.
[[nodiscard]] constexpr gp::UInt32 getHzbExtent(const gp::UInt32 pixels) noexcept
{
    return ((pixels / 2u) & ~15u) >= 16u ? ((pixels / 2u) & ~15u) : 16u;
}

/// @brief Column-major 4x4 product `lhs * rhs`.
/// @param[in] lhs Left matrix.
/// @param[in] rhs Right matrix.
/// @param[out] outResult Product; must not alias the inputs.
void multiplyColumnMajor(
    const gp::Float32 (&lhs)[16], const gp::Float32 (&rhs)[16], gp::Float32 (&outResult)[16]
) noexcept;

/// @brief Transforms a 3D point `(x, y, z, 1)` by column-major 4x4 `matrix` with perspective divide.
/// @param[in] matrix Column-major transform.
/// @param[in] x Point x.
/// @param[in] y Point y.
/// @param[in] z Point z.
/// @param[out] outPoint Transformed point after the divide.
void transformPointPerspective(
    const gp::Float32 (&matrix)[16], gp::Float32 x, gp::Float32 y, gp::Float32 z, gp::Float32 (&outPoint)[3]
) noexcept;

/// @brief Computes four texel-snapped directional shadow cascade view-projection matrices from the camera frustum.
/// @param[in] view Camera and sun.
/// @param[in] shadowMapSize Cascade edge in texels (texel snapping).
/// @param[in] shadowMaxDistance World distance covered by the cascades.
/// @param[out] outCascadeVP Light view-projection per cascade.
/// @param[out] outCascadeSplits View-space far distance per cascade.
void computeShadowCascades(
    const SceneRenderView& view,
    gp::UInt32 shadowMapSize,
    gp::Float32 shadowMaxDistance,
    gp::Float32 (&outCascadeVP)[DeferredRenderer::kShadowCascadeCount][16],
    gp::Float32 (&outCascadeSplits)[4]
) noexcept;

/// @brief Records the indirect draws of a scene-geometry pass (shadow cascade, depth pre-pass, or G-buffer).
/// @param[in] ctx Execution context of the pass.
/// @param[in] data Pass data built at setup.
void drawSceneGeometry(const RDGPassExecutionContext& ctx, const GeometryPassData& data) noexcept;

/// @brief Declares a vertex-stage read of the per-draw records and returns their structured-buffer view.
/// @param[in,out] passBuilder Builder of the reading raster pass.
/// @param[in] drawData `CullingData::drawData`; may be invalid when the frame has no shaded view.
/// @return View over every `SceneDrawData` record, or an invalid handle when `drawData` is invalid.
[[nodiscard]] RDGSRVHandle readSceneDrawData(RDGPassBuilder& passBuilder, RDGBufferHandle drawData) noexcept;

/// @brief Describes a UAV over mip 0 of a 2D texture.
/// @return View description.
[[nodiscard]] gp::rhi::view::ViewDesc makeTexture2DUAVDesc() noexcept;

/// @brief Describes a UAV over one mip of a 2D texture.
/// @param[in] mipLevel Mip to view.
/// @return View description.
[[nodiscard]] gp::rhi::view::ViewDesc makeTexture2DMipUAVDesc(gp::UInt32 mipLevel) noexcept;

/// @brief Describes an SRV over a structured buffer.
/// @param[in] stride Element size in bytes.
/// @param[in] count Element count.
/// @return View description.
[[nodiscard]] gp::rhi::view::ViewDesc makeStructuredBufferSRVDesc(gp::UInt32 stride, gp::UInt32 count) noexcept;

/// @brief Describes a UAV over a structured buffer.
/// @param[in] stride Element size in bytes.
/// @param[in] count Element count.
/// @return View description.
[[nodiscard]] gp::rhi::view::ViewDesc makeStructuredBufferUAVDesc(gp::UInt32 stride, gp::UInt32 count) noexcept;

/// @brief Describes a 2D render-resolution target cleared to black.
/// @param[in] name Debug name.
/// @param[in] width Width in pixels.
/// @param[in] height Height in pixels.
/// @param[in] format Pixel format.
/// @param[in] flags Creation flags.
/// @return Texture description.
[[nodiscard]] gp::rhi::resource::TextureDesc makeTargetDesc(
    const char* name, gp::UInt32 width, gp::UInt32 height, gp::rhi::PixelFormat format, TextureCreateFlags flags
) noexcept;

}   // namespace gp::renderer::deferred
