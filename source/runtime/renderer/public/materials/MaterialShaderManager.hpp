// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"         // IWYU pragma: keep
#include "containers/strings/FixedString.hpp"   // IWYU pragma: keep
#include "containers/strings/String.hpp"        // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "material/CompiledMaterialLayout.hpp"
#include "RDGForward.hpp"
#include "Renderer.hpp"
#include "resources/BindlessTable.hpp"
#include "resources/MaterialDesc.hpp"

namespace gp::renderer
{

/// @brief What a compiled-material parameter holds (values match `asset::MaterialParameterKind`).
enum class MaterialShaderParameterType : UInt8
{
    Scalar = 0,   //<! One float, in `.x` of its vector slot.
    Vector = 1,   //<! Four floats in one vector slot.
    Texture = 2   //<! A bindless texture index.
};

/// @brief One named parameter of a compiled material shader.
struct MaterialShaderParameter
{
    gp::String name{};                                                         //<! Set by name at runtime.
    MaterialShaderParameterType type{ MaterialShaderParameterType::Scalar };   //<! What it holds.
    UInt8 slot{ 0u };                                                          //<! Vector slot or texture index.
    FallbackTexture fallback{ FallbackTexture::White };   //<! Texture an unset or non-resident texture reads.
};

/// @brief A material shader as the cooker produced it: the parent every instance of one graph shape shares.
struct MaterialShaderDesc
{
    rendercore::MaterialPermutationKey key{};           //<! Identity; `key.shaderHash` hashes `hlsl`.
    gp::String hlsl{};                                  //<! Generated header that fills `MaterialTemplate.hlsli`.
    gp::Vector<MaterialShaderParameter> parameters{};   //<! Parameter layout.
};

/// @brief The compiled programs of one material shader, all built from the same generated header.
struct MaterialShaderStages
{
    rdg::ShaderAssetHandle shade{};          //<! `VisBufferShadeBin.hlsl:mainCS`.
    rdg::ShaderAssetHandle rasterVS{};       //<! `VisBufferRaster.hlsl:mainVS`; set only when `needsCompiledRaster`.
    rdg::ShaderAssetHandle rasterPS{};       //<! `VisBufferRaster.hlsl:mainPS`.
    rdg::ShaderAssetHandle rasterMS{};       //<! `VisBufferRaster.hlsl:mainMS`; invalid without mesh shaders.
    rdg::ShaderAssetHandle rasterMeshPS{};   //<! `VisBufferRaster.hlsl:mainPSMesh`.
};

/// @brief Programs that meet any material, compiled with every `Ready` shader in one switch (P8.6).
struct MaterialSwitchStages
{
    rdg::ShaderAssetHandle pathTraceCS{};     //<! `DeferredPathTrace.hlsl:mainCS`; invalid without inline ray tracing.
    rdg::ShaderAssetHandle cardCapturePS{};   //<! `SurfaceCacheCardRaster.hlsl:captureCardPS`.
};

/// @brief Virtual include path of a generated material header.
using MaterialHeaderPath = gp::FixedString<64>;

/// @brief Returns the virtual path a material shader's generated header is included by.
/// @param[in] shaderHash `MaterialPermutationKey::shaderHash`.
/// @return `/Engine/Generated/Material_<hash>.hlsli`.
[[nodiscard]] GP_RENDERER_API MaterialHeaderPath getMaterialHeaderPath(UInt64 shaderHash) noexcept;

/// @brief Tells whether a material shader rasterizes through its own programs (the `Compiled` raster bin).
/// @param[in] key Permutation key of the shader.
/// @return True when it is masked or moves its vertices.
[[nodiscard]] constexpr bool needsCompiledRaster(const rendercore::MaterialPermutationKey& key) noexcept
{
    constexpr rendercore::MaterialPermutationFlags kRasterFlags =
        rendercore::MaterialPermutationFlags::Masked | rendercore::MaterialPermutationFlags::WorldPositionOffset;
    return (key.flags & kRasterFlags) != rendercore::MaterialPermutationFlags::None;
}

/// @brief Compile state of a material shader.
enum class MaterialShaderState : UInt8
{
    Pending = 0,   //<! Waiting for the host to compile it; its materials shade through the uber shader.
    Ready = 1,     //<! Compiled and registered: `getShader` is valid.
    Failed = 2     //<! The host could not compile it; its materials stay on the uber shader.
};

/// @brief Registry of compiled material shaders: parents deduplicated by HLSL hash, and their compile state.
/// @details The split between a material and its instances:
///          - **Parent (shader):** one entry per distinct `shaderHash`. Registering a second material with the same
///            graph shape returns the existing id, so it never compiles twice.
///          - **Instance (values):** each `MaterialDesc` holds only its parameter values and textures, packed into
///            `gMaterialParameters` by `GpuResourceManager`. Changing a value (`setMaterialParameter`) rewrites that
///            block and never touches the shader.
///          The renderer never compiles HLSL: the host polls `getNextPendingShader`, compiles
///          `VisBufferShadeBin.hlsl` with the HLSL as `GP_COMPILED_MATERIAL_HEADER`, and reports back through
///          `setCompiled` or `setFailed`.
///
///          Ray hits and surface cache cards meet any material, so their programs link every `Ready` shader behind a
///          `switch`. The host rebuilds it when `isSwitchStale`, from `buildSwitchHlsl`. The previous switch stays in
///          use meanwhile: ids never change, and an id it has no case for shades through the uber path.
/// @note Render thread only.
class GP_RENDERER_API MaterialShaderManager
{
public:
    /// @brief Registers a material shader, or finds the one with the same `shaderHash`.
    /// @param[in] desc Shader to register.
    /// @return Its id, or `kInvalidMaterialShaderId` if `desc` has no HLSL.
    [[nodiscard]] MaterialShaderId registerShader(const MaterialShaderDesc& desc) noexcept;

