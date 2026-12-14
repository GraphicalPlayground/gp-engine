// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "core/RDGEnums.hpp"
#include "CoreMinimal.hpp"   // IWYU pragma: keep
#include "RDGBase.hpp"       // IWYU pragma: keep
#include "sync/SyncForward.hpp"

namespace gp::rdg
{

/// @brief Checks whether passes flagged `RDGPassFlags::AsyncCompute` may run on the async compute queue.
/// @details True only when the active RHI reports `supportsAsyncCompute`, `r.RDG.AsyncCompute` is non-zero, and no
///          serialized debug mode is active (`isSerializedExecutionEnabled()`).
///          Otherwise every pass falls back to the graphics queue and the graph compiles exactly as single-queue.
/// @note Sampled once per compile (Stage B), so toggling the CVar takes effect on the next graph.
/// @return True if async compute scheduling is active.
[[nodiscard]] GP_RDG_API bool isAsyncComputeEnabled() noexcept;

/// @brief Resolves the hardware queue a live pass executes on.
/// @details A pass runs on `PipelineStage::AsyncCompute` only when it is flagged `AsyncCompute`, is not a raster pass
///          (render passes exist only on the graphics queue), and async compute is enabled. Everything else runs on
///          `PipelineStage::Graphics`.
/// @param[in] flags Pass flags declared at `addPass()`.
/// @param[in] isAsyncEnabled Result of `isAsyncComputeEnabled()` for this compile.
/// @return Single-bit pipeline the pass, its prologue, and its barrier halves are recorded on.
[[nodiscard]] GP_RDG_API rhi::sync::PipelineStage resolvePassPipeline(RDGPassFlags flags, bool isAsyncEnabled) noexcept;

}   // namespace gp::rdg
