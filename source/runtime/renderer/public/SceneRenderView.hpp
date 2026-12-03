// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/strings/Name.hpp"
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "core/ResourceForward.hpp"
#include "CoreMinimal.hpp"                   // IWYU pragma: keep
#include "RDGBlackboard.hpp"

namespace gp::renderer
{

/// @brief Point lights a scene can submit per frame; mirrors `GP_MAX_SCENE_LIGHTS` in `DeferredCommon.hlsli`.
/// @details The lights ride in the passes' `$Globals`, so the cap keeps the uniform block small and needs no upload.
inline constexpr gp::UInt32 kMaxSceneLights = 32u;

/// @brief Interleaved vertex record every scene mesh uses (`0`: position, `1`: normal, `2`: texcoord, `3`: tangent).
/// @details Matches `VSInput` in `SceneGeometry.hlsli`; the renderer builds its vertex declaration from this layout.
struct SceneVertex
{
    /// @brief Object-space position.
    gp::Float32 position[3];

    /// @brief Object-space normal (zero when the source has none).
    gp::Float32 normal[3];

    /// @brief Texture coordinate.
    gp::Float32 uv[2];

    /// @brief Object-space tangent (`xyz`) and bitangent handedness sign (`w`: `+1` or `-1`).
    gp::Float32 tangent[4]{ 1.0f, 0.0f, 0.0f, 1.0f };
};

/// @brief One opaque indexed draw: GPU buffers, material and world transform.
/// @note Plain pointers: the host keeps the referenced RHI objects alive until the frame has executed.
struct SceneMeshDraw
{
    /// @brief Vertex buffer of `SceneVertex` records.
    /// @note When every draw shares one vertex and one index buffer, each geometry pass issues a single multi-draw
    ///       indirect call; otherwise it falls back to one indirect draw per mesh.
    gp::rhi::resource::Buffer* vertexBuffer{ nullptr };

    /// @brief Triangle-list index buffer (`UInt32`).
    gp::rhi::resource::Buffer* indexBuffer{ nullptr };

    /// @brief Vertex count of the mesh's range of `vertexBuffer`.
    gp::UInt32 vertexCount{ 0u };

    /// @brief Index count of the mesh's range of `indexBuffer` (multiple of 3).
    gp::UInt32 indexCount{ 0u };

    /// @brief First index of the mesh in `indexBuffer`.
    gp::UInt32 firstIndex{ 0u };

    /// @brief Value added to every index of the mesh: its first vertex in `vertexBuffer`.
    gp::Int32 baseVertex{ 0 };

    /// @brief sRGB-encoded base color texture (a 1x1 white texture when untextured).
    gp::rhi::resource::Texture* baseColorTexture{ nullptr };

    /// @brief glTF metallic (B) / roughness (G) texture (a 1x1 white texture when untextured).
    gp::rhi::resource::Texture* metallicRoughnessTexture{ nullptr };

    /// @brief Linear tangent-space normal map (a 1x1 flat `(128, 128, 255)` texture when untextured).
    gp::rhi::resource::Texture* normalTexture{ nullptr };

    /// @brief Linear baked ambient occlusion texture in R (a 1x1 white texture when untextured).
    gp::rhi::resource::Texture* occlusionTexture{ nullptr };

    /// @brief sRGB-encoded emissive color texture (a 1x1 white texture when untextured).
    gp::rhi::resource::Texture* emissiveTexture{ nullptr };

    /// @brief Column-major object-to-world matrix.
    gp::Float32 worldTransform[16]{};

    /// @brief Previous frame's column-major object-to-world matrix (used by the velocity pass when valid).
    gp::Float32 prevWorldTransform[16]{};

    /// @brief True when `prevWorldTransform` holds a valid previous-frame matrix; false falls back to `worldTransform`.
    bool hasPrevWorldTransform{ false };

    /// @brief Linear RGBA multiplier of the base color texture.
    gp::Float32 baseColorFactor[4]{ 1.0f, 1.0f, 1.0f, 1.0f };

    /// @brief Linear RGB emissive multiplier (already scaled by `KHR_materials_emissive_strength`).
    gp::Float32 emissiveFactor[3]{ 0.0f, 0.0f, 0.0f };

    /// @brief Multiplier of the metallic channel.
    gp::Float32 metallicFactor{ 0.0f };

    /// @brief Multiplier of the roughness channel.
    gp::Float32 roughnessFactor{ 0.5f };

