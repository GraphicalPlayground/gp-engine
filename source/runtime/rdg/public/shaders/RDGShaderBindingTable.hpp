// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"      // IWYU pragma: keep
#include "containers/views/StringView.hpp"   // IWYU pragma: keep
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "hashing/Fnv1a.hpp"
#include "RDGBase.hpp"

namespace gp::rdg
{

/// @brief Descriptor class of one shader binding, as the shader compiler reflected it.
/// @details `rdg` owns its own copy of the reflected classes so it never depends on the shader compiler: the compiler
///          converts its reflection into this vocabulary when it fills an `RDGShaderBindingTable`.
enum class RDGShaderBindingType : gp::UInt8
{
    Unknown = 0u,
    UniformBuffer = 1u,
    Sampler = 2u,
    SampledTexture = 3u,
    StorageTexture = 4u,
    ReadOnlyBuffer = 5u,
    StorageBuffer = 6u,
    InputAttachment = 7u,
    AccelerationStructure = 8u
};

/// @brief Name of the uniform buffer that holds a shader's loose global constants.
inline constexpr gp::StringView kShaderGlobalConstantsName = "$Globals";

/// @brief Hashes a shader parameter name into the key used by `RDGShaderBindingTable`.
/// @details 64-bit FNV-1a over the identifier bytes, the same hash the shader compiler's parameter map uses, so a
///          C++ member name and the HLSL identifier it mirrors meet on one key without storing strings at runtime.
/// @param[in] name HLSL identifier (`gInstanceBounds`) or `kShaderGlobalConstantsName`.
/// @return 64-bit name hash.
[[nodiscard]] constexpr gp::UInt64 hashShaderParameterName(const gp::StringView name) noexcept
{
    return gp::hashing::Fnv1a64::hash(name.data(), name.size());
}

/// @brief One resource binding a compiled shader kept after optimization.
struct RDGShaderBinding
{
    /// @brief `hashShaderParameterName()` of the HLSL identifier (`kShaderGlobalConstantsName` for loose globals).
    gp::UInt64 nameHash{ 0ULL };

    /// @brief Descriptor set (register space).
    gp::UInt32 set{ 0u };

    /// @brief Final binding slot inside `set`, after the compiler compacted the bindings it stripped.
    gp::UInt32 binding{ 0u };

    /// @brief Array element count (`1` for a single resource, `0` for an unbounded array).
    gp::UInt32 arrayCount{ 1u };

    /// @brief Descriptor class.
    RDGShaderBindingType type{ RDGShaderBindingType::Unknown };

    /// @brief Default memberwise equality comparison.
    /// @param[in] rhs Binding to compare against.
    /// @return True when every field matches.
    [[nodiscard]] constexpr bool operator==(const RDGShaderBinding& rhs) const noexcept = default;
};

/// @brief Runtime record of every binding a compiled shader exposes, keyed by parameter name hash.
/// @details The shader compiler fills one table per compiled shader and `RuntimeShaderRegistry` keeps it next to the
///          RHI shader. At execute time `bindShaderParameters()` resolves each declared parameter through
///          `findByHash()`, so a pass never hard-codes a slot: when the compiler strips an unused resource and compacts
///          the slots after it, the lookup still lands on the right binding, and the stripped name is simply absent.
///
///          Storage is a `gp::Vector` sorted by `nameHash`: a shader exposes a few dozen bindings at most, so a binary
///          search over one contiguous array beats any hashed container and costs no per-entry allocation.
/// @note Filled once at shader registration (render thread); lookups are read-only and safe on recording workers.
class GP_RDG_API RDGShaderBindingTable final
{
public:
    /// @brief Inserts `binding`, keeping the table sorted by name hash.
    /// @param[in] binding Binding to record; its `nameHash` must be unique in the table.
    /// @return True if inserted; false if a binding with the same name hash is already present (the first is kept).
    bool addBinding(const RDGShaderBinding& binding) noexcept;

    /// @brief Looks up a binding by parameter name hash.
    /// @param[in] nameHash `hashShaderParameterName()` of the parameter.
    /// @return Matching binding, or `nullptr` when the shader does not expose it (never declared, or stripped).
    [[nodiscard]] const RDGShaderBinding* findByHash(gp::UInt64 nameHash) const noexcept;

    /// @brief Returns every binding, sorted by ascending name hash.
    /// @return Read-only view valid until the table is next modified.
    [[nodiscard]] gp::ConstVectorView<RDGShaderBinding> getBindings() const noexcept;

    /// @brief Returns the number of recorded bindings.
    /// @return Binding count.
    [[nodiscard]] gp::USize getBindingCount() const noexcept;

    /// @brief Reports whether the table records no binding.
    /// @return True when empty.
    [[nodiscard]] bool isEmpty() const noexcept;

    /// @brief Removes every binding.
    void clear() noexcept;

private:
    gp::Vector<RDGShaderBinding> m_bindings{};
};

}   // namespace gp::rdg
