// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "concepts/Memory.hpp"
#include "concepts/Relationship.hpp"
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include <utility>

namespace gp::rdg
{

/// @brief What one member of a shader parameter struct holds, and therefore how it is declared and bound.
enum class RDGShaderParameterKind : gp::UInt8
{
    /// @brief POD block uploaded into the shader's loose global constants (`$Globals`).
    Constants = 0u,

    /// @brief `RDGSRVHandle` over a buffer: read edge on the buffer, bound as an SRV.
    BufferSRV = 1u,

    /// @brief `RDGSRVHandle` over a texture: read edge on the subresources it covers, bound as an SRV.
    TextureSRV = 2u,

    /// @brief `RDGUAVHandle` over a buffer: write edge on the buffer, bound as a UAV.
    BufferUAV = 3u,

    /// @brief `RDGUAVHandle` over a texture: write edge on its mip, bound as a UAV.
    TextureUAV = 4u,

    /// @brief `RDGTextureHandle`: read edge on the whole texture, bound as a sampled texture.
    Texture = 5u,

    /// @brief `rhi::pipeline::SamplerState*`: no graph edge, bound as a sampler.
    Sampler = 6u
};

/// @brief What declaring a shader parameter struct does with a member the shader uses whose handle is null.
enum class RDGNullParameterPolicy : gp::UInt8
{
    Reject = 0,   ///< The member is required: a null handle rejects the pass (a dispatch that will run).
    Skip          ///< The member declares no edge (a pass that records no dispatch this frame).
};

/// @brief Reports whether members of `kind` are written by the shader (and so declare write edges).
/// @param[in] kind Member kind.
/// @return True for UAV kinds.
[[nodiscard]] constexpr bool isWritableShaderParameterKind(const RDGShaderParameterKind kind) noexcept
{
    return kind == RDGShaderParameterKind::BufferUAV || kind == RDGShaderParameterKind::TextureUAV;
}

/// @brief Compile-time description of one member of a shader parameter struct.
/// @details Emitted by the `GP_*` member macros of `RDGShaderParameterMacros.hpp`. The table is the single source both
///          the graph edges (`declareShaderParameters()`) and the bindings (`bindShaderParameters()`) are derived from.
struct RDGShaderParameterMember
{
    /// @brief `hashShaderParameterName()` of the HLSL identifier this member binds to.
    gp::UInt64 nameHash{ 0ULL };

    /// @brief C++ member name, for diagnostics.
    const char* name{ nullptr };

    /// @brief Byte offset of the member inside its struct.
    gp::UInt32 offset{ 0u };

    /// @brief Byte size of the member.
    gp::UInt32 size{ 0u };

    /// @brief What the member holds.
    RDGShaderParameterKind kind{ RDGShaderParameterKind::Constants };
};

/// @brief Read-only view over the member table of one shader parameter struct.
using RDGShaderParameterTable = gp::ConstVectorView<RDGShaderParameterMember>;

/// @brief A struct declared with `GP_BEGIN_SHADER_PARAMS` / `GP_END_SHADER_PARAMS`.
/// @details Trivially copyable so a pass can copy it into its arena payload by value.
template <typename InParams>
concept IsShaderParameterStruct = gp::concepts::IsTriviallyCopyable<InParams> && requires {
    {
        InParams::getShaderParameterTable()
    } -> gp::concepts::IsSameAs<RDGShaderParameterTable>;
};

namespace detail
{

/// @brief Overload tag selecting the describe function of the member declared at `__COUNTER__ == InSlot`.
/// @tparam InSlot `__COUNTER__` value captured by the member macro.
template <gp::UInt32 InSlot>
struct ShaderParameterSlot
{};

/// @brief Fixed-size storage for a member table, built at compile time.
/// @tparam InCount Number of members (at least one).
template <gp::USize InCount>
struct ShaderParameterMemberArray
{
    static_assert(InCount > 0u, "A shader parameter struct needs at least one member.");

    /// @brief Members in declaration order.
    RDGShaderParameterMember members[InCount];

    /// @brief Returns a view over every member.
    /// @return View valid for the storage's lifetime.
    [[nodiscard]] constexpr RDGShaderParameterTable getView() const noexcept
    {
        return RDGShaderParameterTable(members, InCount);
    }

    /// @brief Counts the members of `kind`.
    /// @param[in] kind Kind to count.
    /// @return Matching member count.
    [[nodiscard]] constexpr gp::USize countKind(const RDGShaderParameterKind kind) const noexcept
    {
        gp::USize count = 0u;
        for (const RDGShaderParameterMember& member: members)
        {
            count += (member.kind == kind) ? 1u : 0u;
        }
        return count;
    }
};

/// @brief Gathers the describe functions of `InParams` into one table, in declaration order.
/// @tparam InParams Struct declared with `GP_BEGIN_SHADER_PARAMS`.
/// @tparam InFirstSlot `__COUNTER__` value of the first member.
/// @tparam InIndices `0 .. memberCount - 1`.
/// @return Member table.
template <typename InParams, gp::UInt32 InFirstSlot, gp::USize... InIndices>
[[nodiscard]] constexpr ShaderParameterMemberArray<sizeof...(InIndices)>
    makeShaderParameterMembers(std::index_sequence<InIndices...>) noexcept
{
    return ShaderParameterMemberArray<sizeof...(InIndices)>{ { InParams::describeShaderParameter(
        ShaderParameterSlot<InFirstSlot + static_cast<gp::UInt32>(InIndices)>{}
    )... } };
}

}   // namespace detail

}   // namespace gp::rdg
