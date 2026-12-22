// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/strings/Name.hpp"
#include "CoreMinimal.hpp"
#include "maths/matrix/Matrix4x4.hpp"
#include "scene/RenderSceneTypes.hpp"

namespace gp::renderer
{

/// @brief What the final pass shows: the lit image, or the deferred intermediates (`BufferVisualization.hlsl`).
/// @details Every value but `Off` and `Overview` shows one buffer fullscreen; `Overview` shows all six in a 3 x 2 grid,
///          in the order of the enumerators from `Lit` to `LightTiles` (row-major).
enum class BufferVisualization : gp::UInt8
{
    /// @brief Normal tonemapped output.
    Off = 0u,

    /// @brief The six buffers below in a 3 x 2 grid.
    Overview,

    /// @brief Lit scene color, tonemapped.
    Lit,

    /// @brief G-buffer base color.
    BaseColor,

    /// @brief G-buffer world normal.
    WorldNormal,

    /// @brief Scene depth as eye distance.
    SceneDepth,

    /// @brief G-buffer metallic (red) and roughness (green).
    MetallicRoughness,

    /// @brief Light-cull result: lights per screen tile.
    LightTiles,

    /// @brief Bilateral-filtered screen-space ambient occlusion.
    SSAO,

    /// @brief Per-pixel screen-space motion vectors (amplified RGB).
    Velocity,

    /// @brief Half-resolution bloom glow buffer (tonemapped).
    Bloom,

    /// @brief Directional sun shadow visibility across the four cascades.
    ShadowMask,

    /// @brief Visibility Buffer per-cluster hash color (`ClusterID`).
    ClusterID,

    /// @brief Visibility Buffer per-triangle hash color (`TriangleID`).
    TriangleID,

    /// @brief HW (green) vs. SW compute (magenta) cluster rasterizer classification (`RND-1101`).
    RasterizerPath,

    /// @brief Active cluster/meshlet LOD level (green = LOD 0, cyan = LOD 1, yellow = LOD 2, red = LOD 3+).
    LodLevel,

    /// @brief Virtual geometry micropolygon overdraw / local cluster-triangle density heat map (`NG-501`).
    Overdraw,

    /// @brief Cluster DAG sibling `ClusterGroup` ID hash color verifying crack-free LOD cuts (`NG-501`).
    ClusterGroup,

    /// @brief Virtual geometry `GeometryPagePool` residency state (green = Root Page 0, cyan/gold = Streaming slot,
    ///        amber/magenta = pending/fallback, blue-gray = unpaged) (`NG-501`).
    PageResidency,

    /// @brief Raster-bin classification: HW opaque (emerald), HW masked (amber), SW opaque (cyan), SW masked (magenta).
    RasterBin,

    /// @brief Per-material shading-bin ID hash color (`P3.6` / `P3.9`).
    ShadingBin,

    /// @brief Virtual Shadow Map screen-space marked pages, colored by clipmap/mip level and page grid (`P4.2`).
    VsmMarkedPages,

    /// @brief Atmosphere tables: transmittance and sky view on the left, multi-scattering and the 16 aerial perspective
    ///        slices on the right (black with the procedural sky).
    Atmosphere,
};

/// @brief Number of buffers `BufferVisualization::Overview` shows.
inline constexpr gp::UInt32 kBufferVisualizationTileCount = 6u;

/// @brief How the renderer picks the camera exposure.
enum class ExposureMode : gp::UInt8
{
    Auto = 0,    //<! Eye adaptation from the scene luminance histogram.
    Manual = 1   //<! Fixed `RenderView::manualEV100`.
};

/// @brief One camera's per-frame view of a `RenderScene`: a plain value the host fills each frame (ADR-0064 R2).
/// @details Holds no scene data, so one `RenderScene` can be drawn from several views (editor viewports, shadow
///          views, captures). Matrices use the column-vector convention (`clip = M * p`) and Reverse-Z depth (`1.0`
///          near, `0.0` far); the renderer converts them to the GPU layout itself, so hosts never see it.
struct RenderView
{
    /// @brief World-to-view matrix.
    gp::math::Matrix4x4F viewFromWorld{ gp::math::Matrix4x4F::identity() };

    /// @brief View-to-clip projection, **unjittered** (the renderer applies `jitter` itself).
    gp::math::Matrix4x4F clipFromView{ gp::math::Matrix4x4F::identity() };

    /// @brief Previous frame's unjittered `clipFromView * viewFromWorld`, for temporal reprojection.
    gp::math::Matrix4x4F prevClipFromWorld{ gp::math::Matrix4x4F::identity() };

    /// @brief True when `prevClipFromWorld` is valid (false on the first frame and on camera cuts).
    bool hasPrevClipFromWorld{ false };

    /// @brief World-space camera position.
    gp::Float32 cameraPosition[3]{};

    /// @brief Near clip plane distance in world units (`> 0`).
    gp::Float32 nearPlane{ 0.1f };

    /// @brief Far clip plane distance in world units (`> nearPlane`).
    gp::Float32 farPlane{ 100.0f };

    /// @brief Viewport origin in pixels inside the render target.
    gp::UInt32 viewportOffset[2]{ 0u, 0u };

    /// @brief Viewport size in pixels (`0`: the whole render target).
    gp::UInt32 viewportSize[2]{ 0u, 0u };

    /// @brief Sub-pixel jitter in pixels; `(0, 0)` lets the renderer use its own TAA sequence.
    gp::Float32 jitter[2]{ 0.0f, 0.0f };

    /// @brief Exposure source.
    ExposureMode exposureMode{ ExposureMode::Auto };

    /// @brief Exposure value at ISO 100 when `exposureMode` is `Manual`.
    gp::Float32 manualEV100{ 0.0f };

    /// @brief Hemispherical ambient scale (until an environment light exists).
    gp::Float32 ambientIntensity{ 1.0f };

    /// @brief Frame delta time in seconds (eye-adaptation speed).
    gp::Float32 deltaTime{ 1.0f / 60.0f };

    /// @brief Seconds since the engine started: the compiled materials' `Time` input.
    gp::Float32 timeSeconds{ 0.0f };

    /// @brief `log2` scale of compiled-material texture gradients; an upscaler sets it negative (P10.1).
    gp::Float32 materialTextureMipBias{ 0.0f };

    /// @brief Monotonic frame counter.
    gp::UInt32 frameIndex{ 0u };

    /// @brief True to rasterize the geometry passes as wireframe.
    bool isWireframe{ false };

    /// @brief Buffer shown instead of the lit image (`Off`: normal output).
    BufferVisualization visualization{ BufferVisualization::Off };

    /// @brief Eye distance, in meters, the depth visualization maps to black.
    gp::Float32 visualizationDepthRange{ 15.0f };

    /// @brief Optional RDG texture name shown fullscreen instead of the final image (none: disabled).
    gp::Name debugInspectTexture{};

    /// @brief Version of `debugInspectTexture` to show: its content after its `k`-th writer pass (`0`: the final
    ///        content).
    gp::UInt32 debugInspectVersion{ 0u };

    /// @brief Instance outlined by the `SelectionOutline` pass (invalid: no outline).
    /// @note Needs the Visibility Buffer (`r.Renderer.UseVisBuffer`); without it no outline is drawn.
    RenderInstanceHandle selectedInstance{};
};

}   // namespace gp::renderer
