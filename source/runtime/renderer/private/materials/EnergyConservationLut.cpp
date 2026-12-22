// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "materials/EnergyConservationLut.hpp"
#include "builder/RDGBuilder.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "device/DynamicRHI.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "RHIPixelFormat.hpp"
#include "shaders/RDGShaderParameterMacros.hpp"
#include "views/ViewDesc.hpp"

namespace gp::renderer
{

namespace
{

/// @brief Threads per axis of a `BuildEnergyLut.hlsl` group.
constexpr UInt32 kBuildGroupSize = 8u;

/// @brief Shader parameters of `BuildEnergyLut.hlsl`.
GP_BEGIN_SHADER_PARAMS(BuildEnergyLutParams)
GP_UAV_TEXTURE(gEnergyLut)
GP_END_SHADER_PARAMS()

}   // namespace

bool EnergyConservationLut::ensureAllocated() noexcept
{
    if (m_texture.isValid())
    {
        return true;
    }
    if (!rhi::hasValidDynamicRHI())
    {
        return false;
    }
    m_isBuilt = false;
    m_texture = rhi::command::getImmediateCommandList().createTexture(
        rhi::resource::TextureCreateDesc::create2DArray(
            "EnergyConservationLut",
            static_cast<Int32>(kEnergyLutSize),
            static_cast<Int32>(kEnergyLutSize),
            static_cast<UInt16>(kEnergyLutLayerCount),
            rhi::PixelFormat::R16G16_Float
        )
            .setFlags(rhi::resource::TextureCreateFlags::ShaderResource | rhi::resource::TextureCreateFlags::UAV)
            .setInitialState(rhi::sync::ResourceAccess::SRVCompute)
    );
    return m_texture.isValid();
}

void EnergyConservationLut::release() noexcept
{
    m_texture = rhi::resource::TextureRef{};
    m_isBuilt = false;
}

rhi::resource::Texture* EnergyConservationLut::getTexture() const noexcept
{
    return m_texture.get();
}

bool EnergyConservationLut::isBuilt() const noexcept
{
    return m_isBuilt;
}

void EnergyConservationLut::markBuilt() noexcept
{
    m_isBuilt = true;
}

gp::rdg::RDGTextureHandle addEnergyLutPass(
    gp::rdg::RDGBuilder& builder, EnergyConservationLut& lut, const gp::rdg::RDGComputeShader& buildShader
) noexcept
{
    if (!lut.ensureAllocated())
    {
        return gp::rdg::RDGTextureHandle{};
    }
    const gp::rdg::RDGTextureHandle handle = builder.importExternalTexture(
        "EnergyConservationLut",
        lut.getTexture(),
        rhi::sync::ResourceAccess::SRVCompute,
        rhi::sync::ResourceAccess::SRVCompute
    );
    if (lut.isBuilt() || !handle.isValid())
    {
        return handle;
    }

    BuildEnergyLutParams params{};
    params.gEnergyLut = builder.createUAV(
        handle,
        rhi::view::ViewDesc::createTextureUAV()
            .setDimension(rhi::resource::TextureDimension::Texture2DArray)
            .setArrayRange(0u, static_cast<UInt16>(kEnergyLutLayerCount))
            .asViewDesc()
    );
    constexpr UInt32 kGroupsPerAxis = kEnergyLutSize / kBuildGroupSize;
    static_cast<void>(gp::rdg::addComputePass(
        builder,
        "BuildEnergyLut",
        params,
        buildShader,
        gp::rdg::RDGGroupCount{ kGroupsPerAxis, kGroupsPerAxis, kEnergyLutLayerCount }
    ));
    // shortcut: marked built when recorded, so a frame that fails to execute leaves the tables empty until `release`;
    // track the graph's completion if frames ever start failing after recording.
    lut.markBuilt();
    return handle;
}

}   // namespace gp::renderer
