// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "core/RDGHandle.hpp"                    // IWYU pragma: keep
#include "pipeline/PipelineForward.hpp"          // IWYU pragma: keep
#include "shaders/RDGShaderBindingTable.hpp"     // IWYU pragma: keep
#include "shaders/RDGShaderParameterTable.hpp"   // IWYU pragma: keep
#include <cstddef>
#include <utility>                               // IWYU pragma: keep

/// @file
/// @brief Declarative DSL: a pass lists its shader resources once, as a struct.
/// @details
/// ```cpp
/// GP_BEGIN_SHADER_PARAMS(InstanceCullParams)
///     GP_CONSTANTS(InstanceCullGlobals, globals)
///     GP_TEXTURE(gHZB)
///     GP_SAMPLER(gPointClampSampler)
///     GP_SRV_BUFFER(gInstanceBounds)
///     GP_UAV_BUFFER(gIndirectArgs)
/// GP_END_SHADER_PARAMS()
/// ```
/// expands to a plain struct with one public field per line (`globals`, `gHZB`, ...) plus a static
/// `getShaderParameterTable()` returning one `RDGShaderParameterMember` per field. Resource members are named after
/// the HLSL identifier they bind to: the name hash is the only link between C++ and the compiled shader, so there is
/// no slot number to keep in sync. `GP_CONSTANTS` always targets the shader's loose globals (`$Globals`); a struct
/// declares at most one.
///
/// Mechanics: each member macro defines its field and a `constexpr` describe function overloaded on
/// `detail::ShaderParameterSlot<__COUNTER__>`. `GP_BEGIN_SHADER_PARAMS` and `GP_END_SHADER_PARAMS` capture the counter
/// around the members, and the table gathers the overloads `first .. last - 1` with an index sequence. `offsetof`
/// runs inside function bodies, where the struct is complete.
/// @note Any other macro that expands `__COUNTER__` between `BEGIN` and `END` leaves a hole in the slot range, which
///       fails to compile (no matching describe overload) rather than miscounting silently.

/// @brief Expands `__COUNTER__` with clang's pedantic "C2y extension" warning silenced around it.
/// @details `__COUNTER__` is supported by every compiler the engine targets but is not standard C++, so strict
///          (`-Wpedantic -Werror`) modules would reject the DSL. The pragmas run in order during macro rescanning, so
///          the push/pop pair brackets exactly the one counter token.
#if defined(__clang__)
    #define GP_SHADER_PARAMETER_COUNTER                                                                               \
        _Pragma("clang diagnostic push") _Pragma("clang diagnostic ignored \"-Wunknown-warning-option\"")            \
            _Pragma("clang diagnostic ignored \"-Wc2y-extensions\"") __COUNTER__ _Pragma("clang diagnostic pop")
#else
    #define GP_SHADER_PARAMETER_COUNTER __COUNTER__
#endif

/// @brief Defines the describe function of the member `InName` (shared by every member macro).
/// @param InName Field name, also the HLSL identifier hashed into the binding key.
/// @param InHashedName String hashed into the binding key.
/// @param InKind `gp::rdg::RDGShaderParameterKind` enumerator.
#define GP_SHADER_PARAMETER_DESCRIBE(InName, InHashedName, InKind)                                                   \
    static constexpr gp::rdg::RDGShaderParameterMember describeShaderParameter(                                       \
        gp::rdg::detail::ShaderParameterSlot<GP_SHADER_PARAMETER_COUNTER>                                                             \
    ) noexcept                                                                                                        \
    {                                                                                                                 \
        return gp::rdg::RDGShaderParameterMember{ gp::rdg::hashShaderParameterName(InHashedName),                     \
                                                  #InName,                                                            \
                                                  static_cast<gp::UInt32>(offsetof(GpShaderParameterSelf, InName)),   \
                                                  static_cast<gp::UInt32>(sizeof(GpShaderParameterSelf::InName)),     \
                                                  InKind };                                                           \
    }

