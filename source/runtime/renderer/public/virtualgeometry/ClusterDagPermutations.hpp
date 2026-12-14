// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "scene/PackedView.hpp"
#include "shaders/RDGShaderPermutation.hpp"
#include "virtualgeometry/ClusterCulling.hpp"

namespace gp::renderer
{

/// @brief Specialization constant ID 0: enables frustum culling in `ClusterDagTraverse.hlsl`.
GP_SHADER_SPECIALIZATION_BOOL(ClusterDagSpecFrustum);

/// @brief Specialization constant ID 1: enables cluster normal-cone backface culling in `ClusterDagTraverse.hlsl`.
GP_SHADER_SPECIALIZATION_BOOL(ClusterDagSpecNormalCone);

/// @brief Specialization constant ID 2: enables Two-Pass Reverse-Z Hi-Z occlusion culling in `ClusterDagTraverse.hlsl`.
GP_SHADER_SPECIALIZATION_BOOL(ClusterDagSpecHzb);

/// @brief Specialization constant ID 3: enables subpixel cluster culling in `ClusterDagTraverse.hlsl`.
GP_SHADER_SPECIALIZATION_BOOL(ClusterDagSpecSubpixel);

/// @brief Specialization constant ID 4: routes software-rasterized clusters out of hardware draw args.
GP_SHADER_SPECIALIZATION_BOOL(ClusterDagSpecSplitSwRaster);

/// @brief Specialization constant ID 5: enables paged cluster residency checks and page-range streaming feedback.
GP_SHADER_SPECIALIZATION_BOOL(ClusterDagSpecPageStreaming);

/// @brief Specialization constant ID 6: when `0`, all views share identical cull flags so runtime
/// `PackedView::cullFlags`
///        branches fold away completely; when `1`, views in a multi-view batch differ and are tested per view.
GP_SHADER_SPECIALIZATION_BOOL(ClusterDagSpecPerViewCullFlags);

/// @brief Specialization constant ID 7: selects Pass 2 (`1`) vs Pass 1 (`0`) occlusion deferral / disoccluded emission.
GP_SHADER_SPECIALIZATION_BOOL(ClusterDagSpecIsPass2);

/// @brief Bounded specialization domain of `ClusterDagTraverse.hlsl`.
/// @details Compiles to a single SPIR-V shader (`kCompilePermutationCount == 1`) with 8 ordered 32-bit Vulkan
///          specialization constants (`[[vk::constant_id(0)]] .. [[vk::constant_id(7)]]`), yielding at most
///          `2^8 = 256` specialized pipeline variants created lazily on demand.
using ClusterDagTraverseDomain = gp::rdg::ShaderPermutationDomain<
    ClusterDagSpecFrustum,
    ClusterDagSpecNormalCone,
    ClusterDagSpecHzb,
    ClusterDagSpecSubpixel,
    ClusterDagSpecSplitSwRaster,
    ClusterDagSpecPageStreaming,
    ClusterDagSpecPerViewCullFlags,
    ClusterDagSpecIsPass2>;

static_assert(ClusterDagTraverseDomain::kCompilePermutationCount == 1u);
static_assert(ClusterDagTraverseDomain::kSpecializationCount == 8u);
static_assert(ClusterDagTraverseDomain::kSpecializationVariantCount == 256u);

/// @brief Builds the specialization domain for a `ClusterDagTraverse.hlsl` dispatch over `views`.
/// @details Computes the union and intersection of `PackedView::cullFlags` across all views. Any flag disabled across
///          every view specializes to `0`, dead-code eliminating its test and resource fetches. When all views share
///          identical flags (`viewCount <= 1` or `unionFlags == commonFlags`), `ClusterDagSpecPerViewCullFlags` is
///          `false` so the shader eliminates every runtime `cullFlags` branch completely.
/// @param[in] views Views traversed by this dispatch (may be null when `viewCount == 0`).
/// @param[in] viewCount Number of entries in `views`.
/// @param[in] pass Pass 1 or Pass 2 of Two-Pass occlusion culling.
/// @return Specialized domain vector for this dispatch.
[[nodiscard]] constexpr ClusterDagTraverseDomain makeClusterDagTraverseDomain(
    const rendercore::PackedView* const views, const gp::UInt32 viewCount, const CullPass pass
) noexcept
{
    gp::UInt32 unionFlags = 0u;
    gp::UInt32 commonFlags = 0xFFFFFFFFu;
    if (views != nullptr && viewCount > 0u)
    {
        for (gp::UInt32 i = 0u; i < viewCount; ++i)
        {
            unionFlags |= views[i].cullFlags;
            commonFlags &= views[i].cullFlags;
        }
    }
    else
    {
        commonFlags = 0u;
    }

    const bool hasPerViewFlags = (viewCount > 1u) && (unionFlags != commonFlags);
    ClusterDagTraverseDomain domain{};
    domain.set<ClusterDagSpecFrustum>((unionFlags & static_cast<gp::UInt32>(ClusterCullFlags::Frustum)) != 0u);
    domain.set<ClusterDagSpecNormalCone>((unionFlags & static_cast<gp::UInt32>(ClusterCullFlags::NormalCone)) != 0u);
    domain.set<ClusterDagSpecHzb>((unionFlags & static_cast<gp::UInt32>(ClusterCullFlags::HZB)) != 0u);
    domain.set<ClusterDagSpecSubpixel>((unionFlags & static_cast<gp::UInt32>(ClusterCullFlags::Subpixel)) != 0u);
    domain.set<ClusterDagSpecSplitSwRaster>(
        (unionFlags & static_cast<gp::UInt32>(ClusterCullFlags::SplitSwRaster)) != 0u
    );
    domain.set<ClusterDagSpecPageStreaming>(
        (unionFlags & static_cast<gp::UInt32>(ClusterCullFlags::PageStreaming)) != 0u
    );
    domain.set<ClusterDagSpecPerViewCullFlags>(hasPerViewFlags);
    domain.set<ClusterDagSpecIsPass2>(pass == CullPass::Pass2);
    return domain;
}

}   // namespace gp::renderer
