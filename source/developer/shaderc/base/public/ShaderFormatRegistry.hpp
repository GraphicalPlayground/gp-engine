// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Array.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "ShaderC.hpp"
#include "ShaderCEnums.hpp"
#include "ShaderCForward.hpp"   // IWYU pragma: keep
#include "threading/sync/SharedMutex.hpp"

namespace gp::shaderc
{

/// @brief Thread-safe registry mapping `ShaderTargetFormat` values to concrete `IShaderFormat` backend instances.
/// @details Backed by a fixed-capacity table indexed directly by `ShaderTargetFormat` (zero heap allocations for
///          lookups) guarded by `gp::thread::SharedMutex` so concurrent worker threads resolve formats with shared
///          reader locks. Provides a process-wide singleton via `get()` while remaining directly instantiable for
///          isolated unit tests.
class GP_SHADERC_API ShaderFormatRegistry
{
public:
    /// @brief Constructs an empty format registry.
    ShaderFormatRegistry() noexcept = default;

    /// @brief Destroys the registry (does not own registered `IShaderFormat` instances).
    ~ShaderFormatRegistry() noexcept = default;

    ShaderFormatRegistry(const ShaderFormatRegistry&) = delete;
    ShaderFormatRegistry& operator=(const ShaderFormatRegistry&) = delete;
    ShaderFormatRegistry(ShaderFormatRegistry&&) = delete;
    ShaderFormatRegistry& operator=(ShaderFormatRegistry&&) = delete;

    /// @brief Returns the process-wide shader format registry singleton.
    /// @return Reference to the global `ShaderFormatRegistry`.
    [[nodiscard]] static ShaderFormatRegistry& get() noexcept;

    /// @brief Registers a non-owning `IShaderFormat` backend for its reported `getTargetFormat()`.
    /// @details Rejects null pointers, invalid target formats, and duplicate registrations for an already occupied
    ///          format slot.
    /// @param[in] format Non-null backend pointer; caller must keep it alive until unregistered.
    /// @return True if registered; false if `format` is null, reports an invalid target, or the slot is already taken.
    [[nodiscard]] bool registerFormat(IShaderFormat* format) noexcept;

    /// @brief Unregisters the backend currently bound to `targetFormat`.
    /// @param[in] targetFormat Target format slot to clear.
    /// @return True if an existing registration was removed; false if the slot was empty or invalid.
    bool unregisterFormat(ShaderTargetFormat targetFormat) noexcept;

    /// @brief Looks up the registered backend for `targetFormat`.
    /// @note Acquires a shared reader lock; safe for concurrent calls from worker threads.
    /// @param[in] targetFormat Target format to resolve.
    /// @return Pointer to the registered `IShaderFormat`, or `nullptr` if unregistered or invalid.
    [[nodiscard]] IShaderFormat* findFormat(ShaderTargetFormat targetFormat) const noexcept;

    /// @brief Reports whether a backend is currently registered for `targetFormat`.
    /// @param[in] targetFormat Target format to query.
    /// @return True if registered; false otherwise.
    [[nodiscard]] bool isFormatRegistered(ShaderTargetFormat targetFormat) const noexcept;

    /// @brief Copies all currently registered `ShaderTargetFormat` enumerators into `outFormats`.
    /// @param[out] outFormats Cleared and populated with every active format enumerator in ascending enum order.
    void getRegisteredFormats(gp::Vector<ShaderTargetFormat>& outFormats) const noexcept;

    /// @brief Returns the number of currently registered shader formats.
    /// @return Active format count.
    [[nodiscard]] gp::UInt32 getRegisteredCount() const noexcept;

    /// @brief Clears all registered backend entries.
    void clear() noexcept;

private:
    gp::Array<IShaderFormat*, kShaderTargetFormatCount> m_formats{};
    gp::UInt32 m_registeredCount{ 0u };
    mutable gp::thread::SharedMutex m_mutex{};
};

}   // namespace gp::shaderc
