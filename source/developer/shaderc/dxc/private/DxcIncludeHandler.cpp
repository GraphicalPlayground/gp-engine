// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "DxcIncludeHandler.hpp"
#include "IShaderIncludeResolver.hpp"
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

/// @brief Converts a null-terminated wide string to UTF-8 `gp::String`.
/// @param[in] wideStr Wide C-string pointer (may be `nullptr`).
/// @return Converted UTF-8 `gp::String`.
[[nodiscard]] gp::String wideToUtf8(const wchar_t* const wideStr) noexcept
{
    gp::String out{};
    if (wideStr == nullptr)
    {
        return out;
    }

    for (const wchar_t* cursor = wideStr; *cursor != L'\0'; ++cursor)
    {
        const gp::UInt32 cp = static_cast<gp::UInt32>(*cursor);
        if (cp < 0x80u)
        {
            out.pushBack(static_cast<char>(cp));
        }
        else if (cp < 0x800u)
        {
            out.pushBack(static_cast<char>(0xC0u | (cp >> 6u)));
            out.pushBack(static_cast<char>(0x80u | (cp & 0x3Fu)));
        }
        else
        {
            out.pushBack(static_cast<char>(0xE0u | (cp >> 12u)));
            out.pushBack(static_cast<char>(0x80u | ((cp >> 6u) & 0x3Fu)));
            out.pushBack(static_cast<char>(0x80u | (cp & 0x3Fu)));
        }
    }
    return out;
}

/// @brief Appends a dependency entry if its canonical virtual path is not yet recorded.
/// @param[in,out] dependencies Target dependency list.
/// @param[in] file Resolved include file record.
void recordDependencyUnique(gp::Vector<ShaderSourceDependency>& dependencies, const ShaderIncludeFile& file) noexcept
{
    for (const ShaderSourceDependency& existing: dependencies)
    {
        if (existing.virtualPath == file.virtualPath)
        {
            return;
        }
    }

    ShaderSourceDependency dep{};
    dep.virtualPath = file.virtualPath;
    dep.contentHash = file.contentHash;
    dep.lastWriteTimestampNs = file.lastWriteTimestampNs;
    dependencies.pushBack(std::move(dep));
}

}   // namespace

DxcIncludeHandler::DxcIncludeHandler(
    IDxcUtils* const utils,
    const IShaderIncludeResolver* const resolver,
    const gp::StringView rootVirtualPath,
    gp::Vector<ShaderSourceDependency>& outDependencies
) noexcept
    : m_utils(utils)
    , m_resolver(resolver)
    , m_rootVirtualPath(rootVirtualPath)
    , m_dependencies(outDependencies)
{}

HRESULT STDMETHODCALLTYPE DxcIncludeHandler::QueryInterface(REFIID riid, void** const ppvObject) noexcept
{
    if (ppvObject == nullptr)
    {
        return E_POINTER;
    }

    if ((riid == __uuidof(IUnknown)) || (riid == __uuidof(IDxcIncludeHandler)))
    {
        *ppvObject = static_cast<IDxcIncludeHandler*>(this);
        return S_OK;
    }

    *ppvObject = nullptr;
    return E_NOINTERFACE;
}

ULONG STDMETHODCALLTYPE DxcIncludeHandler::AddRef() noexcept
{
    return 1u;
}

ULONG STDMETHODCALLTYPE DxcIncludeHandler::Release() noexcept
{
    return 1u;
}

HRESULT STDMETHODCALLTYPE DxcIncludeHandler::LoadSource(LPCWSTR pFilename, IDxcBlob** const ppIncludeSource) noexcept
{
    if (ppIncludeSource == nullptr)
    {
        return E_POINTER;
    }
    *ppIncludeSource = nullptr;

    if ((m_utils == nullptr) || (m_resolver == nullptr) || (pFilename == nullptr))
    {
        return E_FAIL;
    }

    gp::String requestedPath = wideToUtf8(pFilename);
    // DXC prefixes relative includes with "./" on some platforms; strip leading "./" cleanly.
    gp::StringView requestedView = requestedPath.view();
    if ((requestedView.size() >= 2u) && (requestedView[0u] == '.') &&
        ((requestedView[1u] == '/') || (requestedView[1u] == '\\')))
    {
        requestedView = gp::StringView(requestedView.data() + 2u, requestedView.size() - 2u);
    }

    // On Windows DXC also rewrites a mount-absolute include (`/Engine/RenderCore/X.hlsli`) to
    // `.\Engine\RenderCore\...`, so the leading slash is lost: try the includer-relative path first, then the same path
    // from the virtual root.
    ShaderIncludeFile resolved{};
    if (!m_resolver->resolveInclude(requestedView, m_rootVirtualPath.view(), resolved))
    {
        gp::String absolutePath("/");
        absolutePath.append(requestedView);
        if (!m_resolver->resolveInclude(absolutePath.view(), m_rootVirtualPath.view(), resolved))
        {
            return E_FAIL;
        }
    }

    recordDependencyUnique(m_dependencies, resolved);

    IDxcBlobEncoding* blob = nullptr;
    const HRESULT hr = m_utils->CreateBlob(
        resolved.sourceText.data(), static_cast<UINT32>(resolved.sourceText.size()), DXC_CP_UTF8, &blob
    );
    if (FAILED(hr) || (blob == nullptr))
    {
        return E_FAIL;
    }

    *ppIncludeSource = blob;
    return S_OK;
}

}   // namespace gp::shaderc::dxc

#if defined(__clang__)
    #pragma clang diagnostic pop
#elif defined(__GNUC__)
    #pragma GCC diagnostic pop
#endif
