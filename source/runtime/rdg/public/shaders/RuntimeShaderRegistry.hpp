// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"      // IWYU pragma: keep
#include "containers/handles/SlotMap.hpp"
#include "containers/strings/String.hpp"     // IWYU pragma: keep
#include "containers/views/StringView.hpp"   // IWYU pragma: keep
#include "core/RDGHandle.hpp"
#include "CoreMinimal.hpp"
#include "memory/pointers/RefCountedPtr.hpp"   // IWYU pragma: keep
#include "RDGBase.hpp"
#include "shaders/RDGShaderBindingTable.hpp"
#include "shaders/RDGShaderPermutation.hpp"
#include "shaders/Shader.hpp"
#include "shaders/ShaderForward.hpp"

namespace gp::rdg
{

/// @brief Read-only summary of one registered shader permutation set for telemetry and bounds auditing.
struct ShaderPermutationSetInfo
{
public:
    /// @brief Handle of the permutation set in the registry.
    ShaderPermutationSetHandle handle{};

    /// @brief Debug name assigned when the set was registered.
    gp::StringView debugName{};

    /// @brief Total bounded permutation slots in `[1, kMaxShaderPermutationsPerSet]`.
    gp::UInt32 totalPermutations{ 0u };

    /// @brief Number of slots currently bound to a valid `ShaderAssetHandle`.
    gp::UInt32 populatedPermutations{ 0u };
};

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

    /// @brief Registers a bounded permutation set holding `permutationCount` shader handle slots.
    /// @details Rejects `permutationCount == 0` or `permutationCount > kMaxShaderPermutationsPerSet` so shader
    ///          permutation tables stay explicitly bounded.
    /// @param[in] debugName Human-readable name for telemetry and listing.
    /// @param[in] permutationCount Compile-time permutation count in `[1, kMaxShaderPermutationsPerSet]`.
    /// @return Handle of the new set, or an invalid handle when `permutationCount` is out of bounds.
    [[nodiscard]] ShaderPermutationSetHandle
        registerPermutationSet(gp::StringView debugName, gp::UInt32 permutationCount) noexcept;

    /// @brief Registers a bounded permutation set sized to `InDomain::kCompilePermutationCount`.
    /// @tparam InDomain `ShaderPermutationDomain<...>` specialization.
    /// @param[in] debugName Human-readable name for telemetry and listing.
    /// @return Handle of the new set, or an invalid handle if the domain exceeds `kMaxShaderPermutationsPerSet`.
    template <typename InDomain>
    [[nodiscard]] ShaderPermutationSetHandle registerPermutationDomain(const gp::StringView debugName) noexcept
    {
        static_assert(
            InDomain::kCompilePermutationCount > 0u &&
                InDomain::kCompilePermutationCount <= kMaxShaderPermutationsPerSet,
            "Shader permutation domain exceeds kMaxShaderPermutationsPerSet."
        );
        return registerPermutationSet(debugName, InDomain::kCompilePermutationCount);
    }

    /// @brief Binds an existing `ShaderAssetHandle` to slot `permutationId` of `set`.
    /// @param[in] set Live permutation set handle.
    /// @param[in] permutationId Dense permutation ID in `[0, totalPermutations)`.
    /// @param[in] shader Live shader handle (or invalid to clear the slot).
    /// @return True if `set` and `permutationId` are valid; false otherwise.
    bool setPermutationShader(
        ShaderPermutationSetHandle set, gp::UInt32 permutationId, ShaderAssetHandle shader
    ) noexcept;

    /// @brief Binds `shader` to the compile-time slot of `domain` inside `set`.
    /// @tparam InDomain `ShaderPermutationDomain<...>` specialization.
    /// @param[in] set Live permutation set handle.
    /// @param[in] domain Permutation vector whose `toCompilePermutationId()` selects the slot.
    /// @param[in] shader Live shader handle (or invalid to clear the slot).
    /// @return True if `set` and the slot are valid; false otherwise.
    template <typename InDomain>
    bool setPermutationShader(
        const ShaderPermutationSetHandle set, const InDomain& domain, const ShaderAssetHandle shader
    ) noexcept
    {
        return setPermutationShader(set, domain.toCompilePermutationId(), shader);
    }

    /// @brief Returns the shader handle stored at `permutationId` inside `set`.
    /// @param[in] set Live permutation set handle.
    /// @param[in] permutationId Dense permutation ID.
    /// @return Stored shader handle, or invalid when `set` is stale, `permutationId` is out of range, or the slot is
    ///         unpopulated.
    [[nodiscard]] ShaderAssetHandle
        getPermutationShader(ShaderPermutationSetHandle set, gp::UInt32 permutationId) const noexcept;

    /// @brief Returns the shader handle stored for `domain` inside `set`.
    /// @tparam InDomain `ShaderPermutationDomain<...>` specialization.
    /// @param[in] set Live permutation set handle.
    /// @param[in] domain Permutation vector whose `toCompilePermutationId()` selects the slot.
    /// @return Stored shader handle, or invalid when missing.
    template <typename InDomain>
    [[nodiscard]] ShaderAssetHandle
        getPermutationShader(const ShaderPermutationSetHandle set, const InDomain& domain) const noexcept
    {
        return getPermutationShader(set, domain.toCompilePermutationId());
    }

    /// @brief Releases `set`; does not unregister the individual shaders it referenced.
    /// @param[in] set Permutation set handle.
    /// @return True if the set was live.
    bool unregisterPermutationSet(ShaderPermutationSetHandle set) noexcept;

    /// @brief Returns the number of live permutation sets.
    /// @return Permutation set count.
    [[nodiscard]] gp::USize getPermutationSetCount() const noexcept
    {
        return m_permutationSets.size();
    }

    /// @brief Returns summary metadata for `set`.
    /// @param[in] set Permutation set handle.
    /// @param[out] outInfo Receives the set summary when `set` is live.
    /// @return True when `set` is live; false otherwise.
    [[nodiscard]] bool
        getPermutationSetInfo(ShaderPermutationSetHandle set, ShaderPermutationSetInfo& outInfo) const noexcept;

    /// @brief Appends summary metadata for every live permutation set to `outSets`.
    /// @param[in,out] outSets Destination vector (not cleared before appending).
    void listPermutationSets(gp::Vector<ShaderPermutationSetInfo>& outSets) const noexcept;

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

    /// @brief One registered bounded shader permutation table.
    struct PermutationSetSlot
    {
        /// @brief Human-readable name for diagnostics and listing.
        gp::String debugName{};

        /// @brief Dense table of `ShaderAssetHandle`s indexed by compile-time permutation ID.
        gp::Vector<ShaderAssetHandle> shaders{};

        /// @brief Number of valid shader handles currently stored in `shaders`.
        gp::UInt32 populatedCount{ 0u };
    };

    gp::SlotMap<ShaderSlot, ShaderAssetTag> m_shaders{};
    gp::SlotMap<PermutationSetSlot, ShaderPermutationSetTag> m_permutationSets{};
};

}   // namespace gp::rdg
