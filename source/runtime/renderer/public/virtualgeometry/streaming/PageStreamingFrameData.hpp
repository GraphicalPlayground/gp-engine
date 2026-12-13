// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "builder/RDGBlackboard.hpp"
#include "core/RDGHandle.hpp"
#include "CoreMinimal.hpp"   // IWYU pragma: keep

namespace gp::renderer
{

/// @brief Virtual geometry page streaming bindings of one frame, published by `PageStreamingExtension::preRender`.
/// @details The culling stage binds these to the cluster DAG traversal (standing in transient fallbacks for any
///          missing one) and sets `isFeedbackWritten` when the traversal writes page requests into `feedbackRing`;
///          `PageStreamingExtension::postRender` then hands that ring slot to the streaming manager for readback.
struct PageStreamingFrameData
{
    GP_RDG_BLACKBOARD_STRUCT(PageStreamingFrameData);

    /// @brief Resident geometry pages (`GeometryPagePool::getPageBuffer()`), or invalid without a pool.
    gp::rdg::RDGBufferHandle pagePool{};

    /// @brief Virtual page to resident slot table (`GeometryPagePool::getResidencyBuffer()`), or invalid without a
    /// pool.
    gp::rdg::RDGBufferHandle residencyTable{};

    /// @brief Entry count of `residencyTable` (`0` without a pool).
    UInt32 residencyCapacity{ 0u };

    /// @brief This frame's GPU page request ring slot, or invalid without an active streaming manager.
    gp::rdg::RDGBufferHandle feedbackRing{};

    /// @brief Set by the pass that writes page requests into `feedbackRing` this frame.
    bool isFeedbackWritten{ false };

    /// @brief Checks whether the pool, its residency table and a feedback ring are all bound.
    /// @return True when the traversal can stream pages this frame.
    [[nodiscard]] bool canStream() const noexcept
    {
        return pagePool.isValid() && residencyTable.isValid() && feedbackRing.isValid();
    }
};

}   // namespace gp::renderer
