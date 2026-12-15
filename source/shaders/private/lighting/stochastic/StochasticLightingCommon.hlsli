// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#ifndef GP_STOCHASTIC_LIGHTING_COMMON_HLSLI
#define GP_STOCHASTIC_LIGHTING_COMMON_HLSLI

/// @brief Edge size in pixels of one shared stochastic lighting classification tile.
#define GP_STOCHASTIC_TILE_SIZE 8u

/// @brief Per-tile classification flags mirroring `gp::renderer::StochasticTileFlags`.
#define GP_STOCHASTIC_TILE_HAS_GEOMETRY (1u << 0u)
#define GP_STOCHASTIC_TILE_NEEDS_GI (1u << 1u)
#define GP_STOCHASTIC_TILE_NEEDS_REFLECTIONS (1u << 2u)
#define GP_STOCHASTIC_TILE_NEEDS_MANY_LIGHTS (1u << 3u)

/// @brief Counter buffer slots mirroring `gp::renderer::StochasticTileCounterSlot`.
#define GP_STOCHASTIC_COUNTER_GI 0u
#define GP_STOCHASTIC_COUNTER_REFLECTIONS 1u
#define GP_STOCHASTIC_COUNTER_MANY_LIGHTS 2u
#define GP_STOCHASTIC_COUNTER_GEOMETRY 3u

/// @brief Packs an 8x8 tile coordinate into one `uint`.
uint packStochasticTileCoord(uint2 tileCoord)
{
    return (tileCoord.x & 0xFFFFu) | ((tileCoord.y & 0xFFFFu) << 16u);
}

/// @brief Unpacks a packed `uint` back into an 8x8 tile coordinate.
uint2 unpackStochasticTileCoord(uint packed)
{
    return uint2(packed & 0xFFFFu, (packed >> 16u) & 0xFFFFu);
}

#endif   // GP_STOCHASTIC_LIGHTING_COMMON_HLSLI
