// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "DxcCompiler.hpp"
#include "DxcArgumentBuilder.hpp"
#include "DxcIncludeHandler.hpp"
#include "DxcThirdParty.hpp"   // IWYU pragma: keep
#include "hashing/Sha256.hpp"
#include "IShaderIncludeResolver.hpp"
#include "logging/LogMacros.hpp"
#include "memory/Memory.hpp"
#include "ShaderCompileDesc.hpp"
#include <charconv>
#include <cstdio>
#include <system_error>
#include <utility>

#if defined(__clang__)
    #pragma clang diagnostic push
    #pragma clang diagnostic ignored "-Wlanguage-extension-token"
    #pragma clang diagnostic ignored "-Wold-style-cast"
#elif defined(__GNUC__)
    #pragma GCC diagnostic push
    #pragma GCC diagnostic ignored "-Wold-style-cast"
#endif

namespace gp::shaderc::dxc
{

namespace
{

/// @brief Minimal RAII wrapper around COM interfaces returned by DXC (avoids ATL/WRL dependencies).
/// @tparam InComType COM interface deriving from `IUnknown`.
template <typename InComType>
class ComPtr final
{
public:
    ComPtr() noexcept = default;

    ~ComPtr() noexcept
    {
        reset();
    }

    ComPtr(const ComPtr&) = delete;
    ComPtr& operator=(const ComPtr&) = delete;

    [[nodiscard]] InComType* get() const noexcept
    {
        return m_ptr;
    }

    [[nodiscard]] InComType* operator->() const noexcept
    {
        return m_ptr;
    }

    [[nodiscard]] InComType** put() noexcept
    {
        reset();
        return &m_ptr;
    }

    [[nodiscard]] bool isValid() const noexcept
    {
        return m_ptr != nullptr;
    }

    void reset() noexcept
    {
        if (m_ptr != nullptr)
        {
            m_ptr->Release();
            m_ptr = nullptr;
        }
    }

private:
    InComType* m_ptr{ nullptr };
};

/// @brief Per-thread DXC instance pair (`IDxcUtils` + `IDxcCompiler3`) enabling lock-free parallel compilation.
struct ThreadLocalDxcContext
{
    ComPtr<IDxcUtils> utils{};
    ComPtr<IDxcCompiler3> compiler{};
    bool initialized{ false };

