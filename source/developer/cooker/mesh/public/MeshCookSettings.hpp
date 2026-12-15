// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include <type_traits>

namespace gp::cooker
{

/// @brief Knobs of the mesh cooker that change its output (they are hashed into the DDC key).
struct MeshCookSettings
{
public:
    UInt32 maxLodCount{ 4u };              //<! LOD 0 included; clamped to `[1, 255]`.
    Float32 lodIndexRatio{ 0.5f };         //<! Target index count of LOD `n` = LOD 0 count * ratio^n.
    Float32 lodMaxRelativeError{ 0.1f };   //<! Simplifier error cap, relative to the mesh extents.
    Float32 lodMinReduction{ 0.85f };      //<! The chain stops when a LOD keeps more than this share of the previous.
    Float32 meshletConeWeight{ 0.25f };    //<! Trade-off between spatial and normal-cone compactness of meshlets.
    Float32 rtFallbackPercentTriangles{
        0.25f
    };   //<! Target triangle fraction `[0.01, 1.0]` for the cooked RT BLAS fallback LOD (`1.0` = LOD 0).
};

static_assert(std::is_trivially_copyable_v<MeshCookSettings>, "Settings are hashed as raw bytes.");

}   // namespace gp::cooker
