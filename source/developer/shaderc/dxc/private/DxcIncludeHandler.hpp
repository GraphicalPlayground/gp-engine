// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"    // IWYU pragma: keep
#include "containers/strings/String.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"                 // IWYU pragma: keep
#include "DxcThirdParty.hpp"               // IWYU pragma: keep
#include "ShaderCTypes.hpp"

namespace gp::shaderc
{
class IShaderIncludeResolver;
}   // namespace gp::shaderc

namespace gp::shaderc::dxc
{

/// @brief Stack-allocated COM `IDxcIncludeHandler` bridging DXC `#include` callbacks to `IShaderIncludeResolver`.
/// @details Resolves virtual and relative `#include` directives and records every unique resolved file (canonical path
///          + SHA-256 content hash + timestamp) into the caller's dependency list for DDC keying and hot-reload DAGs.
class DxcIncludeHandler final : public IDxcIncludeHandler
{
public:
    /// @brief Constructs an include handler bound to `utils` and optional `resolver`.
    /// @param[in] utils Thread-local `IDxcUtils` instance used to wrap UTF-8 source text into `IDxcBlobEncoding`.
    /// @param[in] resolver Optional virtual include resolver (may be `nullptr`).
    /// @param[in] rootVirtualPath Canonical virtual path of the root shader file being compiled.
    /// @param[in,out] outDependencies Dependency list populated with each resolved include file.
    DxcIncludeHandler(
        IDxcUtils* utils,
        const IShaderIncludeResolver* resolver,
        gp::StringView rootVirtualPath,
        gp::Vector<ShaderSourceDependency>& outDependencies
    ) noexcept;

    /// @brief Destroys the include handler.
    ~DxcIncludeHandler() noexcept = default;

    /// @brief COM `IUnknown::QueryInterface` implementation supporting `IUnknown` and `IDxcIncludeHandler`.
    /// @param[in] riid Requested interface GUID.
    /// @param[out] ppvObject Receives interface pointer on success.
    /// @return `S_OK` or `E_NOINTERFACE`.
    virtual HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppvObject) noexcept override;

    /// @brief Non-owning stack-allocated COM `AddRef` (returns `1`).
    /// @return Reference count `1`.
    virtual ULONG STDMETHODCALLTYPE AddRef() noexcept override;

    /// @brief Non-owning stack-allocated COM `Release` (returns `1`).
    /// @return Reference count `1`.
    virtual ULONG STDMETHODCALLTYPE Release() noexcept override;

    /// @brief Invoked by DXC whenever an `#include` directive is encountered during preprocessing.
    /// @param[in] pFilename Wide-character include path supplied by DXC.
    /// @param[out] ppIncludeSource Receives a newly created UTF-8 `IDxcBlobEncoding` on success.
    /// @return `S_OK` if resolved; `E_FAIL` otherwise.
    virtual HRESULT STDMETHODCALLTYPE LoadSource(LPCWSTR pFilename, IDxcBlob** ppIncludeSource) noexcept override;

private:
    IDxcUtils* m_utils{ nullptr };
    const IShaderIncludeResolver* m_resolver{ nullptr };
    gp::String m_rootVirtualPath{};
    gp::Vector<ShaderSourceDependency>& m_dependencies;
};

}   // namespace gp::shaderc::dxc
