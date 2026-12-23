// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "dispatch/RDGComputePass.hpp"
#include "lighting/stochastic/StochasticLightingTypes.hpp"
#include "memory/pointers/RefCountedPtr.hpp"   // IWYU pragma: keep
#include "Renderer.hpp"
#include "resources/Texture.hpp"

namespace gp::rdg
{
class RDGBuilder;
}   // namespace gp::rdg

namespace gp::renderer
{

/// @brief Persistent ping-pong history of half-resolution depth and normal/roughness buffers for the shared
///        stochastic lighting front-end (GI, reflections, stochastic many-lights).
/// @note Render thread only. Not copyable or movable.
class GP_RENDERER_API StochasticLightingHistory final
{
public:
    /// @brief Constructs an empty, unallocated history pair.
    StochasticLightingHistory() noexcept = default;

    /// @brief Releases persistent GPU history textures.
    ~StochasticLightingHistory() noexcept;

    StochasticLightingHistory(const StochasticLightingHistory&) = delete;
    StochasticLightingHistory& operator=(const StochasticLightingHistory&) = delete;
    StochasticLightingHistory(StochasticLightingHistory&&) = delete;
    StochasticLightingHistory& operator=(StochasticLightingHistory&&) = delete;

    /// @brief Ensures both ping-pong half-res depth and normal/roughness textures exist for `(fullWidth, fullHeight)`.
    /// @details Reallocates and invalidates temporal history whenever the half-res dimensions change.
    /// @param[in] fullWidth Full-resolution render target width in pixels.
    /// @param[in] fullHeight Full-resolution render target height in pixels.
    /// @return True when all 4 ping-pong textures are allocated and valid.
    [[nodiscard]] bool ensureAllocated(UInt32 fullWidth, UInt32 fullHeight) noexcept;

    /// @brief Advances the ping-pong write slot so the current frame's outputs become next frame's history.
    void advanceFrame() noexcept;

    /// @brief Releases all persistent GPU history textures and clears validity flags.
    void release() noexcept;

    /// @brief Returns the half-res depth texture to write on the current frame.
    [[nodiscard]] rhi::resource::Texture* getCurrentDepth() const noexcept;

    /// @brief Returns the half-res normal/roughness texture to write on the current frame.
    [[nodiscard]] rhi::resource::Texture* getCurrentNormal() const noexcept;

    /// @brief Returns the previous frame's half-res depth texture.
    [[nodiscard]] rhi::resource::Texture* getPreviousDepth() const noexcept;

    /// @brief Returns the previous frame's half-res normal/roughness texture.
    [[nodiscard]] rhi::resource::Texture* getPreviousNormal() const noexcept;

    /// @brief Returns true when `getPreviousDepth()` / `getPreviousNormal()` hold valid data from the prior frame.
    [[nodiscard]] bool hasValidHistory() const noexcept;

    /// @brief Returns the allocated half-resolution width in pixels (`0` before allocation).
    [[nodiscard]] UInt32 getDownsampledWidth() const noexcept;

    /// @brief Returns the allocated half-resolution height in pixels (`0` before allocation).
    [[nodiscard]] UInt32 getDownsampledHeight() const noexcept;

    /// @brief Returns the current ping-pong write slot (`0` or `1`).
    [[nodiscard]] UInt32 getWriteSlot() const noexcept;

private:
    rhi::resource::TextureRef m_downsampledDepth[2]{};
    rhi::resource::TextureRef m_downsampledNormal[2]{};
    UInt32 m_downsampledWidth{ 0u };
    UInt32 m_downsampledHeight{ 0u };
    UInt32 m_writeSlot{ 0u };
    bool m_hasValidHistory{ false };
};

/// @brief Inputs for building the shared stochastic lighting front-end pass (`StochasticTileClassify`).
struct StochasticLightingFrontEndInputs
{
    rdg::RDGTextureHandle sceneDepth{};              ///< Full-res Reverse-Z scene depth (`R32_Float` / `D32_Float`).
    rdg::RDGTextureHandle worldNormal{};             ///< Full-res world normal (`GBufferB`, its `w` holds nothing).
    rdg::RDGTextureHandle metallicRoughness{};       ///< Full-res material parameters (`GBufferC`, `y` = roughness).
    UInt32 fullWidth{ 1u };                          ///< Full-res width in pixels.
    UInt32 fullHeight{ 1u };                         ///< Full-res height in pixels.
    Float32 reflectionRoughnessThreshold{ 0.45f };   ///< Max roughness classified as `NeedsReflections`.
    rdg::RDGComputeShader classifyShader{};          ///< Bound `StochasticTileClassify.hlsl:classifyAndDownsampleCS`.
};

/// @brief Adds (or retrieves from the blackboard) the single shared stochastic front-end pass for the current graph.
/// @details Idempotent per `RDGBuilder`: if GI, reflections, and stochastic many-lights each invoke this function
///          during graph setup, only ONE `StochasticTileClassify` pass is added to the graph and all three consumers
///          share the exact same downsampled depth/normals, history, tile bitmask, and compacted tile lists.
/// @param[in,out] builder Active frame render graph builder.
/// @param[in,out] history Persistent ping-pong history owner.
/// @param[in] inputs Scene depth, normal/roughness, dimensions, threshold, and compute shader.
/// @return Shared `StochasticLightingFrameData` published on the RDG blackboard.
[[nodiscard]] GP_RENDERER_API StochasticLightingFrameData getOrAddStochasticLightingFrontEndPass(
    rdg::RDGBuilder& builder, StochasticLightingHistory& history, const StochasticLightingFrontEndInputs& inputs
) noexcept;

}   // namespace gp::renderer
