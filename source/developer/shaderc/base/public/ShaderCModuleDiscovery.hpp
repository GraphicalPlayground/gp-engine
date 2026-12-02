// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/views/StringView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"                   // IWYU pragma: keep
#include "device/DeviceEnums.hpp"
#include "modules/ModuleManager.hpp"
#include "ShaderC.hpp"
#include "ShaderCEnums.hpp"

namespace gp::shaderc
{

/// @brief Canonical `ModuleManager` module identifier for the Vulkan SPIR-V shader compiler backend.
inline constexpr gp::StringView kVulkanShaderCModuleName = "shaderc/vulkan";

/// @brief Canonical `ModuleManager` module identifier for the Direct3D 12 DXIL shader compiler backend.
inline constexpr gp::StringView kD3D12ShaderCModuleName = "shaderc/d3d12";

/// @brief Canonical `ModuleManager` module identifier for the Direct3D 11 DXBC shader compiler backend.
inline constexpr gp::StringView kD3D11ShaderCModuleName = "shaderc/d3d11";

/// @brief Canonical `ModuleManager` module identifier for the Apple Metal shader compiler backend.
inline constexpr gp::StringView kMetalShaderCModuleName = "shaderc/metal";

/// @brief Canonical `ModuleManager` module identifier for the OpenGL shader compiler backend.
inline constexpr gp::StringView kOpenGLShaderCModuleName = "shaderc/opengl";

/// @brief Maps an active RHI `InterfaceType` to its companion `shaderc/*` dynamic module identifier.
/// @param[in] interfaceType Active RHI graphics interface type.
/// @return Canonical module identifier (e.g. `"shaderc/vulkan"`), or empty view when no compiler backend applies.
[[nodiscard]] GP_SHADERC_API gp::StringView
    getShaderCModuleNameForInterfaceType(rhi::InterfaceType interfaceType) noexcept;

/// @brief Maps an active RHI `InterfaceType` to the matching `ShaderTargetFormat` enumerator.
/// @param[in] interfaceType Active RHI graphics interface type.
/// @return Matching `ShaderTargetFormat` (e.g. `ShaderTargetFormat::VulkanSM6`), or `ShaderTargetFormat::Invalid`.
[[nodiscard]] GP_SHADERC_API ShaderTargetFormat
    getTargetFormatForInterfaceType(rhi::InterfaceType interfaceType) noexcept;

/// @brief Dynamically loads the `shaderc/*` backend module matching `interfaceType` via `moduleManager`.
/// @details Mirrors `rhi::selectDynamicRHIModule()` so developer/editor hosts link only `shaderc/base` and load
///          `gp-shaderc-vulkan` (or `d3d12`/`metal`/`opengl`) on demand. Each loaded module self-registers its
///          `IShaderFormat` into `ShaderFormatRegistry::get()` during `onStartupModule()`.
/// @param[in] interfaceType Active RHI graphics interface type.
/// @param[out] outTargetFormat Receives the resolved `ShaderTargetFormat` on success (`Invalid` on failure).
/// @param[in,out] moduleManager Module manager used to load the companion shader compiler shared library.
/// @return True if the matching `IShaderFormat` is registered in `ShaderFormatRegistry::get()` after loading.
[[nodiscard]] GP_SHADERC_API bool loadShaderFormatModuleForInterface(
    rhi::InterfaceType interfaceType,
    ShaderTargetFormat& outTargetFormat,
    gp::modules::ModuleManager& moduleManager = gp::modules::ModuleManager::get()
) noexcept;

}   // namespace gp::shaderc