    /// @brief Tangent-space normal map X/Y scale (glTF default `1`).
    gp::Float32 normalScale{ 1.0f };

    /// @brief Baked ambient occlusion strength in `[0, 1]` (glTF default `1`).
    gp::Float32 occlusionStrength{ 1.0f };

    /// @brief Alpha below which texels are discarded (`0`: opaque).
    gp::Float32 alphaCutoff{ 0.0f };

    /// @brief World-space bounding sphere center used by GPU frustum and Hi-Z culling.
    gp::Float32 worldBoundsCenter[3]{ 0.0f, 0.0f, 0.0f };

    /// @brief World-space bounding sphere radius (`<= 0` disables culling for this draw so it always renders).
    gp::Float32 worldBoundsRadius{ 0.0f };
};

/// @brief One point light with a finite influence radius (the light-cull pass culls by that sphere).
struct ScenePointLight
{
    /// @brief World-space position.
    gp::Float32 position[3]{};

    /// @brief Distance at which the light's contribution reaches zero.
    gp::Float32 radius{ 1.0f };

    /// @brief Linear RGB color.
    gp::Float32 color[3]{ 1.0f, 1.0f, 1.0f };

    /// @brief Luminous intensity scale.
    gp::Float32 intensity{ 1.0f };
};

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
};

/// @brief Number of buffers `BufferVisualization::Overview` shows.
inline constexpr gp::UInt32 kBufferVisualizationTileCount = 6u;

/// @brief Everything a scene renderer draws this frame: camera, lights and the opaque draw list.
/// @details Published on the frame blackboard by a host pass callback registered *before* the scene renderer. Absent,
///          the renderer still declares its passes but shades nothing (the graph shape stays testable headless).
/// @note `draws` and `lights` view host-owned arrays that must stay unchanged until the frame has executed.
struct SceneRenderView
{
    GP_RDG_BLACKBOARD_STRUCT(SceneRenderView);

    /// @brief Column-major `projection * view` matrix (depth `[0, 1]`).
    gp::Float32 viewProjection[16]{};

    /// @brief Inverse of `viewProjection`, used to rebuild world positions from depth.
    gp::Float32 inverseViewProjection[16]{};

    /// @brief Previous frame's column-major `projection * view` matrix (unjittered, for temporal reprojection).
    gp::Float32 prevViewProjection[16]{};

    /// @brief True when `prevViewProjection` is valid for temporal reprojection (false on frame 0 or camera cuts).
    bool hasPrevViewProjection{ false };

    /// @brief Camera near clip plane distance in world units (`> 0`).
    gp::Float32 nearPlane{ 0.1f };

    /// @brief Camera far clip plane distance in world units (`> nearPlane`).
    gp::Float32 farPlane{ 100.0f };

    /// @brief Frame delta time in seconds (drives eye-adaptation speed in auto-exposure).
    gp::Float32 deltaTime{ 1.0f / 60.0f };

    /// @brief Monotonic frame counter (drives Halton sub-pixel camera jitter for TAA).
    gp::UInt32 frameIndex{ 0u };

    /// @brief World-space camera position.
    gp::Float32 cameraPosition[3]{};

    /// @brief Normalized world-space direction toward the sun.
    gp::Float32 sunDirection[3]{ 0.0f, 1.0f, 0.0f };

    /// @brief Sun illuminance scale (`0` disables it).
    gp::Float32 sunIntensity{ 0.0f };

    /// @brief Hemispherical ambient scale.
    gp::Float32 ambientIntensity{ 1.0f };

    /// @brief True to rasterize the geometry passes as wireframe.
    bool isWireframe{ false };

    /// @brief Buffer shown instead of the lit image (`Off`: normal output).
    BufferVisualization visualization{ BufferVisualization::Off };

    /// @brief Eye distance, in meters, the depth visualization maps to black.
    gp::Float32 visualizationDepthRange{ 15.0f };

    /// @brief Optional RDG texture name to inspect fullscreen instead of tonemap/visualization (none = disabled).
    gp::Name debugInspectTexture{};

    /// @brief Opaque draws.
    gp::ConstVectorView<SceneMeshDraw> draws{};

    /// @brief Point lights; entries past `kMaxSceneLights` are ignored.
    gp::ConstVectorView<ScenePointLight> lights{};
};

}   // namespace gp::renderer
