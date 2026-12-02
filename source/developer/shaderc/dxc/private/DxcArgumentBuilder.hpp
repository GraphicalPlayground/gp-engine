// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"    // IWYU pragma: keep
#include "containers/strings/String.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"                 // IWYU pragma: keep
#include "DxcTypes.hpp"
#include "ShaderCompileDesc.hpp"

namespace gp::shaderc::dxc
{

/// @brief Owns wide-string DXC CLI arguments and their contiguous `const wchar_t*` pointer table.
struct DxcArgumentList
{
    /// @brief Owning UTF-16/wide argument strings (kept alive for the duration of `IDxcCompiler3::Compile`).
    gp::Vector<gp::WString> storage{};

    /// @brief Non-owning pointer array referencing `storage[i].cString()`.
    gp::Vector<const wchar_t*> pointers{};
};

/// @brief Converts a UTF-8 string view into a `gp::WString` for DXC's wide-character API.
/// @param[in] utf8 Input UTF-8 string view.
/// @return Converted wide string.
[[nodiscard]] gp::WString utf8ToWide(gp::StringView utf8) noexcept;

/// @brief Builds the deterministic DXC command-line argument list for `request` and `options`.
/// @param[in] request Compilation request (entry point, profile, optimization, flags, macros).
/// @param[in] options Target IR and Vulkan/SPIR-V codegen options.
/// @param[in] targetProfile Pre-resolved DXC profile string (e.g., `"vs_6_6"`).
/// @param[out] outArgs Populated with wide strings and pointer table.
void buildDxcArguments(
    const ShaderCompileRequest& request,
    const DxcCompileOptions& options,
    gp::StringView targetProfile,
    DxcArgumentList& outArgs
) noexcept;

}   // namespace gp::shaderc::dxc
