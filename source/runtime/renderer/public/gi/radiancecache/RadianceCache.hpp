// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "dispatch/RDGComputePass.hpp"
#include "gi/clipmaps/Clipmap3D.hpp"
#include "gi/radiancecache/RadianceCacheTypes.hpp"
#include "maths/vector/Vector3.hpp"
#include "memory/pointers/RefCountedPtr.hpp"   // IWYU pragma: keep
#include "Renderer.hpp"
#include "resources/Texture.hpp"

namespace gp::rdg
{
class RDGBuilder;
}   // namespace gp::rdg

namespace gp::renderer
{

/// @brief Camera-centered multi-level world probe radiance cache built directly on `Clipmap3D` (P5.2).
/// @details Toroidal clipmap addressing guarantees that moving the camera never invalidates interior probes:
///          only newly exposed boundary slabs require tracing, keeping long-range multi-bounce GI stable
///          under arbitrary camera motion.
/// @note Render thread only. Not copyable or movable.
class GP_RENDERER_API RadianceCache final
{
public:
    /// @brief Constructs a world radiance cache with `desc`.
    /// @param[in] desc Clipmap resolution, level count, and world extent.
    explicit RadianceCache(const RadianceCacheDesc& desc = {}) noexcept;

    /// @brief Releases persistent GPU probe radiance atlas.
    ~RadianceCache() noexcept;

    RadianceCache(const RadianceCache&) = delete;
    RadianceCache& operator=(const RadianceCache&) = delete;
    RadianceCache(RadianceCache&&) = delete;
    RadianceCache& operator=(RadianceCache&&) = delete;

    /// @brief Reconfigures clipmap parameters and releases GPU textures so the next update rebuilds cleanly.
    /// @param[in] desc New configuration.
    void configure(const RadianceCacheDesc& desc) noexcept;

    /// @brief Advances the camera-centered `Clipmap3D` to `cameraPosition` and ensures GPU atlas allocation.
    /// @param[in] cameraPosition Current camera world position.
    /// @param[in] frameIndex Monotonic frame index.
    void update(const math::Vector3F& cameraPosition, UInt32 frameIndex) noexcept;

    /// @brief Releases persistent GPU resources and resets the clipmap.
    void release() noexcept;

    /// @brief Returns the underlying `Clipmap3D` controller (for diagnostics and tests).
    [[nodiscard]] const Clipmap3D& getClipmap() const noexcept;

    /// @brief Returns the persistent octahedral probe radiance atlas (`R16G16B16A16_Float`).
    [[nodiscard]] rhi::resource::Texture* getProbeRadianceAtlas() const noexcept;

    /// @brief Populates `RadianceCacheParamsGpu` for shader upload.
    /// @param[in] skyRadiance Fallback sky radiance RGB.
    /// @param[in] groundRadiance Radiance RGB of the far ground, seen by downward rays.
    /// @param[in] temporalBlend Blend alpha for temporal probe updates.
    /// @return Populated GPU parameter block.
    [[nodiscard]] RadianceCacheParamsGpu buildGpuParams(
        const Float32 skyRadiance[3], const Float32 groundRadiance[3], Float32 temporalBlend = 0.25f
    ) const noexcept;

    /// @brief Computes the atlas probe grid width (`atlasProbesX`) and height (`atlasProbesY`).
    void getAtlasProbeGrid(UInt32& outProbesX, UInt32& outProbesY) const noexcept;

    /// @brief Returns the number of probes belonging to newly scrolled clipmap slabs on the last `update()`.
    [[nodiscard]] UInt32 getUpdatedProbeCount() const noexcept;

private:
    [[nodiscard]] bool ensureAtlasAllocated() noexcept;

    RadianceCacheDesc m_desc{};
    Clipmap3D m_clipmap{};
    rhi::resource::TextureRef m_probeRadianceAtlas{};
    UInt32 m_atlasProbesX{ 0u };
    UInt32 m_atlasProbesY{ 0u };
    UInt32 m_frameIndex{ 0u };
};

/// @brief Inputs for `addRadianceCacheUpdatePass()`.
struct RadianceCacheUpdateInputs
{
    Float32 skyRadiance[3]{ 0.25f, 0.40f, 0.65f };      ///< Fallback sky radiance on miss.
    Float32 groundRadiance[3]{ 0.28f, 0.22f, 0.18f };   ///< Radiance of the far ground.
    Float32 temporalBlend{ 0.25f };                     ///< Temporal blend factor for active probes.
    rdg::RDGComputeShader traceShader{};                ///< `RadianceCacheTrace.hlsl:traceWorldProbesCS`.
};

/// @brief Imports the persistent world radiance cache atlas into RDG, dispatches `RadianceCacheTrace` for
///        newly scrolled / active world probes, and publishes `RadianceCacheFrameData` on the blackboard.
/// @param[in,out] builder Active render graph builder.
/// @param[in,out] cache Persistent `RadianceCache` owner (must have called `update()` this frame).
/// @param[in] inputs Sky radiance, blend alpha, and compute shader.
/// @return Published `RadianceCacheFrameData`.
[[nodiscard]] GP_RENDERER_API RadianceCacheFrameData addRadianceCacheUpdatePass(
    rdg::RDGBuilder& builder, RadianceCache& cache, const RadianceCacheUpdateInputs& inputs
) noexcept;

}   // namespace gp::renderer
