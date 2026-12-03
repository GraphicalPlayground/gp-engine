// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/strings/String.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "RDGBase.hpp"
#include "RDGForward.hpp"

namespace gp::rdg
{

/// @brief Turns a compiled render graph into three human-readable views for debugging.
/// @details All writers read the builder between `compile()` and `endGraph()`; they never mutate it.
///          - **GraphViz (`.dot`):** passes as boxes (live graphics blue, live async compute orange, culled grey and
///            dashed), resources as ellipses (external bold, extracted double-bordered), read edges resource -> pass
///            and write edges pass -> resource.
///          - **Timeline (`.json`):** Chrome trace / Perfetto format, one track per queue. Time is the logical
///            compiled order (one unit per pass), not GPU time; measured GPU time comes from the per-pass
///            breadcrumbs that `GPUProfiler` consumes.
///          - **Lifetime table (`.txt`):** one row per resource with its first/last live use and an ASCII bar over the
///            compiled order.
///
///          The `r.RDG.Dump` console command requests a dump of the next frame `RDGHost` executes.
/// @note Debug tooling: allocates freely and is not meant for the per-frame hot path.
class GP_RDG_API RDGDebugDumper final
{
public:
    /// @brief Appends the graph in GraphViz DOT format.
    /// @param[in] builder Builder holding a compiled graph.
    /// @param[out] out Receives the DOT text.
    static void writeGraphViz(const RDGBuilder& builder, gp::String& out) noexcept;

    /// @brief Appends the live passes as a Chrome trace / Perfetto JSON timeline.
    /// @param[in] builder Builder holding a compiled graph.
    /// @param[out] out Receives the JSON text.
    static void writeTimelineJson(const RDGBuilder& builder, gp::String& out) noexcept;

    /// @brief Appends an ASCII table of resource lifetimes over the compiled pass order.
    /// @param[in] builder Builder holding a compiled graph.
    /// @param[out] out Receives the table text.
    static void writeLifetimeTable(const RDGBuilder& builder, gp::String& out) noexcept;

    /// @brief Writes `rdg-<frame>.dot`, `rdg-<frame>.json` and `rdg-<frame>.txt` into `directory`.
    /// @param[in] builder Builder holding a compiled graph.
    /// @param[in] directory Output directory, created if missing.
    /// @param[in] frameIndex Frame number used in the file names.
    /// @return True if all three files were written.
    static bool dumpToDirectory(const RDGBuilder& builder, gp::StringView directory, gp::UInt64 frameIndex) noexcept;

    /// @brief Asks for a dump of the next executed frame (what `r.RDG.Dump` does).
    static void requestDump() noexcept;

    /// @brief Returns and clears a pending dump request.
    /// @return True if a dump was requested since the last call.
    [[nodiscard]] static bool consumeDumpRequest() noexcept;
};

}   // namespace gp::rdg
