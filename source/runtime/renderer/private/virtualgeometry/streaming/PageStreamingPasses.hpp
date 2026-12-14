// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"   // IWYU pragma: keep
#include "deferred/DeferredRendererInternal.hpp"

namespace gp::renderer
{

struct PageStreamingFrameData;

}   // namespace gp::renderer

namespace gp::renderer::deferred
{

/// @brief Binds the frame's page streaming buffers (`PageStreamingExtension`) into `outCulling`.
/// @details Every slot the cluster DAG binds ends up valid: a missing pool, ring or `ClusterPageFixup` arena gets a
///          tiny transient stand-in so the shaders always see a bound buffer. `usePageStreaming` is set only when the
///          real pool, residency table, fixups and an active feedback ring all exist.
/// @param[in,out] builder Graph the fallback buffers are created in.
/// @param[in] streaming Bindings published by `PageStreamingExtension::preRender`, or null when no extension ran.
/// @param[in,out] outCulling Reads `clusterPageFixups`; receives `pagePoolBuffer`, `pageResidencyTable`,
///                `pageFeedbackRing`, their capacities, a fixup fallback and `usePageStreaming`.
void bindPageStreaming(
    gp::rdg::RDGBuilder& builder, const PageStreamingFrameData* streaming, CullingData& outCulling
) noexcept;

}   // namespace gp::renderer::deferred
