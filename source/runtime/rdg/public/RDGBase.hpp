// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "logging/LogMacros.hpp"

/// @brief DLL export/import visibility macro for the persistent `rdg` runtime module.
#if GP_IS_MONOLITHIC
    #define GP_RDG_API
#else
    #if defined(GP_RDG_EXPORTS)
        #define GP_RDG_API GP_DLLEXPORT
    #else
        #define GP_RDG_API GP_DLLIMPORT
    #endif
#endif

/// @brief Controls whether RDG graph validation assertions and resource hazard diagnostics are compiled in.
/// @details Enabled by default in non-shipping builds so undeclared reads/writes, stale frame epochs, and
///          cross-queue lifetime violations fail immediately at pass registration or compile time.
#ifndef GP_ENABLE_RDG_VALIDATION
    #define GP_ENABLE_RDG_VALIDATION (!GP_BUILD_SHIPPING)
#endif

/// @brief Conditionally compiles expressions that depend on RDG validation instrumentation.
#if GP_ENABLE_RDG_VALIDATION
    #define GP_RDG_IF_VALIDATION(...) __VA_ARGS__
#else
    #define GP_RDG_IF_VALIDATION(...)
#endif

/// @brief Controls whether per-pass GPU breadcrumb scopes, profiler events, and debug dumpers are compiled in.
#ifndef GP_ENABLE_RDG_EVENTS
    #define GP_ENABLE_RDG_EVENTS (!GP_BUILD_SHIPPING)
#endif

/// @brief Conditionally compiles expressions that depend on RDG event and profiling instrumentation.
#if GP_ENABLE_RDG_EVENTS
    #define GP_RDG_IF_EVENTS(...) __VA_ARGS__
#else
    #define GP_RDG_IF_EVENTS(...)
#endif

namespace gp
{

/// @brief Built-in log category for Render Dependency Graph (RDG) compilation, pooling, execution, and hot-reload.
GP_DECLARE_EXPORTED_LOG_CATEGORY_EXTERN(GP_RDG_API, LogRDG);

}   // namespace gp

namespace gp::rdg
{

/// @brief Number of concurrent frames in flight buffered by RDG frame arenas and worker command pools.
inline constexpr gp::UInt32 kMaxFramesInFlight = 3u;

/// @brief Default page size in bytes for elastic per-frame RDG `PagedLinearAllocator` arenas (`64 KiB`).
inline constexpr gp::USize kDefaultFrameArenaPageBytes = 65536u;

/// @brief Default unused-frame age threshold before pooled RHI transient resources are evicted.
inline constexpr gp::UInt32 kDefaultPoolEvictFrameAge = 60u;

/// @brief Default VRAM page size in bytes for placed transient resource aliasing heaps (`128 MiB`).
inline constexpr gp::USize kDefaultTransientHeapBytes = 128u * 1024u * 1024u;

}   // namespace gp::rdg