    [[nodiscard]] bool ensureInitialized() noexcept
    {
        if (initialized)
        {
            return utils.isValid() && compiler.isValid();
        }

        initialized = true;
        const HRESULT hrUtils = DxcCreateInstance(CLSID_DxcUtils, IID_PPV_ARGS(utils.put()));
        const HRESULT hrCompiler = DxcCreateInstance(CLSID_DxcCompiler, IID_PPV_ARGS(compiler.put()));
        if (FAILED(hrUtils) || FAILED(hrCompiler) || !utils.isValid() || !compiler.isValid())
        {
            utils.reset();
            compiler.reset();
            GP_LOG_ERROR(LogShaderCDXC, "Failed to initialize thread-local DXC compiler instances.");
            return false;
        }
        return true;
    }
};

[[nodiscard]] ThreadLocalDxcContext& getThreadLocalDxc() noexcept
{
    thread_local ThreadLocalDxcContext s_context{};
    return s_context;
}

/// @brief Parses an unsigned 32-bit decimal integer from `text`.
/// @param[in] text Decimal digits view.
/// @param[out] outValue Receives parsed integer.
/// @return True when the entire `text` parses as a valid `UInt32`.
[[nodiscard]] bool parseUInt32Exact(const gp::StringView text, gp::UInt32& outValue) noexcept
{
    if (text.isEmpty())
    {
        return false;
    }
    gp::UInt32 val = 0u;
    const std::from_chars_result res = std::from_chars(text.data(), text.data() + text.size(), val);
    if ((res.ec != std::errc{}) || (res.ptr != (text.data() + text.size())))
    {
        return false;
    }
    outValue = val;
    return true;
}

/// @brief Maps a DXC severity token (`"error"`, `"warning"`, `"note"`, `"fatal error"`) to `ShaderDiagnosticSeverity`.
/// @param[in] token Lowercase severity token.
/// @param[out] outSeverity Receives mapped severity.
/// @return True if recognized.
[[nodiscard]] bool parseSeverityToken(const gp::StringView token, ShaderDiagnosticSeverity& outSeverity) noexcept
{
    if ((token == gp::StringView("error")) || (token == gp::StringView("fatal error")))
    {
        outSeverity = ShaderDiagnosticSeverity::Error;
        return true;
    }
    if (token == gp::StringView("warning"))
    {
        outSeverity = ShaderDiagnosticSeverity::Warning;
        return true;
    }
    if (token == gp::StringView("note"))
    {
        outSeverity = ShaderDiagnosticSeverity::Note;
        return true;
    }
    return false;
}

/// @brief Attempts to parse one DXC diagnostic line into a structured `ShaderDiagnostic`.
/// @param[in] line Single trimmed line without CR/LF.
/// @param[out] outDiag Receives parsed diagnostic.
/// @return True if a structured diagnostic header was recognized.
[[nodiscard]] bool tryParseDiagnosticLine(const gp::StringView line, ShaderDiagnostic& outDiag) noexcept
{
    // Look for ": error: ", ": warning: ", ": note: ", or ": fatal error: ".
    static constexpr gp::StringView kMarkers[4] = { gp::StringView(": error: "),
                                                    gp::StringView(": fatal error: "),
                                                    gp::StringView(": warning: "),
                                                    gp::StringView(": note: ") };
    static constexpr ShaderDiagnosticSeverity kSeverities[4] = { ShaderDiagnosticSeverity::Error,
                                                                 ShaderDiagnosticSeverity::Error,
                                                                 ShaderDiagnosticSeverity::Warning,
                                                                 ShaderDiagnosticSeverity::Note };

    gp::USize markerPos = gp::StringView::npos;
    gp::USize markerLen = 0u;
    ShaderDiagnosticSeverity severity = ShaderDiagnosticSeverity::Error;

    for (gp::USize m = 0u; m < 4u; ++m)
    {
        const gp::USize pos = line.find(kMarkers[m]);
        if ((pos != gp::StringView::npos) && ((markerPos == gp::StringView::npos) || (pos < markerPos)))
        {
            markerPos = pos;
            markerLen = kMarkers[m].size();
            severity = kSeverities[m];
        }
    }

    // Handle global diagnostics starting directly with "error: ", "warning: ", "note: ".
    if (markerPos == gp::StringView::npos)
    {
        const gp::USize firstColon = line.find(':');
        if ((firstColon != gp::StringView::npos) && ((firstColon + 2u) <= line.size()) &&
            (line[firstColon + 1u] == ' '))
        {
            const gp::StringView prefix(line.data(), firstColon);
            if (parseSeverityToken(prefix, severity))
            {
                outDiag.severity = severity;
                outDiag.message =
                    gp::String(gp::StringView(line.data() + firstColon + 2u, line.size() - firstColon - 2u));
                return true;
            }
        }
        return false;
    }

    const gp::StringView locationPart(line.data(), markerPos);
    const gp::StringView messagePart(line.data() + markerPos + markerLen, line.size() - markerPos - markerLen);

    outDiag.severity = severity;
    outDiag.message = gp::String(messagePart);
    outDiag.line = 0u;
    outDiag.column = 0u;

    // Style 1: Clang/DXC "path/file.hlsl:line:col" or "path/file.hlsl:line"
    // Style 2: MSVC/HLSL  "path/file.hlsl(line,col)" or "path/file.hlsl(line)"
    if (!locationPart.isEmpty() && (locationPart[locationPart.size() - 1u] == ')'))
    {
        const gp::USize openParen = locationPart.rfind('(');
        if (openParen != gp::StringView::npos)
        {
            const gp::StringView inner(locationPart.data() + openParen + 1u, locationPart.size() - openParen - 2u);
            const gp::USize comma = inner.find(',');
            gp::UInt32 parsedLine = 0u;
            gp::UInt32 parsedCol = 0u;
            if (comma != gp::StringView::npos)
            {
                if (parseUInt32Exact(gp::StringView(inner.data(), comma), parsedLine) &&
                    parseUInt32Exact(gp::StringView(inner.data() + comma + 1u, inner.size() - comma - 1u), parsedCol))
                {
                    outDiag.filePath = gp::String(gp::StringView(locationPart.data(), openParen));
                    outDiag.line = parsedLine;
                    outDiag.column = parsedCol;
                    return true;
                }
            }
            else if (parseUInt32Exact(inner, parsedLine))
            {
                outDiag.filePath = gp::String(gp::StringView(locationPart.data(), openParen));
                outDiag.line = parsedLine;
                return true;
            }
        }
    }

    // Try trailing ":line:col" or ":line" (safe with Windows drive letters like "C:/foo.hlsl:12:4").
    const gp::USize lastColon = locationPart.rfind(':');
    if (lastColon != gp::StringView::npos)
    {
        const gp::StringView tail(locationPart.data() + lastColon + 1u, locationPart.size() - lastColon - 1u);
        gp::UInt32 lastNum = 0u;
        if (parseUInt32Exact(tail, lastNum))
        {
            const gp::StringView beforeLast(locationPart.data(), lastColon);
            const gp::USize prevColon = beforeLast.rfind(':');
            gp::UInt32 prevNum = 0u;
            if ((prevColon != gp::StringView::npos) &&
                parseUInt32Exact(
                    gp::StringView(beforeLast.data() + prevColon + 1u, beforeLast.size() - prevColon - 1u), prevNum
                ))
            {
                outDiag.filePath = gp::String(gp::StringView(beforeLast.data(), prevColon));
                outDiag.line = prevNum;
                outDiag.column = lastNum;
                return true;
            }

            outDiag.filePath = gp::String(beforeLast);
            outDiag.line = lastNum;
            return true;
        }
    }

    outDiag.filePath = gp::String(locationPart);
    return true;
}

}   // namespace

bool DxcCompiler::getTargetProfile(
    const rhi::shader::ShaderFrequency frequency, const ShaderModel model, gp::String& outProfile
) noexcept
{
    gp::StringView stagePrefix{};
    switch (frequency)
    {
    case rhi::shader::ShaderFrequency::Vertex:
        stagePrefix = gp::StringView("vs_");
        break;
    case rhi::shader::ShaderFrequency::Pixel:
        stagePrefix = gp::StringView("ps_");
        break;
    case rhi::shader::ShaderFrequency::Geometry:
        stagePrefix = gp::StringView("gs_");
        break;
    case rhi::shader::ShaderFrequency::Compute:
        stagePrefix = gp::StringView("cs_");
        break;
    case rhi::shader::ShaderFrequency::Mesh:
        stagePrefix = gp::StringView("ms_");
        break;
    case rhi::shader::ShaderFrequency::Amplification:
        stagePrefix = gp::StringView("as_");
        break;
    case rhi::shader::ShaderFrequency::RayGen:
    case rhi::shader::ShaderFrequency::RayMiss:
    case rhi::shader::ShaderFrequency::RayHitGroup:
    case rhi::shader::ShaderFrequency::RayCallable:
    case rhi::shader::ShaderFrequency::WorkGraphRoot:
    case rhi::shader::ShaderFrequency::WorkGraphComputeNode:
        stagePrefix = gp::StringView("lib_");
        break;
    default:
        outProfile.clear();
        return false;
    }

    outProfile.clear();
    outProfile.append(stagePrefix);
    outProfile.append(gp::StringView(getShaderModelProfileSuffix(model)));
    return true;
}

void DxcCompiler::parseDiagnostics(const gp::StringView rawOutput, ShaderDiagnosticList& outDiagnostics) noexcept
{
    if (rawOutput.isEmpty())
    {
        return;
    }

    gp::USize cursor = 0u;
    const gp::USize length = rawOutput.size();
    while (cursor < length)
    {
        gp::USize lineEnd = cursor;
        while ((lineEnd < length) && (rawOutput[lineEnd] != '\n'))
        {
            ++lineEnd;
        }

        gp::USize trimmedEnd = lineEnd;
        if ((trimmedEnd > cursor) && (rawOutput[trimmedEnd - 1u] == '\r'))
        {
            --trimmedEnd;
        }

        const gp::StringView line(rawOutput.data() + cursor, trimmedEnd - cursor);
        if (!line.isEmpty())
        {
            ShaderDiagnostic diag{};
            if (tryParseDiagnosticLine(line, diag))
            {
                outDiagnostics.add(std::move(diag));
            }
        }

        cursor = (lineEnd < length) ? (lineEnd + 1u) : length;
    }
}

bool DxcCompiler::compile(
    const ShaderCompileRequest& request,
    const DxcCompileOptions& options,
    const IShaderIncludeResolver* const includeResolver,
    DxcCompileOutput& outOutput
) noexcept
{
    outOutput = DxcCompileOutput{};

    if (!request.isValid())
    {
        outOutput.diagnostics.addError(gp::StringView("ShaderCompileRequest is invalid."));
        return false;
    }

    gp::String targetProfile{};
    if (!getTargetProfile(request.frequency, request.shaderModel, targetProfile))
    {
        outOutput.diagnostics.addError(gp::StringView("Unsupported ShaderFrequency for DXC target profile."));
        return false;
    }

    // Resolve root source text (either inline override or via include resolver).
    gp::String rootSource{};
    gp::String rootVirtualPath = request.virtualPath;
    if (!request.sourceOverride.isEmpty())
    {
        rootSource = request.sourceOverride;
        if (!rootVirtualPath.isEmpty())
        {
            ShaderSourceDependency rootDep{};
            rootDep.virtualPath = rootVirtualPath;
            gp::hashing::Sha256 hasher{};
            hasher.update(rootSource.data(), rootSource.size());
            rootDep.contentHash = hasher.finalize();
            outOutput.dependencies.pushBack(std::move(rootDep));
        }
    }
    else
    {
        if (includeResolver == nullptr)
        {
            outOutput.diagnostics.addError(
                gp::StringView("No IShaderIncludeResolver provided to load shader source file."),
                request.virtualPath.view()
            );
            return false;
        }

        ShaderIncludeFile rootFile{};
        if (!includeResolver->resolveInclude(request.virtualPath.view(), gp::StringView{}, rootFile))
        {
            outOutput.diagnostics.addError(
                gp::StringView("Failed to resolve root shader source file."), request.virtualPath.view()
            );
            return false;
        }

        rootVirtualPath = rootFile.virtualPath;
        rootSource = std::move(rootFile.sourceText);

        ShaderSourceDependency rootDep{};
        rootDep.virtualPath = rootFile.virtualPath;
        rootDep.contentHash = rootFile.contentHash;
        rootDep.lastWriteTimestampNs = rootFile.lastWriteTimestampNs;
        outOutput.dependencies.pushBack(std::move(rootDep));
    }

    ThreadLocalDxcContext& dxc = getThreadLocalDxc();
    if (!dxc.ensureInitialized())
    {
        outOutput.diagnostics.addError(gp::StringView("Failed to initialize DXC compiler instance."));
        return false;
    }

    DxcBuffer sourceBuffer{};
    sourceBuffer.Ptr = rootSource.data();
    sourceBuffer.Size = rootSource.size();
    sourceBuffer.Encoding = DXC_CP_UTF8;

    DxcArgumentList args{};
    buildDxcArguments(request, options, targetProfile.view(), args);

    DxcIncludeHandler includeHandler(dxc.utils.get(), includeResolver, rootVirtualPath.view(), outOutput.dependencies);

    ComPtr<IDxcResult> compileResult{};
    const HRESULT compileHr = dxc.compiler->Compile(
        &sourceBuffer,
        args.pointers.data(),
        static_cast<UINT32>(args.pointers.size()),
        &includeHandler,
        IID_PPV_ARGS(compileResult.put())
    );

    if (FAILED(compileHr) || !compileResult.isValid())
    {
        outOutput.diagnostics.addError(gp::StringView("IDxcCompiler3::Compile failed to execute."));
        return false;
    }

    // Extract and parse UTF-8 diagnostics regardless of success/failure (captures warnings on success too).
    ComPtr<IDxcBlobUtf8> errorsBlob{};
    if (SUCCEEDED(compileResult->GetOutput(DXC_OUT_ERRORS, IID_PPV_ARGS(errorsBlob.put()), nullptr)) &&
        errorsBlob.isValid() && (errorsBlob->GetStringLength() > 0u))
    {
        const gp::StringView rawErrors(errorsBlob->GetStringPointer(), errorsBlob->GetStringLength());
        parseDiagnostics(rawErrors, outOutput.diagnostics);
    }

    HRESULT statusHr = E_FAIL;
    if (FAILED(compileResult->GetStatus(&statusHr)) || FAILED(statusHr))
    {
        if (!outOutput.diagnostics.hasErrors())
        {
            char msgBuf[128]{};
            const gp::Int32 len = std::snprintf(
                msgBuf,
                sizeof(msgBuf),
                "DXC compilation failed without diagnostic details (HRESULT=0x%08X).",
                static_cast<unsigned int>(statusHr)
            );
            const gp::USize safeLen = (len > 0) ? static_cast<gp::USize>(len) : 0u;
            outOutput.diagnostics.addError(gp::StringView(msgBuf, safeLen));
        }
        return false;
    }

    ComPtr<IDxcBlob> objectBlob{};
    if (FAILED(compileResult->GetOutput(DXC_OUT_OBJECT, IID_PPV_ARGS(objectBlob.put()), nullptr)) ||
        !objectBlob.isValid() || (objectBlob->GetBufferSize() == 0u))
    {
        outOutput.diagnostics.addError(gp::StringView("DXC succeeded but emitted an empty object blob."));
        return false;
    }

    const gp::USize bytecodeSize = static_cast<gp::USize>(objectBlob->GetBufferSize());
    outOutput.bytecode.resizeUninitialized(bytecodeSize);
    gp::memory::copyMemory(outOutput.bytecode.data(), objectBlob->GetBufferPointer(), bytecodeSize);

    // Optional DXIL reflection blob (not present for SPIR-V).
    ComPtr<IDxcBlob> reflectionBlob{};
    if (SUCCEEDED(compileResult->GetOutput(DXC_OUT_REFLECTION, IID_PPV_ARGS(reflectionBlob.put()), nullptr)) &&
        reflectionBlob.isValid() && (reflectionBlob->GetBufferSize() > 0u))
    {
        const gp::USize reflSize = static_cast<gp::USize>(reflectionBlob->GetBufferSize());
        outOutput.reflectionBlob.resizeUninitialized(reflSize);
        gp::memory::copyMemory(outOutput.reflectionBlob.data(), reflectionBlob->GetBufferPointer(), reflSize);
    }

    outOutput.succeeded = true;
    return true;
}

}   // namespace gp::shaderc::dxc

#if defined(__clang__)
    #pragma clang diagnostic pop
#elif defined(__GNUC__)
    #pragma GCC diagnostic pop
#endif