/// @brief Opens a shader parameter struct named `InStructName`.
/// @param InStructName Struct type name.
#define GP_BEGIN_SHADER_PARAMS(InStructName)                                                                          \
    struct InStructName                                                                                               \
    {                                                                                                                 \
        using GpShaderParameterSelf = InStructName;                                                                   \
        static constexpr gp::UInt32 kShaderParameterFirstSlot = GP_SHADER_PARAMETER_COUNTER + 1u;

/// @brief Declares a POD block uploaded into the shader's loose globals (`$Globals`).
/// @param InType Trivially copyable type laid out like the shader's globals.
/// @param InName Field name.
#define GP_CONSTANTS(InType, InName)                                                                                  \
    InType InName{};                                                                                                  \
    GP_SHADER_PARAMETER_DESCRIBE(InName, gp::rdg::kShaderGlobalConstantsName, gp::rdg::RDGShaderParameterKind::Constants)

/// @brief Declares a read-only buffer view (`StructuredBuffer`, `ByteAddressBuffer`, `Buffer<T>`).
/// @param InName Field name and HLSL identifier.
#define GP_SRV_BUFFER(InName)                                                                                         \
    gp::rdg::RDGSRVHandle InName{};                                                                                   \
    GP_SHADER_PARAMETER_DESCRIBE(InName, #InName, gp::rdg::RDGShaderParameterKind::BufferSRV)

/// @brief Declares a read-only texture view (`Texture2D` bound through an explicit SRV, e.g. one mip).
/// @param InName Field name and HLSL identifier.
#define GP_SRV_TEXTURE(InName)                                                                                        \
    gp::rdg::RDGSRVHandle InName{};                                                                                   \
    GP_SHADER_PARAMETER_DESCRIBE(InName, #InName, gp::rdg::RDGShaderParameterKind::TextureSRV)

/// @brief Declares a read-write buffer view (`RWStructuredBuffer`, `RWByteAddressBuffer`, `RWBuffer<T>`).
/// @param InName Field name and HLSL identifier.
#define GP_UAV_BUFFER(InName)                                                                                         \
    gp::rdg::RDGUAVHandle InName{};                                                                                   \
    GP_SHADER_PARAMETER_DESCRIBE(InName, #InName, gp::rdg::RDGShaderParameterKind::BufferUAV)

/// @brief Declares a read-write texture view (`RWTexture2D`, one mip).
/// @param InName Field name and HLSL identifier.
#define GP_UAV_TEXTURE(InName)                                                                                        \
    gp::rdg::RDGUAVHandle InName{};                                                                                   \
    GP_SHADER_PARAMETER_DESCRIBE(InName, #InName, gp::rdg::RDGShaderParameterKind::TextureUAV)

/// @brief Declares a whole texture sampled through its default view (`Texture2D`).
/// @param InName Field name and HLSL identifier.
#define GP_TEXTURE(InName)                                                                                            \
    gp::rdg::RDGTextureHandle InName{};                                                                               \
    GP_SHADER_PARAMETER_DESCRIBE(InName, #InName, gp::rdg::RDGShaderParameterKind::Texture)

/// @brief Declares a sampler state (`SamplerState`); it is not a graph resource and declares no edge.
/// @param InName Field name and HLSL identifier.
#define GP_SAMPLER(InName)                                                                                            \
    gp::rhi::pipeline::SamplerState* InName{ nullptr };                                                               \
    GP_SHADER_PARAMETER_DESCRIBE(InName, #InName, gp::rdg::RDGShaderParameterKind::Sampler)

/// @brief Closes the struct opened by `GP_BEGIN_SHADER_PARAMS` and defines its member table.
#define GP_END_SHADER_PARAMS()                                                                                        \
    static constexpr gp::UInt32 kShaderParameterCount = GP_SHADER_PARAMETER_COUNTER - kShaderParameterFirstSlot;                      \
                                                                                                                      \
    [[nodiscard]] static gp::rdg::RDGShaderParameterTable getShaderParameterTable() noexcept                          \
    {                                                                                                                 \
        static constexpr gp::rdg::detail::ShaderParameterMemberArray<kShaderParameterCount> kMembers =                \
            gp::rdg::detail::makeShaderParameterMembers<GpShaderParameterSelf, kShaderParameterFirstSlot>(            \
                std::make_index_sequence<kShaderParameterCount>{}                                                     \
            );                                                                                                        \
        static_assert(                                                                                                \
            kMembers.countKind(gp::rdg::RDGShaderParameterKind::Constants) <= 1u,                                     \
            "A shader parameter struct declares at most one GP_CONSTANTS block."                                      \
        );                                                                                                            \
        return kMembers.getView();                                                                                    \
    }                                                                                                                 \
    }                                                                                                                 \
    ;
