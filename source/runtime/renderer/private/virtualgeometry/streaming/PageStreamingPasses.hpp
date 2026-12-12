// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"   // IWYU pragma: keep
#include "deferred/DeferredRendererInternal.hpp"

namespace gp::renderer
{

class GeometryPagePool;
class PageStreamingManager;

}   // namespace gp::renderer

namespace gp::renderer::deferred
{

/// @brief Imports the geometry page pool, its residency table and the streaming feedback ring into `outCulling`.
/// @details Every slot the cluster DAG binds ends up valid: a missing pool, ring or `ClusterPageFixup` arena gets a
///          tiny transient stand-in so the shaders always see a bound buffer. `usePageStreaming` is set only when the
///          real pool, residency table, fixups and an active feedback ring all exist.
/// @param[in,out] builder Graph the buffers are imported into.
/// @param[in] pagePool Resident geometry page pool (may be invalid).
/// @param[in] pageStreamer Streaming manager owning the feedback ring, or null.
/// @param[in,out] outCulling Reads `clusterPageFixups`; receives `pagePoolBuffer`, `pageResidencyTable`,
///                `pageFeedbackRing`, their capacities, a fixup fallback and `usePageStreaming`.
void importPageStreaming(
    gp::rdg::RDGBuilder& builder,
    const GeometryPagePool& pagePool,
    PageStreamingManager* pageStreamer,
    CullingData& outCulling
) noexcept;

}   // namespace gp::renderer::deferred
