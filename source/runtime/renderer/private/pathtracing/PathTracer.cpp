// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "pathtracing/PathTracer.hpp"
#include "resources/GeometryPool.hpp"

namespace gp::renderer
{

PathTracerGeometryBda capturePathTracerGeometryBda(const GeometryPool& pool) noexcept
{
    PathTracerGeometryBda bda{};
    for (UInt32 i = 0u; i < 12u; ++i)
    {
        bda.addresses[i] = pool.getBufferDeviceAddress(static_cast<GeometryArena>(i));
    }
    return bda;
}

}   // namespace gp::renderer
