// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"   // IWYU pragma: keep
#include "culling/CullingViewParams.hpp"
#include "culling/HzbPyramid.hpp"
#include "deferred/DeferredRendererInternal.hpp"
#include "memory/Memory.hpp"

namespace gp::renderer::deferred
{

/// @brief Builds the culling view of the frame's camera: the culling camera of `viewData`, its viewport and Hi-Z.
/// @details The camera is `viewData.cull*` (frozen while `settings.freezeCulling`); only the two matrices change
///          between Pass 1 (previous-frame Hi-Z) and Pass 2 (this frame's Pass-1 Hi-Z).
/// @param[in] viewData Frame view contract.
/// @param[in] viewProj View-projection culled against.
/// @param[in] hzbViewProj View-projection the bound Hi-Z was built with.
/// @return The view parameters.
[[nodiscard]] inline CullingViewParams makeMainCullingView(
    const DeferredViewData& viewData, const math::Matrix4x4F& viewProj, const math::Matrix4x4F& hzbViewProj
) noexcept
{
    CullingViewParams view{};
    view.viewProj = viewProj;
    view.hzbViewProj = hzbViewProj;
    gp::memory::copyMemory(view.cameraPosition, viewData.cullCameraPosition, sizeof(view.cameraPosition));
    view.tanHalfFov = viewData.cullTanHalfFov;
    view.viewportWidth = viewData.width;
    view.viewportHeight = viewData.height;
    view.hzbWidth = getHzbExtent(viewData.width);
    view.hzbHeight = getHzbExtent(viewData.height);
    view.hzbMipCount = computeHzbMipCount(view.hzbWidth, view.hzbHeight);
    return view;
}

}   // namespace gp::renderer::deferred
