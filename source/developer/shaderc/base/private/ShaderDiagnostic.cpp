// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "ShaderDiagnostic.hpp"
#include <charconv>
#include <system_error>
#include <utility>

namespace gp::shaderc
{

namespace
{

/// @brief Appends an unsigned 32-bit integer in base-10 ASCII to `outText`.
/// @param[in,out] outText Destination string.
/// @param[in] value Unsigned integer to append.
void appendUInt32(gp::String& outText, const gp::UInt32 value) noexcept
{
    char buffer[16]{};
    const std::to_chars_result result = std::to_chars(buffer, buffer + sizeof(buffer), value);
    if (result.ec == std::errc{})
    {
        const gp::USize length = static_cast<gp::USize>(result.ptr - buffer);
        outText.append(gp::StringView(buffer, length));
    }
}

}   // namespace

gp::String ShaderDiagnostic::format() const noexcept
{
    gp::String formatted{};
    const gp::StringView severityName(getShaderDiagnosticSeverityName(severity));

    if (!filePath.isEmpty())
    {
        formatted.append(filePath.view());
        if (line > 0u)
        {
            formatted.pushBack('(');
            appendUInt32(formatted, line);
            if (column > 0u)
            {
                formatted.pushBack(',');
                appendUInt32(formatted, column);
            }
            formatted.pushBack(')');
        }
        formatted.append(gp::StringView(": "));
    }

    formatted.append(severityName);
    formatted.append(gp::StringView(": "));
    formatted.append(message.view());
    return formatted;
}

bool ShaderDiagnostic::operator==(const ShaderDiagnostic& rhs) const noexcept
{
    return (severity == rhs.severity) && (filePath == rhs.filePath) && (line == rhs.line) && (column == rhs.column) &&
           (message == rhs.message);
}

void ShaderDiagnosticList::add(ShaderDiagnostic diagnostic) noexcept
{
    if (diagnostic.severity == ShaderDiagnosticSeverity::Error)
    {
        ++m_errorCount;
    }
    else if (diagnostic.severity == ShaderDiagnosticSeverity::Warning)
    {
        ++m_warningCount;
    }

    m_diagnostics.pushBack(std::move(diagnostic));
}

void ShaderDiagnosticList::addError(
    const gp::StringView message, const gp::StringView filePath, const gp::UInt32 line, const gp::UInt32 column
) noexcept
{
    ShaderDiagnostic diagnostic{};
    diagnostic.severity = ShaderDiagnosticSeverity::Error;
    diagnostic.filePath = gp::String(filePath);
    diagnostic.line = line;
    diagnostic.column = column;
    diagnostic.message = gp::String(message);
    add(std::move(diagnostic));
}

void ShaderDiagnosticList::addWarning(
    const gp::StringView message, const gp::StringView filePath, const gp::UInt32 line, const gp::UInt32 column
) noexcept
{
    ShaderDiagnostic diagnostic{};
    diagnostic.severity = ShaderDiagnosticSeverity::Warning;
    diagnostic.filePath = gp::String(filePath);
    diagnostic.line = line;
    diagnostic.column = column;
    diagnostic.message = gp::String(message);
    add(std::move(diagnostic));
}

void ShaderDiagnosticList::addNote(
    const gp::StringView message, const gp::StringView filePath, const gp::UInt32 line, const gp::UInt32 column
) noexcept
{
    ShaderDiagnostic diagnostic{};
    diagnostic.severity = ShaderDiagnosticSeverity::Note;
    diagnostic.filePath = gp::String(filePath);
    diagnostic.line = line;
    diagnostic.column = column;
    diagnostic.message = gp::String(message);
    add(std::move(diagnostic));
}

void ShaderDiagnosticList::merge(const ShaderDiagnosticList& other) noexcept
{
    m_diagnostics.reserve(m_diagnostics.size() + other.m_diagnostics.size());
    for (const ShaderDiagnostic& diagnostic: other.m_diagnostics)
    {
        add(diagnostic);
    }
}

void ShaderDiagnosticList::clear() noexcept
{
    m_diagnostics.clear();
    m_errorCount = 0u;
    m_warningCount = 0u;
}

gp::String ShaderDiagnosticList::formatAll() const noexcept
{
    gp::String output{};
    for (gp::USize i = 0u; i < m_diagnostics.size(); ++i)
    {
        if (i > 0u)
        {
            output.pushBack('\n');
        }
        output.append(m_diagnostics[i].format().view());
    }
    return output;
}

}   // namespace gp::shaderc