    /// @brief Returns a shader's description, or `nullptr` for an unknown id.
    /// @param[in] id Shader id.
    /// @return The description.
    [[nodiscard]] const MaterialShaderDesc* getDesc(const MaterialShaderId id) const noexcept;

    /// @brief Returns a shader's compile state (`Failed` for an unknown id).
    /// @param[in] id Shader id.
    /// @return The state.
    [[nodiscard]] MaterialShaderState getState(const MaterialShaderId id) const noexcept;

    /// @brief Returns the registered compute shader of a `Ready` shader.
    /// @param[in] id Shader id.
    /// @return The handle, invalid unless `Ready`.
    [[nodiscard]] rdg::ShaderAssetHandle getShader(const MaterialShaderId id) const noexcept;

    /// @brief Returns every compiled program of a `Ready` shader.
    /// @param[in] id Shader id.
    /// @return The programs, or `nullptr` unless `Ready`.
    [[nodiscard]] const MaterialShaderStages* getStages(const MaterialShaderId id) const noexcept;

    /// @brief Finds a parameter by name.
    /// @param[in] id Shader id.
    /// @param[in] name Parameter name.
    /// @return The parameter, or `nullptr`.
    [[nodiscard]] const MaterialShaderParameter*
        findParameter(const MaterialShaderId id, const gp::StringView name) const noexcept;

    /// @brief Returns the first `Pending` shader, for the host to compile.
    /// @return Its id, or `kInvalidMaterialShaderId` when nothing waits.
    [[nodiscard]] MaterialShaderId getNextPendingShader() const noexcept;

    /// @brief Marks a shader `Ready`.
    /// @param[in] id Shader id.
    /// @param[in] stages Registered programs (the raster ones only when `needsCompiledRaster`).
    void setCompiled(const MaterialShaderId id, const MaterialShaderStages& stages) noexcept;

    /// @brief Marks a shader `Failed`.
    /// @param[in] id Shader id.
    void setFailed(const MaterialShaderId id) noexcept;

    /// @brief Tells whether the host must build the material switch: nothing is `Pending` and the set of `Ready`
    ///        shaders changed since the last build.
    /// @return True when `buildSwitchHlsl` has new content.
    [[nodiscard]] bool isSwitchStale() const noexcept;

    /// @brief Writes the switch header: every `Ready` shader's header under its own symbol names, then
    ///        `hasSwitchMaterial`, `evaluateSwitchMaterialVertex` and `evaluateSwitchMaterialPixel`, keyed by id.
    /// @details Includes the headers at `getMaterialHeaderPath`. The text is a pure function of the `Ready` ids and
    ///          hashes.
    /// @param[out] outHlsl Receives the header.
    /// @return Hash of the shader set, to name the header.
    UInt64 buildSwitchHlsl(gp::String& outHlsl) const noexcept;

    /// @brief Publishes the switch programs of the current `Ready` set.
    /// @param[in] stages Registered programs.
    void setSwitchCompiled(const MaterialSwitchStages& stages) noexcept;

    /// @brief Reports that the switch of the current `Ready` set does not compile; the previous programs stay in use.
    void setSwitchFailed() noexcept;

    /// @brief Returns the switch's compile state: `Pending` while a shader is missing from it.
    /// @return The state; `Ready` with no programs when no shader is `Ready`.
    [[nodiscard]] MaterialShaderState getSwitchState() const noexcept;

    /// @brief Returns the last switch programs that compiled.
    /// @return The programs, invalid handles before the first build.
    [[nodiscard]] const MaterialSwitchStages& getSwitchStages() const noexcept;

    /// @brief Returns the number of `Ready` shaders.
    /// @return Ready count.
    [[nodiscard]] UInt32 getReadyCount() const noexcept;

    /// @brief Returns the number of registered shaders (ids `1..count`).
    /// @return Shader count.
    [[nodiscard]] UInt32 getShaderCount() const noexcept;

private:
    struct Entry
    {
        MaterialShaderDesc desc{};
        MaterialShaderState state{ MaterialShaderState::Pending };
        MaterialShaderStages stages{};
    };

    /// @brief Returns the entry of `id`, or `nullptr`.
    [[nodiscard]] const Entry* findEntry(const MaterialShaderId id) const noexcept;

    gp::Vector<Entry> m_entries{};           //<! `id - 1`; a few dozen parents at most, so lookups are linear.
    MaterialSwitchStages m_switchStages{};   //<! Last switch that compiled.
    MaterialShaderState m_switchState{ MaterialShaderState::Ready };   //<! Outcome of the last switch build.
    UInt32 m_readyCount{ 0u };         //<! `Ready` entries. Only grows, so it also identifies the set.
    UInt32 m_switchReadyCount{ 0u };   //<! `m_readyCount` at the last switch build.
};

}   // namespace gp::renderer
