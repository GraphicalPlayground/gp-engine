// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "gi/GiSceneExtension.hpp"
#include "builder/RDGBuilder.hpp"
#include "console/AutoConsoleVariable.hpp"
#include "gi/GiSceneData.hpp"
#include "scene/RenderView.hpp"
#include "sync/SyncEnums.hpp"

namespace gp::renderer
{

namespace
{

/// @brief Global illumination method console variable (`None`, `SSGI`, `Dynamic`, or `PathTraced`).
gp::console::AutoConsoleVariable<gp::console::ConsoleString> g_cvarGiMethod(
    "r.Gi.Method", "Dynamic", "Global illumination method: None (SSAO + sky IBL), SSGI, Dynamic, or PathTraced."
);

/// @brief Converts an ASCII character to lowercase without locale dependency.
/// @param[in] ch Input character.
/// @return Lowercase ASCII character.
[[nodiscard]] constexpr char toAsciiLower(const char ch) noexcept
{
    return (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch + ('a' - 'A')) : ch;
}

/// @brief Performs a case-insensitive ASCII equality check between two string views.
/// @param[in] lhs First string view.
/// @param[in] rhs Second string view.
/// @return True when lengths match and every ASCII character matches ignoring case.
[[nodiscard]] bool equalsAsciiIgnoreCase(const gp::StringView lhs, const gp::StringView rhs) noexcept
{
    if (lhs.size() != rhs.size())
    {
        return false;
    }
    for (USize i = 0u; i < lhs.size(); ++i)
    {
        if (toAsciiLower(lhs[i]) != toAsciiLower(rhs[i]))
        {
            return false;
        }
    }
    return true;
}

/// @brief Strips leading and trailing ASCII whitespace from `text`.
/// @param[in] text Input string view.
/// @return Trimmed view.
[[nodiscard]] gp::StringView trimAsciiWhitespace(const gp::StringView text) noexcept
{
    USize begin = 0u;
    USize end = text.size();
    while (begin < end && (text[begin] == ' ' || text[begin] == '\t' || text[begin] == '\r' || text[begin] == '\n'))
    {
        ++begin;
    }
    while (end > begin &&
           (text[end - 1u] == ' ' || text[end - 1u] == '\t' || text[end - 1u] == '\r' || text[end - 1u] == '\n'))
    {
        --end;
    }
    return text.substr(begin, end - begin);
}

}   // namespace

const char* toString(const GiMethod method) noexcept
{
    switch (method)
    {
    case GiMethod::None:
        return "None";
    case GiMethod::SSGI:
        return "SSGI";
    case GiMethod::Dynamic:
        return "Dynamic";
    case GiMethod::PathTraced:
        return "PathTraced";
    default:
        break;
    }
    return "None";
}

bool tryParseGiMethod(const gp::StringView text, GiMethod& outMethod) noexcept
{
    const gp::StringView trimmed = trimAsciiWhitespace(text);
    if (trimmed.isEmpty())
    {
        return false;
    }

    if (equalsAsciiIgnoreCase(trimmed, "None") || equalsAsciiIgnoreCase(trimmed, "Off") || trimmed == "0")
    {
        outMethod = GiMethod::None;
        return true;
    }
    if (equalsAsciiIgnoreCase(trimmed, "SSGI") || trimmed == "1")
    {
        outMethod = GiMethod::SSGI;
        return true;
    }
    if (equalsAsciiIgnoreCase(trimmed, "Dynamic") || trimmed == "2")
    {
        outMethod = GiMethod::Dynamic;
        return true;
    }
    if (equalsAsciiIgnoreCase(trimmed, "PathTraced") || trimmed == "3")
    {
        outMethod = GiMethod::PathTraced;
        return true;
    }
    return false;
}

GiMethod getConfiguredGiMethod() noexcept
{
    const gp::console::ConsoleString rawValue = g_cvarGiMethod.getValueOnRenderThread();
    GiMethod parsed = GiMethod::None;
    if (tryParseGiMethod(rawValue.view(), parsed))
    {
        return parsed;
    }
    return GiMethod::None;
}

void setConfiguredGiMethod(const GiMethod method) noexcept
{
    static_cast<void>(g_cvarGiMethod.set(toString(method), gp::console::ConsoleVarSetBy::Console));
    gp::console::ConsoleManager::get().syncRenderThreadValues();
}

GiSceneExtension::GiSceneExtension() noexcept = default;

GiSceneExtension::~GiSceneExtension() noexcept
{
    release();
}

void GiSceneExtension::setMethod(const GiMethod method) noexcept
{
    if (m_method == method)
    {
        return;
    }

    // Release persistent GI state immediately when disabling GI, switching to path tracing, or changing between
    // incompatible stateful GI modes so no stale GPU/CPU resources linger across toggles.
    if (m_sceneData)
    {
        m_sceneData->release();
        m_sceneData.reset();
    }

    m_method = method;
    refreshStats();
}

GiMethod GiSceneExtension::getMethod() const noexcept
{
    return m_method;
}

bool GiSceneExtension::isSceneDataAllocated() const noexcept
{
    return m_sceneData != nullptr;
}

GiSceneData* GiSceneExtension::getSceneData() noexcept
{
    return m_sceneData.get();
}

const GiSceneData* GiSceneExtension::getSceneData() const noexcept
{
    return m_sceneData.get();
}

const GiSceneStats& GiSceneExtension::getStats() const noexcept
{
    return m_stats;
}

void GiSceneExtension::onSceneUpdate(
    const RenderScene& scene, const GpuResourceManager& resources, const GpuScene& gpuScene
) noexcept
{
    if (!requiresGiSceneState(m_method))
    {
        if (m_sceneData)
        {
            m_sceneData->release();
            m_sceneData.reset();
        }
        refreshStats();
        return;
    }

    if (!m_sceneData || m_sceneData->getMethod() != m_method)
    {
        if (m_sceneData)
        {
            m_sceneData->release();
            m_sceneData.reset();
        }
        m_sceneData = gp::makeUnique<GiSceneData>(m_method);
        ++m_allocationGeneration;
    }

    m_sceneData->syncFromScene(scene, resources, gpuScene);
    refreshStats();
}

void GiSceneExtension::preRender(gp::rdg::RDGBuilder& builder, const gp::ConstVectorView<RenderView> views) noexcept
{
    using gp::rhi::sync::ResourceAccess;

    GiFrameData& frameData = builder.getBlackboard().create<GiFrameData>();
    frameData.method = m_method;
    frameData.frameIndex = builder.getFrameIndex();
    frameData.viewCount = static_cast<UInt32>(views.size());

    if (!m_sceneData || !requiresGiSceneState(m_method))
    {
        frameData.isActive = false;
        frameData.sceneData = nullptr;
        return;
    }

    m_sceneData->updateViews(views, builder.getFrameIndex());

    frameData.isActive = true;
    frameData.trackedInstanceCount = static_cast<UInt32>(m_sceneData->getTrackedInstances().size());
    frameData.dirtyBoundsCount = static_cast<UInt32>(m_sceneData->getDirtyBounds().size());
    frameData.sceneData = m_sceneData.get();

    gp::rhi::resource::Buffer* const stateBuffer = m_sceneData->getSceneStateBuffer();
    if (stateBuffer != nullptr)
    {
        frameData.sceneStateBuffer = builder.importExternalBuffer(
            "GiSceneState", stateBuffer, ResourceAccess::SRVCompute, ResourceAccess::SRVCompute
        );
    }

    refreshStats();
}

void GiSceneExtension::postRender(gp::rdg::RDGBuilder& builder) noexcept
{
    if (m_sceneData)
    {
        static_cast<void>(m_sceneData->pruneStaleViews(builder.getFrameIndex()));
    }
    refreshStats();
}

void GiSceneExtension::release() noexcept
{
    if (m_sceneData)
    {
        m_sceneData->release();
        m_sceneData.reset();
    }
    refreshStats();
}

void GiSceneExtension::refreshStats() noexcept
{
    m_stats.activeMethod = m_method;
    m_stats.isSceneDataAllocated = (m_sceneData != nullptr);
    m_stats.hasGpuStateBuffer = (m_sceneData != nullptr) && (m_sceneData->getSceneStateBuffer() != nullptr);
    m_stats.trackedInstanceCount = m_sceneData ? static_cast<UInt32>(m_sceneData->getTrackedInstances().size()) : 0u;
    m_stats.dirtyBoundsCount = m_sceneData ? static_cast<UInt32>(m_sceneData->getDirtyBounds().size()) : 0u;
    m_stats.viewStateCount = m_sceneData ? m_sceneData->getViewStateCount() : 0u;
    m_stats.allocationGeneration = m_allocationGeneration;
}

}   // namespace gp::renderer
