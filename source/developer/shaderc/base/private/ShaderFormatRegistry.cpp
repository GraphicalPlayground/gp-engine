// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "ShaderFormatRegistry.hpp"
#include "IShaderFormat.hpp"
#include "logging/LogMacros.hpp"
#include "threading/sync/SharedLock.hpp"
#include "threading/sync/UniqueLock.hpp"

namespace gp::shaderc
{

ShaderFormatRegistry& ShaderFormatRegistry::get() noexcept
{
    static ShaderFormatRegistry s_instance{};
    return s_instance;
}

bool ShaderFormatRegistry::registerFormat(IShaderFormat* const format) noexcept
{
    if (format == nullptr)
    {
        return false;
    }

    const ShaderTargetFormat target = format->getTargetFormat();
    if (!isValidShaderTargetFormat(target))
    {
        GP_LOG_ERROR(LogShaderC, "Rejected registration of shader format with invalid target enumerator.");
        return false;
    }

    gp::thread::UniqueLock<gp::thread::SharedMutex> lock(m_mutex);
    const gp::USize slot = static_cast<gp::USize>(target);
    if (m_formats[slot] != nullptr)
    {
        GP_LOG_WARNING(
            LogShaderC,
            "Shader target format '{}' is already registered; ignoring duplicate registration.",
            getShaderTargetFormatName(target)
        );
        return false;
    }

    m_formats[slot] = format;
    ++m_registeredCount;
    return true;
}

bool ShaderFormatRegistry::unregisterFormat(const ShaderTargetFormat targetFormat) noexcept
{
    if (!isValidShaderTargetFormat(targetFormat))
    {
        return false;
    }

    gp::thread::UniqueLock<gp::thread::SharedMutex> lock(m_mutex);
    const gp::USize slot = static_cast<gp::USize>(targetFormat);
    if (m_formats[slot] == nullptr)
    {
        return false;
    }

    m_formats[slot] = nullptr;
    --m_registeredCount;
    return true;
}

IShaderFormat* ShaderFormatRegistry::findFormat(const ShaderTargetFormat targetFormat) const noexcept
{
    if (!isValidShaderTargetFormat(targetFormat))
    {
        return nullptr;
    }

    gp::thread::SharedLock<gp::thread::SharedMutex> lock(m_mutex);
    return m_formats[static_cast<gp::USize>(targetFormat)];
}

bool ShaderFormatRegistry::isFormatRegistered(const ShaderTargetFormat targetFormat) const noexcept
{
    return findFormat(targetFormat) != nullptr;
}

void ShaderFormatRegistry::getRegisteredFormats(gp::Vector<ShaderTargetFormat>& outFormats) const noexcept
{
    outFormats.clear();
    gp::thread::SharedLock<gp::thread::SharedMutex> lock(m_mutex);
    outFormats.reserve(static_cast<gp::USize>(m_registeredCount));

    for (gp::USize i = 1u; i < kShaderTargetFormatCount; ++i)
    {
        if (m_formats[i] != nullptr)
        {
            outFormats.pushBack(static_cast<ShaderTargetFormat>(i));
        }
    }
}

gp::UInt32 ShaderFormatRegistry::getRegisteredCount() const noexcept
{
    gp::thread::SharedLock<gp::thread::SharedMutex> lock(m_mutex);
    return m_registeredCount;
}

void ShaderFormatRegistry::clear() noexcept
{
    gp::thread::UniqueLock<gp::thread::SharedMutex> lock(m_mutex);
    for (gp::USize i = 0u; i < kShaderTargetFormatCount; ++i)
    {
        m_formats[i] = nullptr;
    }
    m_registeredCount = 0u;
}

}   // namespace gp::shaderc
