// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/handles/SlotMap.hpp"
#include "core/RDGHandle.hpp"
#include "CoreMinimal.hpp"
#include "memory/pointers/RefCountedPtr.hpp"   // IWYU pragma: keep
#include "RDGBase.hpp"
#include "shaders/RDGShaderBindingTable.hpp"
#include "shaders/Shader.hpp"
#include "shaders/ShaderForward.hpp"

namespace gp::rdg
{

/// @brief Persistent table of live RHI shaders addressed by `ShaderAssetHandle`.
/// @details Reloadable feature modules never hold an RHI shader pointer: they keep the handle and resolve it when
///          recording. A hot reload builds the new shader first and swaps it into the same slot, so the handle stays
///          valid while the slot's *shader generation* increments. `RuntimePSOCache` compares that generation with the
///          one it built against to rebuild dependent pipelines lazily.
///
///          The previous shader's reference is simply dropped: an RHI resource whose last reference goes away is queued
///          on `rhi::resource::ResourceDeletionQueue`, which keeps it alive until in-flight frames retire.
/// @note Mutations (`register*`, `replaceShader()`, `unregisterShader()`) are render-thread only and must happen
/// between
///       frames; lookups are read-only and may run on recording workers.
class GP_RDG_API RuntimeShaderRegistry final
{
public:
    RuntimeShaderRegistry() noexcept = default;
    ~RuntimeShaderRegistry() noexcept = default;

    RuntimeShaderRegistry(const RuntimeShaderRegistry&) = delete;
    RuntimeShaderRegistry& operator=(const RuntimeShaderRegistry&) = delete;

    /// @brief Creates an RHI shader from `bytecode` and registers it at generation `1`.
    /// @param[in] frequency Pipeline stage of the shader (vertex, pixel, geometry, compute, mesh or amplification).
    /// @param[in] bytecode Compiled backend bytecode; only read during the call.
    /// @param[in] hash 128-bit bytecode hash.
    /// @param[in] bindings Bindings the compiler kept for this bytecode (copied); passes resolve their parameters
    ///            through it.
    /// @return Handle of the new entry, or an invalid handle if the RHI could not create the shader.
    [[nodiscard]] ShaderAssetHandle registerShader(
        rhi::shader::ShaderFrequency frequency,
        gp::ConstVectorView<gp::UInt8> bytecode,
        const rhi::shader::ShaderHash& hash,
        const RDGShaderBindingTable& bindings
    ) noexcept;

    /// @brief Hot-swaps the shader behind `handle` and increments its generation.
    /// @details The replacement is created before anything is touched; if creation fails the previous shader and its
    ///          binding table stay active (last-known-good) and the generation is unchanged. On success the binding
    ///          table is swapped with the shader, since a recompile may strip or keep different resources.
    /// @param[in] handle Live shader handle.
    /// @param[in] bytecode New compiled bytecode (same frequency as the registered shader).
    /// @param[in] hash 128-bit hash of the new bytecode.
    /// @param[in] bindings Bindings the compiler kept for the new bytecode (copied).
    /// @return True if the shader was swapped; false if `handle` is stale or creation failed.
    bool replaceShader(
        ShaderAssetHandle handle,
        gp::ConstVectorView<gp::UInt8> bytecode,
        const rhi::shader::ShaderHash& hash,
        const RDGShaderBindingTable& bindings
    ) noexcept;

    /// @brief Releases the entry behind `handle`; its shader reference goes to the deletion queue.
    /// @param[in] handle Shader handle.
    /// @return True if the entry was live.
    bool unregisterShader(ShaderAssetHandle handle) noexcept;

    /// @brief Releases every entry and its storage.
    void reset() noexcept;

    /// @brief Returns the shader behind `handle`.
    /// @param[in] handle Shader handle.
    /// @return Shader pointer, or `nullptr` when `handle` is stale.
    [[nodiscard]] rhi::shader::Shader* getShader(ShaderAssetHandle handle) const noexcept;

    /// @brief Returns the shader behind `handle` downcast to `InShaderType` when its frequency matches.
    /// @tparam InShaderType Concrete shader type (`VertexShader`, `PixelShader`, `ComputeShader`, ...).
    /// @param[in] handle Shader handle.
    /// @return Typed shader pointer, or `nullptr` when `handle` is stale or names another stage.
    template <typename InShaderType>
    [[nodiscard]] InShaderType* getShaderAs(const ShaderAssetHandle handle) const noexcept
    {
        rhi::shader::Shader* const shader = getShader(handle);
        if (shader == nullptr || shader->getFrequency() != rhi::shader::kShaderFrequencyOf<InShaderType>)
        {
            return nullptr;
        }
        return static_cast<InShaderType*>(shader);
    }

    /// @brief Returns the binding table registered with the shader behind `handle`.
    /// @param[in] handle Shader handle.
    /// @return Binding table valid until the entry is next replaced or removed, or `nullptr` when `handle` is stale.
    [[nodiscard]] const RDGShaderBindingTable* getBindingTable(ShaderAssetHandle handle) const noexcept;

    /// @brief Returns the shader generation behind `handle` (`1` at registration, `+1` per successful swap).
    /// @param[in] handle Shader handle.
    /// @return Current generation, or `0` when `handle` is stale.
    [[nodiscard]] gp::UInt32 getGeneration(ShaderAssetHandle handle) const noexcept;

    /// @brief Returns the number of live entries.
    /// @return Entry count.
    [[nodiscard]] gp::USize getShaderCount() const noexcept
    {
        return m_shaders.size();
    }

private:
    /// @brief One registered shader.
    struct ShaderSlot
    {
        /// @brief Owning reference to the active RHI shader.
        rhi::shader::ShaderRef shader{};

        /// @brief Bindings the compiler kept for `shader`'s bytecode.
        RDGShaderBindingTable bindings{};

        /// @brief Bumped by every successful `replaceShader()`.
        gp::UInt32 generation{ 1u };
    };

    gp::SlotMap<ShaderSlot, ShaderAssetTag> m_shaders{};
};

}   // namespace gp::rdg
