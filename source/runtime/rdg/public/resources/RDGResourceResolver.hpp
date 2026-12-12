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
///          Execution hands each pass a copy bound to it (`forPass()`); under `GP_ENABLE_RDG_VALIDATION` that copy
///          also refuses, with a `GP_CHECKF` naming the pass and the resource, any resource the pass did not declare.
/// @note Pointers are valid only during `RDGBuilder::execute()`; never cache them across frames.
class GP_RDG_API RDGResourceResolver final
{
public:
    /// @brief Binds the resolver to the graph being executed, optionally gated to one pass's declarations.
    /// @param[in] builder Builder whose compiled node tables are resolved.
    /// @param[in] pass Executing pass whose declarations gate every getter, or `nullptr` for an ungated resolver.
    explicit RDGResourceResolver(const RDGBuilder& builder, const RDGPassNode* const pass = nullptr) noexcept
        : m_builder(&builder)
        , m_pass(pass)
    {}

    /// @brief Returns a copy of this resolver gated to the declarations of `pass`.
    /// @param[in] pass Pass about to execute; must outlive the returned resolver.
    /// @return Resolver over the same graph, bound to `pass`.
    [[nodiscard]] RDGResourceResolver forPass(const RDGPassNode& pass) const noexcept
    {
        return RDGResourceResolver(*m_builder, &pass);
    }

    /// @brief Returns the pass this resolver is gated to.
    /// @return Bound pass, or `nullptr` for an ungated resolver.
    [[nodiscard]] const RDGPassNode* getPass() const noexcept
    {
        return m_pass;
    }

    /// @brief Resolves a texture handle to its physical RHI texture.
    /// @param[in] texture Handle declared by the executing pass.
    /// @return Physical texture, or `nullptr` if the handle is stale, the texture was never materialized, or the bound
    ///         pass did not declare it.
    [[nodiscard]] rhi::resource::Texture* getTexture(RDGTextureHandle texture) const noexcept;

    /// @brief Resolves a buffer handle to its physical RHI buffer.
    /// @param[in] buffer Handle declared by the executing pass.
    /// @return Physical buffer, or `nullptr` if the handle is stale, the buffer was never materialized, or the bound
    ///         pass did not declare it.
    [[nodiscard]] rhi::resource::Buffer* getBuffer(RDGBufferHandle buffer) const noexcept;

    /// @brief Resolves an acceleration structure handle to its imported RHI structure.
    /// @param[in] accelStruct Handle declared by the executing pass.
    /// @return Physical acceleration structure, or `nullptr` if the handle is stale or the bound pass did not declare
    ///         it.
    [[nodiscard]] rhi::resource::RayTracingAccelerationStructure*
        getAccelStruct(RDGAccelStructHandle accelStruct) const noexcept;

    /// @brief Resolves a deferred SRV handle to the view created during compile.
    /// @param[in] srv SRV handle declared during setup.
    /// @return Physical SRV, or `nullptr` if the handle is stale, its parent was culled, or the bound pass did not
    ///         declare its parent.
    [[nodiscard]] rhi::view::ShaderResourceView* getSRV(RDGSRVHandle srv) const noexcept;

    /// @brief Resolves a deferred UAV handle to the view created during compile.
    /// @param[in] uav UAV handle declared during setup.
    /// @return Physical UAV, or `nullptr` if the handle is stale, its parent was culled, or the bound pass did not
    ///         declare its parent.
    [[nodiscard]] rhi::view::UnorderedAccessView* getUAV(RDGUAVHandle uav) const noexcept;

private:
    /// @brief Checks the bound pass declared a resource (always true when ungated or without RDG validation).
    /// @param[in] resourceKind Category of the resource.
    /// @param[in] resourceIndex Frame-local node index of the resource.
    /// @return True if the resource may be resolved.
    [[nodiscard]] bool isAccessAllowed(RDGResourceKind resourceKind, gp::UInt32 resourceIndex) const noexcept;

private:
    const RDGBuilder* m_builder{ nullptr };
    const RDGPassNode* m_pass{ nullptr };
};

}   // namespace gp::rdg
