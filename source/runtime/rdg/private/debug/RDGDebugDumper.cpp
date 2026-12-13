// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "debug/RDGDebugDumper.hpp"
#include "builder/RDGBuilder.hpp"
#include "builder/RDGPass.hpp"
#include "console/AutoConsoleVariable.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "debug/RDGGraphSnapshot.hpp"
#include "logging/LogFormatter.hpp"
#include "platforms/base/system/FileSystem.hpp"
#include "platforms/base/system/Paths.hpp"
#include "resources/RDGResources.hpp"
#include "threading/atomics/Atomic.hpp"

namespace gp::rdg
{

namespace
{

/// @brief Set by `r.RDG.Dump`, cleared by the host when it dumps.
constinit gp::thread::Atomic<bool> g_isDumpRequested{ false };

gp::console::AutoConsoleCommand g_cmdRDGDump(
    "r.RDG.Dump",
    "Dumps the next executed render graph to <exe>/rdg-dump/ as GraphViz (.dot), Chrome/Perfetto timeline (.json) " "and a resource lifetime table (.txt).",
    []() noexcept -> void
{
    RDGDebugDumper::requestDump();
}
);

/// @brief Formatting scratch for numbers and file names.
using LineBuffer = gp::FixedString<255>;

/// @brief Appends `text`.
/// @param[out] out Destination.
/// @param[in] text Text to append.
void appendText(gp::String& out, const gp::StringView text) noexcept
{
    out.append(text);
}

/// @brief Appends `text` with `"` and `\` escaped (valid inside both DOT and JSON strings).
/// @param[out] out Destination.
/// @param[in] text Raw text.
void appendEscaped(gp::String& out, const gp::StringView text) noexcept
{
    for (const char ch: text)
    {
        if (ch == '"' || ch == '\\')
        {
            out.append(1u, '\\');
        }
        out.append(1u, ch);
    }
}

/// @brief Appends the decimal form of `value`, right-aligned to `width` characters.
/// @param[out] out Destination.
/// @param[in] value Number to append.
/// @param[in] width Minimum field width (0 = no padding).
void appendUInt(gp::String& out, const gp::UInt64 value, const gp::USize width = 0u) noexcept
{
    LineBuffer digits{};
    const gp::StringView text = gp::log::formatTo(digits, "{}", value);
    if (text.size() < width)
    {
        out.append(width - text.size(), ' ');
    }
    out.append(text);
}

/// @brief Returns whether `pass` survived culling.
/// @param[in] pass Pass node.
/// @return True if the pass has a compiled order.
[[nodiscard]] bool isLive(const RDGPassNode& pass) noexcept
{
    return pass.compiledOrder != kInvalidPassOrder;
}

/// @brief Returns whether `pass` runs on the async compute queue.
/// @param[in] pass Pass node.
/// @return True for async compute passes.
[[nodiscard]] bool isAsync(const RDGPassNode& pass) noexcept
{
    return pass.pipeline == rhi::sync::PipelineStage::AsyncCompute;
}

/// @brief Returns the one-letter tag of a resource kind (DOT id prefix and table column).
/// @param[in] kind Resource kind.
/// @return `t`, `b` or `a`.
[[nodiscard]] char resourcePrefix(const RDGResourceKind kind) noexcept
{
    switch (kind)
    {
    case RDGResourceKind::Texture:
        return 't';
    case RDGResourceKind::Buffer:
        return 'b';
    case RDGResourceKind::AccelStruct:
        return 'a';
    default:
        break;
    }
    return '?';
}

/// @brief Returns the label of a lifetime class.
/// @param[in] lifetime Lifetime class.
/// @return Lowercase label.
[[nodiscard]] gp::StringView lifetimeLabel(const RDGResourceLifetime lifetime) noexcept
{
    switch (lifetime)
    {
    case RDGResourceLifetime::Transient:
        return "transient";
    case RDGResourceLifetime::External:
        return "external";
    case RDGResourceLifetime::Extracted:
        return "extracted";
    default:
        break;
    }
    return "?";
}

/// @brief Appends the DOT node id of a resource (`t3`, `b0`, ...).
/// @param[out] out Destination.
/// @param[in] edge Access edge naming the resource.
void appendResourceId(gp::String& out, const RDGResourceAccessEdge& edge) noexcept
{
    out.append(1u, resourcePrefix(edge.resourceKind));
    appendUInt(out, edge.resourceIndex);
}

/// @brief Name and lifetime of one graph resource, independent of its kind.
struct ResourceInfo
{
    gp::Name name{};
    RDGResourceLifetime lifetime{ RDGResourceLifetime::Transient };
};

/// @brief Looks up a resource by kind and declaration index.
/// @param[in] builder Builder owning the graph.
/// @param[in] kind Resource kind.
/// @param[in] index Declaration index.
/// @return Name and lifetime, or an empty name if the resource is unknown.
[[nodiscard]] ResourceInfo
    getResourceInfo(const RDGBuilder& builder, const RDGResourceKind kind, const gp::UInt32 index) noexcept
{
    const gp::UInt16 epoch = builder.getGraphEpoch();
    switch (kind)
    {
    case RDGResourceKind::Texture:
    {
        const RDGTextureNode* const node = builder.getTextureNode(RDGTextureHandle::make(index, epoch));
        return node != nullptr ? ResourceInfo{ node->name, node->lifetime } : ResourceInfo{};
    }
    case RDGResourceKind::Buffer:
    {
        const RDGBufferNode* const node = builder.getBufferNode(RDGBufferHandle::make(index, epoch));
        return node != nullptr ? ResourceInfo{ node->name, node->lifetime } : ResourceInfo{};
    }
    case RDGResourceKind::AccelStruct:
    {
        const RDGAccelStructNode* const node = builder.getAccelStructNode(RDGAccelStructHandle::make(index, epoch));
        return node != nullptr ? ResourceInfo{ node->name, node->lifetime } : ResourceInfo{};
    }
    default:
        break;
    }
    return {};
}

/// @brief Returns the pass at declaration `index`.
/// @param[in] builder Builder owning the graph.
/// @param[in] index Declaration index.
/// @return Pass node, or `nullptr` if out of range.
[[nodiscard]] const RDGPassNode* getPass(const RDGBuilder& builder, const gp::UInt32 index) noexcept
{
    return builder.getPassNode(RDGPassHandle::make(index, builder.getGraphEpoch()));
}

/// @brief Emits the DOT node of a resource the first time an edge references it.
/// @param[out] out Destination.
/// @param[in,out] emitted Keys of resources already emitted.
/// @param[in] builder Builder owning the graph.
/// @param[in] edge Access edge naming the resource.
void appendResourceNodeOnce(
    gp::String& out, gp::Vector<gp::UInt64>& emitted, const RDGBuilder& builder, const RDGResourceAccessEdge& edge
) noexcept
{
    const gp::UInt64 key = (static_cast<gp::UInt64>(edge.resourceKind) << 32u) | edge.resourceIndex;
    for (const gp::UInt64 existing: emitted)
    {
        if (existing == key)
        {
            return;
        }
    }
    emitted.pushBack(key);

    const ResourceInfo info = getResourceInfo(builder, edge.resourceKind, edge.resourceIndex);
    appendText(out, "  ");
    appendResourceId(out, edge);
    appendText(out, " [shape=ellipse, label=\"");
    appendEscaped(out, info.name.baseCString());
    appendText(out, "\"");
    if (info.lifetime == RDGResourceLifetime::External)
    {
        appendText(out, ", style=bold");
    }
    else if (info.lifetime == RDGResourceLifetime::Extracted)
    {
        appendText(out, ", peripheries=2");
    }
    appendText(out, "];\n");
}

}   // namespace

void RDGDebugDumper::writeGraphViz(const RDGBuilder& builder, gp::String& out) noexcept
{
    appendText(out, "digraph RDG {\n  rankdir=LR;\n  node [fontname=\"Consolas\"];\n");
    appendText(out, "  // live graphics: blue, live async compute: orange, culled: grey dashed\n");
    gp::Vector<gp::UInt64> emittedResources{};
    for (gp::UInt32 index = 0u; index < builder.getPassCount(); ++index)
    {
        const RDGPassNode* const pass = getPass(builder, index);
        if (pass == nullptr)
        {
            continue;
        }
        appendText(out, "  p");
        appendUInt(out, index);
        appendText(out, " [shape=box, label=\"");
        appendEscaped(out, pass->name.baseCString());
        if (!isLive(*pass))
        {
            appendText(out, "\\n(culled)\", style=\"filled,dashed\", fillcolor=\"#d9d9d9\", fontcolor=\"#737373\"");
            appendText(out, ", class=\"culled\"];\n");
        }
        else
        {
            appendText(out, "\\n#");
            appendUInt(out, pass->compiledOrder);
            appendText(out, " wave ");
            appendUInt(out, pass->waveLevel);
            appendText(
                out,
                isAsync(*pass) ? "\", style=filled, fillcolor=\"#fdae6b\", class=\"async\"];\n"
                               : "\", style=filled, fillcolor=\"#9ecae1\", class=\"live\"];\n"
            );
        }

        for (const RDGResourceAccessEdge& edge: pass->reads)
        {
            appendResourceNodeOnce(out, emittedResources, builder, edge);
            appendText(out, "  ");
            appendResourceId(out, edge);
            appendText(out, " -> p");
            appendUInt(out, index);
            appendText(out, ";\n");
        }
        for (const RDGResourceAccessEdge& edge: pass->writes)
        {
            appendResourceNodeOnce(out, emittedResources, builder, edge);
            appendText(out, "  p");
            appendUInt(out, index);
            appendText(out, " -> ");
            appendResourceId(out, edge);
            appendText(out, " [color=\"#de2d26\"];\n");
        }
    }
    appendText(out, "}\n");
}

void RDGDebugDumper::writeTimelineJson(const RDGBuilder& builder, gp::String& out) noexcept
{
    // One fixed slot per compiled pass; tid 0 = graphics queue, tid 1 = async compute queue.
    constexpr gp::UInt32 kSlotUs = 100u;
    appendText(out, "{\"traceEvents\":[\n");
    appendText(out, "{\"name\":\"thread_name\",\"ph\":\"M\",\"pid\":0,\"tid\":0,\"args\":{\"name\":\"Graphics\"}},\n");
    appendText(out, "{\"name\":\"thread_name\",\"ph\":\"M\",\"pid\":0,\"tid\":1,\"args\":{\"name\":\"AsyncCompute\"}}");
    const RDGCompiledGraph& graph = builder.getCompiledGraph();
    for (gp::UInt32 order = 0u; order < graph.livePassCount; ++order)
    {
        const RDGPassNode* const pass = getPass(builder, graph.passOrder[order]);
        if (pass == nullptr)
        {
            continue;
        }
        appendText(out, ",\n{\"name\":\"");
        appendEscaped(out, pass->name.baseCString());
        appendText(out, "\",\"cat\":\"RDG\",\"ph\":\"X\",\"pid\":0,\"tid\":");
        appendUInt(out, isAsync(*pass) ? 1u : 0u);
        appendText(out, ",\"ts\":");
        appendUInt(out, static_cast<gp::UInt64>(order) * kSlotUs);
        appendText(out, ",\"dur\":");
        appendUInt(out, kSlotUs);
        appendText(out, ",\"args\":{\"order\":");
        appendUInt(out, order);
        appendText(out, ",\"wave\":");
        appendUInt(out, pass->waveLevel);
        appendText(out, ",\"reads\":");
        appendUInt(out, pass->reads.size());
        appendText(out, ",\"writes\":");
        appendUInt(out, pass->writes.size());
        appendText(out, "}}");
    }
    appendText(out, "\n]}\n");
}

void RDGDebugDumper::writeLifetimeTable(const RDGBuilder& builder, gp::String& out) noexcept
{
    const RDGCompiledGraph& graph = builder.getCompiledGraph();

    /// @brief First and last compiled order touching one resource.
    struct Span
    {
        RDGResourceKind kind{ RDGResourceKind::Texture };
        gp::UInt32 index{ 0u };
        gp::UInt32 first{ 0u };
        gp::UInt32 last{ 0u };
    };

    gp::Vector<Span> spans{};
    const auto touch = [&spans](const RDGResourceAccessEdge& edge, const gp::UInt32 order) -> void
    {
        for (Span& span: spans)
        {
            if (span.kind == edge.resourceKind && span.index == edge.resourceIndex)
            {
                // Passes are visited in compiled order, so only the end moves.
                span.last = order;
                return;
            }
        }
        spans.pushBack(Span{ edge.resourceKind, edge.resourceIndex, order, order });
    };
    for (gp::UInt32 order = 0u; order < graph.livePassCount; ++order)
    {
        const RDGPassNode* const pass = getPass(builder, graph.passOrder[order]);
        if (pass == nullptr)
        {
            continue;
        }
        for (const RDGResourceAccessEdge& edge: pass->reads)
        {
            touch(edge, order);
        }
        for (const RDGResourceAccessEdge& edge: pass->writes)
        {
            touch(edge, order);
        }
    }

    constexpr gp::USize kNameWidth = 32u;
    appendText(out, "RDG resource lifetimes (");
    appendUInt(out, graph.livePassCount);
    appendText(out, " live passes, '#' = alive)\n");
    appendText(out, "Resource                         Kind Lifetime   First   Last  Timeline\n");
    for (const Span& span: spans)
    {
        const ResourceInfo info = getResourceInfo(builder, span.kind, span.index);
        const gp::StringView fullName = info.name.baseCString();
        const gp::StringView name = fullName.substr(0u, fullName.size() < kNameWidth ? fullName.size() : kNameWidth);
        out.append(name);
        out.append(kNameWidth + 1u - name.size(), ' ');
        out.append(1u, resourcePrefix(span.kind));
        out.append(4u, ' ');
        const gp::StringView lifetime = lifetimeLabel(info.lifetime);
        out.append(lifetime);
        out.append(11u - lifetime.size(), ' ');
        appendUInt(out, span.first, 5u);
        appendUInt(out, span.last, 7u);
        out.append(2u, ' ');
        for (gp::UInt32 order = 0u; order < graph.livePassCount; ++order)
        {
            out.append(1u, (order >= span.first && order <= span.last) ? '#' : '.');
        }
        out.append(1u, '\n');
    }
}

void RDGDebugDumper::captureSnapshot(
    const RDGBuilder& builder, const gp::UInt64 frameIndex, RDGGraphSnapshot& out
) noexcept
{
    const RDGCompiledGraph& graph = builder.getCompiledGraph();
    out.frameIndex = frameIndex;
    out.livePassCount = graph.livePassCount;
    out.waveCount = graph.waveCount;
    out.gpuFrameSpanMilliseconds = -1.0f;
    out.passes.clear();
    out.accesses.clear();
    out.scopes.clear();
    for (const RDGEventScope& scope: builder.getEventScopes().getScopes())
    {
        RDGSnapshotScope entry{};
        entry.scope = scope;
        out.scopes.pushBack(entry);
    }

    const auto appendPass = [&builder, &out](const RDGPassNode& pass) -> void
    {
        RDGSnapshotPass entry{};
        entry.name = pass.name;
        entry.flags = pass.flags;
        entry.compiledOrder = pass.compiledOrder;
        entry.waveLevel = pass.waveLevel;
        entry.barrierCount = static_cast<gp::UInt32>(pass.prologueTransitionInfos.size());
        entry.accessOffset = static_cast<gp::UInt32>(out.accesses.size());
        entry.isAsyncCompute = isAsync(pass);
        entry.isMergedWithPrevious = pass.isMergedWithPrevious;
        entry.declarationIndex = pass.handle.getIndex();
        entry.eventScope = pass.eventScope;
        const auto appendAccess = [&builder, &out](const RDGResourceAccessEdge& edge, const bool isWrite) -> void
        {
            RDGSnapshotAccess access{};
            access.resourceIndex = edge.resourceIndex;
            access.resourceKind = edge.resourceKind;
            access.access = edge.access;
            access.isWrite = isWrite;
            const ResourceInfo info = getResourceInfo(builder, edge.resourceKind, edge.resourceIndex);
            access.resourceName = info.name;
            access.lifetime = info.lifetime;
            out.accesses.pushBack(access);
        };
        for (const RDGResourceAccessEdge& edge: pass.reads)
        {
            appendAccess(edge, false);
        }
        for (const RDGResourceAccessEdge& edge: pass.writes)
        {
            appendAccess(edge, true);
        }
        entry.accessCount = static_cast<gp::UInt32>(out.accesses.size()) - entry.accessOffset;
        out.passes.pushBack(entry);
    };

    for (gp::UInt32 order = 0u; order < graph.livePassCount; ++order)
    {
        const RDGPassNode* const pass = getPass(builder, graph.passOrder[order]);
        if (pass != nullptr)
        {
            appendPass(*pass);
        }
    }
    for (gp::UInt32 index = 0u; index < builder.getPassCount(); ++index)
    {
        const RDGPassNode* const pass = getPass(builder, index);
        if (pass != nullptr && !isLive(*pass))
        {
            appendPass(*pass);
        }
    }
}

bool RDGDebugDumper::dumpToDirectory(
    const RDGBuilder& builder, const gp::StringView directory, const gp::UInt64 frameIndex
) noexcept
{
    if (!gp::platform::FileSystem::createDirectoryTree(directory).hasValue())
    {
        return false;
    }
    gp::String text{};
    LineBuffer fileName{};
    bool isWritten = true;

    writeGraphViz(builder, text);
    isWritten &=
        gp::platform::FileSystem::writeAllText(
            gp::platform::Paths::combine(directory, gp::log::formatTo(fileName, "rdg-{}.dot", frameIndex)).view(),
            text.view()
        )
            .hasValue();

    text.clear();
    writeTimelineJson(builder, text);
    isWritten &=
        gp::platform::FileSystem::writeAllText(
            gp::platform::Paths::combine(directory, gp::log::formatTo(fileName, "rdg-{}.json", frameIndex)).view(),
            text.view()
        )
            .hasValue();

    text.clear();
    writeLifetimeTable(builder, text);
    isWritten &=
        gp::platform::FileSystem::writeAllText(
            gp::platform::Paths::combine(directory, gp::log::formatTo(fileName, "rdg-{}.txt", frameIndex)).view(),
            text.view()
        )
            .hasValue();
    return isWritten;
}

void RDGDebugDumper::requestDump() noexcept
{
    g_isDumpRequested.store(true, gp::MemoryOrder::Release);
}

bool RDGDebugDumper::consumeDumpRequest() noexcept
{
    return g_isDumpRequested.exchange(false, gp::MemoryOrder::AcqRel);
}

}   // namespace gp::rdg
