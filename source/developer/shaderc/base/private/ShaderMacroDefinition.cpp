// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "ShaderMacroDefinition.hpp"
#include "hashing/Sha256.hpp"
#include <algorithm>
#include <charconv>
#include <system_error>
#include <utility>

namespace gp::shaderc
{

namespace
{

/// @brief Formats a signed 32-bit integer into base-10 ASCII inside a stack buffer.
/// @param[in] value Integer to format.
/// @return Formatted `gp::String`.
[[nodiscard]] gp::String formatInt32(const gp::Int32 value) noexcept
{
    char buffer[16]{};
    const std::to_chars_result result = std::to_chars(buffer, buffer + sizeof(buffer), value);
    if (result.ec != std::errc{})
    {
        return gp::String("0");
    }
    const gp::USize length = static_cast<gp::USize>(result.ptr - buffer);
    return gp::String(gp::StringView(buffer, length));
}

/// @brief Streams a length-prefixed string view into `hasher` to prevent boundary collisions.
/// @param[in,out] hasher Active SHA-256 accumulator.
/// @param[in] text String view to stream.
void hashLengthPrefixedString(gp::hashing::Sha256& hasher, const gp::StringView text) noexcept
{
    const gp::UInt64 length = static_cast<gp::UInt64>(text.size());
    hasher.update(&length, sizeof(length));
    if (!text.isEmpty())
    {
        hasher.update(text.data(), text.size());
    }
}

/// @brief Streams a sorted slice of macros into `hasher`.
/// @param[in,out] hasher Active SHA-256 accumulator.
/// @param[in] macros Sorted, deduplicated macro list.
void hashSortedMacros(gp::hashing::Sha256& hasher, const gp::ConstVectorView<ShaderMacroDefinition> macros) noexcept
{
    const gp::UInt64 count = static_cast<gp::UInt64>(macros.size());
    hasher.update(&count, sizeof(count));
    for (const ShaderMacroDefinition& entry: macros)
    {
        hashLengthPrefixedString(hasher, entry.name.view());
        hashLengthPrefixedString(hasher, entry.value.view());
    }
}

}   // namespace

ShaderMacroDefinition::ShaderMacroDefinition(const gp::StringView inName, const gp::StringView inValue) noexcept
    : name(inName)
    , value(inValue)
{}

gp::String ShaderMacroDefinition::formatAsDefineString() const noexcept
{
    if (value.isEmpty())
    {
        return name;
    }

    gp::String formatted{};
    formatted.reserve(name.size() + value.size() + 1u);
    formatted.append(name.view());
    formatted.pushBack('=');
    formatted.append(value.view());
    return formatted;
}

bool ShaderMacroDefinition::operator==(const ShaderMacroDefinition& rhs) const noexcept
{
    return (name == rhs.name) && (value == rhs.value);
}

void ShaderMacroSet::define(const gp::StringView name, const gp::StringView value) noexcept
{
    if (name.isEmpty())
    {
        return;
    }

    for (ShaderMacroDefinition& entry: m_macros)
    {
        if (entry.name.view() == name)
        {
            entry.value = gp::String(value);
            return;
        }
    }

    if (!m_macros.isEmpty() && (m_macros.back().name.view() > name))
    {
        m_isSorted = false;
    }
    m_macros.emplaceBack(name, value);
}

void ShaderMacroSet::defineInt(const gp::StringView name, const gp::Int32 value) noexcept
{
    const gp::String formatted = formatInt32(value);
    define(name, formatted.view());
}

void ShaderMacroSet::defineBool(const gp::StringView name, const bool value) noexcept
{
    define(name, value ? gp::StringView("1") : gp::StringView("0"));
}

bool ShaderMacroSet::undefine(const gp::StringView name) noexcept
{
    if (name.isEmpty())
    {
        return false;
    }

    for (gp::USize i = 0u; i < m_macros.size(); ++i)
    {
        if (m_macros[i].name.view() == name)
        {
            m_macros.erase(m_macros.begin() + static_cast<gp::ISize>(i));
            return true;
        }
    }
    return false;
}

bool ShaderMacroSet::contains(const gp::StringView name) const noexcept
{
    gp::StringView ignored{};
    return findValue(name, ignored);
}

bool ShaderMacroSet::findValue(const gp::StringView name, gp::StringView& outValue) const noexcept
{
    if (name.isEmpty())
    {
        return false;
    }

    for (const ShaderMacroDefinition& entry: m_macros)
    {
        if (entry.name.view() == name)
        {
            outValue = entry.value.view();
            return true;
        }
    }
    return false;
}

void ShaderMacroSet::sortAndDeduplicate() noexcept
{
    if (m_isSorted || (m_macros.size() <= 1u))
    {
        m_isSorted = true;
        return;
    }

    std::stable_sort(
        m_macros.begin(),
        m_macros.end(),
        [](const ShaderMacroDefinition& lhs, const ShaderMacroDefinition& rhs) noexcept -> bool
    {
        return lhs.name.view() < rhs.name.view();
    }
    );

    gp::USize writeIndex = 0u;
    for (gp::USize readIndex = 0u; readIndex < m_macros.size(); ++readIndex)
    {
        if ((writeIndex > 0u) && (m_macros[writeIndex - 1u].name == m_macros[readIndex].name))
        {
            m_macros[writeIndex - 1u].value = std::move(m_macros[readIndex].value);
        }
        else
        {
            if (writeIndex != readIndex)
            {
                m_macros[writeIndex] = std::move(m_macros[readIndex]);
            }
            ++writeIndex;
        }
    }

    while (m_macros.size() > writeIndex)
    {
        m_macros.popBack();
    }
    m_isSorted = true;
}

void ShaderMacroSet::hashInto(gp::hashing::Sha256& hasher) const noexcept
{
    if (m_isSorted || (m_macros.size() <= 1u))
    {
        hashSortedMacros(hasher, gp::ConstVectorView<ShaderMacroDefinition>(m_macros));
        return;
    }

    ShaderMacroSet sortedCopy(*this);
    sortedCopy.sortAndDeduplicate();
    hashSortedMacros(hasher, sortedCopy.getMacros());
}

void ShaderMacroSet::clear() noexcept
{
    m_macros.clear();
    m_isSorted = true;
}

bool ShaderMacroSet::operator==(const ShaderMacroSet& rhs) const noexcept
{
    if (m_macros.size() != rhs.m_macros.size())
    {
        return false;
    }

    for (const ShaderMacroDefinition& entry: m_macros)
    {
        gp::StringView rhsValue{};
        if (!rhs.findValue(entry.name.view(), rhsValue) || (rhsValue != entry.value.view()))
        {
            return false;
        }
    }
    return true;
}

}   // namespace gp::shaderc
