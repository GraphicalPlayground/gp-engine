// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/views/StringView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "ShaderC.hpp"
#include "ShaderCEnums.hpp"
#include "ShaderCForward.hpp"   // IWYU pragma: keep
#include "shaders/ShaderEnums.hpp"

namespace gp::shaderc
{

/// @brief Abstract backend contract implemented by every target shader format plugin (ADR-0007).
/// @details Concrete plugins (`shaderc/vulkan`, future `shaderc/d3d12`, `shaderc/metal`, `shaderc/opengl`,
///          `shaderc/d3d11`) implement this interface and register with `ShaderFormatRegistry`. Implementations
///          **must** be safe for concurrent `compile()` calls from multiple `gp::thread::JobSystem` worker threads.
class GP_SHADERC_API IShaderFormat
{
public:
    /// @brief Default constructor.
    IShaderFormat() noexcept = default;

    /// @brief Virtual destructor.
    virtual ~IShaderFormat() noexcept = default;

    IShaderFormat(const IShaderFormat&) = delete;
    IShaderFormat& operator=(const IShaderFormat&) = delete;
    IShaderFormat(IShaderFormat&&) = delete;
    IShaderFormat& operator=(IShaderFormat&&) = delete;

public:
    /// @brief Returns the concrete `ShaderTargetFormat` handled by this backend.
    /// @return Target format enumerator.
    [[nodiscard]] virtual ShaderTargetFormat getTargetFormat() const noexcept = 0;

    /// @brief Returns a human-readable ASCII name identifying this backend (e.g., `"Vulkan_SM6"`).
    /// @return Non-owning string view of the backend name.
    [[nodiscard]] virtual gp::StringView getFormatName() const noexcept = 0;

    /// @brief Returns the monotonic format/toolchain schema version folded into `ShaderCacheKey` digests.
    /// @details Bumping this version invalidates stale Derived Data Cache entries whenever bytecode packaging,
    ///          binding layout rules, or compiler flags change.
    /// @return Non-zero format version integer.
    [[nodiscard]] virtual gp::UInt32 getFormatVersion() const noexcept = 0;

    /// @brief Queries whether this backend supports compiling the specified pipeline stage `frequency`.
    /// @param[in] frequency Pipeline stage to test.
    /// @return True if supported; false otherwise.
    [[nodiscard]] virtual bool supportsFrequency(rhi::shader::ShaderFrequency frequency) const noexcept = 0;

    /// @brief Compiles a single shader request into backend bytecode and structured diagnostics.
    /// @note Must be thread-safe for simultaneous invocations across worker threads (e.g., via thread-local compiler
    ///       instances).
    /// @param[in] request Validated compilation specification.
    /// @param[in] includeResolver Optional virtual include resolver used to load root source and `#include` files
    ///            (may be `nullptr` when `request.sourceOverride` is self-contained).
    /// @param[out] outResult Receives the compiled bytecode, dependencies, diagnostics, and telemetry.
    /// @return True if compilation succeeded (`outResult.isValid()`); false on compilation or packaging error.
    [[nodiscard]] virtual bool compile(
        const ShaderCompileRequest& request,
        const IShaderIncludeResolver* includeResolver,
        ShaderCompileResult& outResult
    ) const noexcept = 0;
};

}   // namespace gp::shaderc
