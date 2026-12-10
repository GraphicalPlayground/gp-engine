// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "core/RDGHandle.hpp"
#include "core/ResourceForward.hpp"
#include "CoreMinimal.hpp"   // IWYU pragma: keep
#include "RDGBase.hpp"
#include "RDGForward.hpp"
#include "views/ViewForward.hpp"

namespace gp::rdg
{

/// @brief Read-only execute-phase lookup from frame-local RDG handles to the physical RHI objects bound by compile.
/// @details Pass callbacks only ever see handles captured during setup; this resolver is the single place that turns
///          them into `Texture*`, `Buffer*`, or view pointers, so a callback cannot reach a resource it never declared
///          without first holding its handle. Every getter validates the handle against the active graph epoch.
/// @note Pointers are valid only during `RDGBuilder::execute()`; never cache them across frames.
class GP_RDG_API RDGResourceResolver final
{
public:
    /// @brief Binds the resolver to the graph being executed.
    /// @param[in] builder Builder whose compiled node tables are resolved.
    explicit RDGResourceResolver(const RDGBuilder& builder) noexcept
        : m_builder(&builder)
    {}

    /// @brief Resolves a texture handle to its physical RHI texture.
    /// @param[in] texture Handle declared by the executing pass.
    /// @return Physical texture, or `nullptr` if the handle is stale or the texture was never materialized.
    [[nodiscard]] rhi::resource::Texture* getTexture(RDGTextureHandle texture) const noexcept;

    /// @brief Resolves a buffer handle to its physical RHI buffer.
    /// @param[in] buffer Handle declared by the executing pass.
    /// @return Physical buffer, or `nullptr` if the handle is stale or the buffer was never materialized.
    [[nodiscard]] rhi::resource::Buffer* getBuffer(RDGBufferHandle buffer) const noexcept;

    /// @brief Resolves an acceleration structure handle to its imported RHI structure.
    /// @param[in] accelStruct Handle declared by the executing pass.
    /// @return Physical acceleration structure, or `nullptr` if the handle is stale.
    [[nodiscard]] rhi::resource::RayTracingAccelerationStructure*
        getAccelStruct(RDGAccelStructHandle accelStruct) const noexcept;

    /// @brief Resolves a deferred SRV handle to the view created during compile.
    /// @param[in] srv SRV handle declared during setup.
    /// @return Physical SRV, or `nullptr` if the handle is stale or its parent was culled.
    [[nodiscard]] rhi::view::ShaderResourceView* getSRV(RDGSRVHandle srv) const noexcept;

    /// @brief Resolves a deferred UAV handle to the view created during compile.
    /// @param[in] uav UAV handle declared during setup.
    /// @return Physical UAV, or `nullptr` if the handle is stale or its parent was culled.
    [[nodiscard]] rhi::view::UnorderedAccessView* getUAV(RDGUAVHandle uav) const noexcept;

private:
    const RDGBuilder* m_builder{ nullptr };
};

}   // namespace gp::rdg
