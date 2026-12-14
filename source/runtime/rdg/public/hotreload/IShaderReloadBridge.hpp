// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"      // IWYU pragma: keep
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "core/RDGHandle.hpp"
#include "CoreMinimal.hpp"
#include "RDGBase.hpp"   // IWYU pragma: keep
#include "shaders/RDGShaderBindingTable.hpp"
#include "shaders/ShaderForward.hpp"

namespace gp::rdg
{

/// @brief One recompiled shader ready to be swapped into `RuntimeShaderRegistry`.
struct ShaderReloadEvent
{
    /// @brief Registry entry to replace.
    ShaderAssetHandle shader{};

    /// @brief New backend bytecode; owned by the bridge and valid until its next `tick()`.
    gp::ConstVectorView<gp::UInt8> bytecode{};

    /// @brief 128-bit hash of `bytecode`.
    rhi::shader::ShaderHash hash{};

    /// @brief Bindings the compiler kept for `bytecode`; swapped into the registry with the shader.
    RDGShaderBindingTable bindings{};
};

/// @brief One failed recompile; the registry keeps the last-known-good shader.
struct ShaderReloadError
{
    /// @brief Registry entry whose recompile failed.
    ShaderAssetHandle shader{};

    /// @brief Human-readable diagnostics; owned by the bridge and valid until its next `tick()`.
    gp::StringView message{};
};

/// @brief Seam through which a development host feeds shader hot reloads into the persistent RDG host.
/// @details `rdg` must not depend on the shader compiler, so an editor or development host implements this interface on
///          top of its compiler-side reload manager: it maps compiler shader ids to `ShaderAssetHandle`s and exposes
///          the new bytecode as plain views. `RDGHost::tickHotReload()` drains it once per frame boundary.
/// @note Called on the render thread, between frames.
class IShaderReloadBridge
{
public:
    virtual ~IShaderReloadBridge() noexcept = default;

    /// @brief Advances file watching, debouncing and recompilation.
    /// @details Views handed out by the previous poll may be released here.
    /// @param[in] timestampNs Monotonic time in nanoseconds.
    virtual void tick(gp::UInt64 timestampNs) noexcept = 0;

    /// @brief Appends every successful recompile since the last poll.
    /// @param[in,out] outEvents Destination; existing elements are kept.
    virtual void pollReloadEvents(gp::Vector<ShaderReloadEvent>& outEvents) noexcept = 0;

    /// @brief Appends every failed recompile since the last poll.
    /// @param[in,out] outErrors Destination; existing elements are kept.
    virtual void pollErrorEvents(gp::Vector<ShaderReloadError>& outErrors) noexcept = 0;
};

}   // namespace gp::rdg
