// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"      // IWYU pragma: keep
#include "containers/strings/String.hpp"     // IWYU pragma: keep
#include "containers/views/StringView.hpp"   // IWYU pragma: keep
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "ShaderC.hpp"
#include "ShaderCEnums.hpp"
#include "ShaderCForward.hpp"   // IWYU pragma: keep

namespace gp::shaderc
{

/// @brief Structured compiler diagnostic (error, warning, or note) with source location metadata.
/// @details Designed for both console logging and IDE/editor hot-reload error overlays without re-parsing raw text.
struct GP_SHADERC_API ShaderDiagnostic
{
    /// @brief Severity classification of this diagnostic.
    ShaderDiagnosticSeverity severity{ ShaderDiagnosticSeverity::Error };

    /// @brief Virtual or physical file path where the diagnostic originated (may be empty for global errors).
    gp::String filePath{};

    /// @brief 1-based source line number, or `0` when location is unavailable.
    gp::UInt32 line{ 0u };

    /// @brief 1-based source column number, or `0` when column is unavailable.
    gp::UInt32 column{ 0u };

    /// @brief Human-readable diagnostic message text.
    gp::String message{};

    /// @brief Reports whether this diagnostic is a fatal compilation error.
    /// @return True when `severity == ShaderDiagnosticSeverity::Error`.
    [[nodiscard]] bool isError() const noexcept
    {
        return severity == ShaderDiagnosticSeverity::Error;
    }

    /// @brief Reports whether this diagnostic is a compiler warning.
    /// @return True when `severity == ShaderDiagnosticSeverity::Warning`.
    [[nodiscard]] bool isWarning() const noexcept
    {
        return severity == ShaderDiagnosticSeverity::Warning;
    }

    /// @brief Reports whether this diagnostic is an informational note.
    /// @return True when `severity == ShaderDiagnosticSeverity::Note`.
    [[nodiscard]] bool isNote() const noexcept
    {
        return severity == ShaderDiagnosticSeverity::Note;
    }

    /// @brief Formats the diagnostic in standard `"file(line,col): severity: message"` compiler format.
    /// @return Formatted single-line diagnostic string.
    [[nodiscard]] gp::String format() const noexcept;

    /// @brief Compares two diagnostics for exact field equality.
    /// @param[in] rhs Diagnostic to compare against.
    /// @return True when severity, location, and message all match.
    [[nodiscard]] bool operator==(const ShaderDiagnostic& rhs) const noexcept;
};

/// @brief Ordered list of `ShaderDiagnostic` records with cached error and warning counters.
class GP_SHADERC_API ShaderDiagnosticList
{
public:
    /// @brief Constructs an empty diagnostic list.
    ShaderDiagnosticList() noexcept = default;

    /// @brief Appends a pre-built diagnostic entry and updates severity counters.
    /// @param[in] diagnostic Diagnostic entry to append.
    void add(ShaderDiagnostic diagnostic) noexcept;

    /// @brief Appends an error diagnostic with optional file/line/column location.
    /// @param[in] message Error description text.
    /// @param[in] filePath Source file path (optional).
    /// @param[in] line 1-based line number (`0` if unknown).
    /// @param[in] column 1-based column number (`0` if unknown).
    void addError(
        gp::StringView message, gp::StringView filePath = gp::StringView{}, gp::UInt32 line = 0u, gp::UInt32 column = 0u
    ) noexcept;

    /// @brief Appends a warning diagnostic with optional file/line/column location.
    /// @param[in] message Warning description text.
    /// @param[in] filePath Source file path (optional).
    /// @param[in] line 1-based line number (`0` if unknown).
    /// @param[in] column 1-based column number (`0` if unknown).
    void addWarning(
        gp::StringView message, gp::StringView filePath = gp::StringView{}, gp::UInt32 line = 0u, gp::UInt32 column = 0u
    ) noexcept;

    /// @brief Appends an informational note diagnostic with optional file/line/column location.
    /// @param[in] message Note description text.
    /// @param[in] filePath Source file path (optional).
    /// @param[in] line 1-based line number (`0` if unknown).
    /// @param[in] column 1-based column number (`0` if unknown).
    void addNote(
        gp::StringView message, gp::StringView filePath = gp::StringView{}, gp::UInt32 line = 0u, gp::UInt32 column = 0u
    ) noexcept;

    /// @brief Appends all diagnostics from `other` into this list.
    /// @param[in] other Source diagnostic list to merge.
    void merge(const ShaderDiagnosticList& other) noexcept;

    /// @brief Removes all diagnostics and resets counters to zero.
    void clear() noexcept;

    /// @brief Reports whether any error diagnostic has been recorded.
    /// @return True when `getErrorCount() > 0`.
    [[nodiscard]] bool hasErrors() const noexcept
    {
        return m_errorCount > 0u;
    }

    /// @brief Reports whether any warning diagnostic has been recorded.
    /// @return True when `getWarningCount() > 0`.
    [[nodiscard]] bool hasWarnings() const noexcept
    {
        return m_warningCount > 0u;
    }

    /// @brief Reports whether zero diagnostics have been recorded.
    /// @return True when empty.
    [[nodiscard]] bool isEmpty() const noexcept
    {
        return m_diagnostics.isEmpty();
    }

    /// @brief Returns the number of error diagnostics recorded.
    /// @return Error count.
    [[nodiscard]] gp::UInt32 getErrorCount() const noexcept
    {
        return m_errorCount;
    }

    /// @brief Returns the number of warning diagnostics recorded.
    /// @return Warning count.
    [[nodiscard]] gp::UInt32 getWarningCount() const noexcept
    {
        return m_warningCount;
    }

    /// @brief Returns the total number of diagnostics across all severities.
    /// @return Total diagnostic count.
    [[nodiscard]] gp::USize getTotalCount() const noexcept
    {
        return m_diagnostics.size();
    }

    /// @brief Returns a read-only view of all recorded diagnostics in insertion order.
    /// @return View of `ShaderDiagnostic` records.
    [[nodiscard]] gp::ConstVectorView<ShaderDiagnostic> getDiagnostics() const noexcept
    {
        return gp::ConstVectorView<ShaderDiagnostic>(m_diagnostics);
    }

    /// @brief Formats all diagnostics separated by newline characters for log output.
    /// @return Multi-line formatted summary string (empty when no diagnostics exist).
    [[nodiscard]] gp::String formatAll() const noexcept;

private:
    gp::Vector<ShaderDiagnostic> m_diagnostics{};
    gp::UInt32 m_errorCount{ 0u };
    gp::UInt32 m_warningCount{ 0u };
};

}   // namespace gp::shaderc
