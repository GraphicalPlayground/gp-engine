// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "atmosphere/AtmospherePasses.hpp"
#include "builder/RDGBuilder.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "device/DynamicRHI.hpp"
#include "maths/base/Arithmetic.hpp"
#include "memory/Memory.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "RHIPixelFormat.hpp"
#include "scene/GpuMatrixPacking.hpp"
#include "shaders/RDGShaderParameterMacros.hpp"
#include "views/ViewDesc.hpp"

namespace gp::renderer
{

namespace
{

using rhi::resource::TextureCreateDesc;
using rhi::resource::TextureCreateFlags;
using rhi::sync::ResourceAccess;

/// @brief Table sizes (`AtmosphereCommon.hlsli`).
constexpr UInt32 kTransmittanceWidth = 256u;
constexpr UInt32 kTransmittanceHeight = 64u;
constexpr UInt32 kMultiScatteringSize = 32u;
constexpr UInt32 kSkyViewWidth = 192u;
constexpr UInt32 kSkyViewHeight = 104u;
constexpr UInt32 kAerialSize = 32u;
constexpr UInt32 kAerialSliceCount = 16u;

/// @brief Threads per axis of every table shader's group.
constexpr UInt32 kGroupSize = 8u;

/// @brief Flags of every table.
constexpr TextureCreateFlags kTableFlags = TextureCreateFlags::ShaderResource | TextureCreateFlags::UAV;

/// @brief `$Globals` of the table shaders.
struct AtmosphereGlobals
{
    rendercore::AtmosphereViewParams atmosphere{};
};

/// @brief `$Globals` of `AtmosphereAerialPerspective.hlsl`.
struct AerialGlobals
{
    rendercore::AtmosphereViewParams atmosphere{};
    Float32 invViewProj[16]{};
    Float32 cameraPosition[4]{};
    UInt32 targetSize[4]{};
};

/// @brief `$Globals` of `AtmosphereSkyCapture.hlsl`.
struct SkyCaptureGlobals
{
    rendercore::AtmosphereViewParams atmosphere{};
    Float32 sunDirection[4]{};
    UInt32 capture[4]{};
};

/// @brief Shader parameters of `AtmosphereTransmittance.hlsl`.
GP_BEGIN_SHADER_PARAMS(TransmittanceParams)
GP_CONSTANTS(AtmosphereGlobals, globals)
GP_UAV_TEXTURE(gOutTransmittance)
GP_END_SHADER_PARAMS()

/// @brief Shader parameters of `AtmosphereMultiScattering.hlsl`.
GP_BEGIN_SHADER_PARAMS(MultiScatteringParams)
GP_CONSTANTS(AtmosphereGlobals, globals)
GP_TEXTURE(gTransmittance)
GP_SAMPLER(gLinearClampSampler)
GP_UAV_TEXTURE(gOutMultiScattering)
GP_END_SHADER_PARAMS()

/// @brief Shader parameters of `AtmosphereDistantSkyLight.hlsl`.
GP_BEGIN_SHADER_PARAMS(DistantSkyLightParams)
GP_CONSTANTS(AtmosphereGlobals, globals)
GP_TEXTURE(gTransmittance)
GP_TEXTURE(gMultiScattering)
GP_SAMPLER(gLinearClampSampler)
GP_UAV_BUFFER(gOutDistantSkyLight)
GP_END_SHADER_PARAMS()

/// @brief Shader parameters of `AtmosphereSkyView.hlsl`.
GP_BEGIN_SHADER_PARAMS(SkyViewParams)
GP_CONSTANTS(AtmosphereGlobals, globals)
GP_TEXTURE(gTransmittance)
GP_TEXTURE(gMultiScattering)
GP_SAMPLER(gLinearClampSampler)
GP_SRV_BUFFER(gDistantSkyLight)
GP_UAV_TEXTURE(gOutSkyView)
GP_END_SHADER_PARAMS()

/// @brief Shader parameters of `AtmosphereAerialPerspective.hlsl` `buildCS`.
GP_BEGIN_SHADER_PARAMS(AerialBuildParams)
GP_CONSTANTS(AerialGlobals, globals)
GP_TEXTURE(gTransmittance)
GP_SAMPLER(gLinearClampSampler)
GP_TEXTURE(gMultiScattering)
GP_UAV_TEXTURE(gOutAerialPerspective)
GP_END_SHADER_PARAMS()

/// @brief Shader parameters of `AtmosphereAerialPerspective.hlsl` `applyCS`.
GP_BEGIN_SHADER_PARAMS(AerialApplyParams)
GP_CONSTANTS(AerialGlobals, globals)
GP_TEXTURE(gTransmittance)
GP_SAMPLER(gLinearClampSampler)
GP_TEXTURE(gSkyView)
GP_TEXTURE(gAerialPerspective)
GP_TEXTURE(gSceneDepth)
GP_UAV_TEXTURE(gSceneColor)
GP_END_SHADER_PARAMS()

/// @brief Shader parameters of `AtmosphereSkyCapture.hlsl`.
GP_BEGIN_SHADER_PARAMS(SkyCaptureParams)
GP_CONSTANTS(SkyCaptureGlobals, globals)
GP_TEXTURE(gSkyView)
GP_SAMPLER(gLinearClampSampler)
GP_UAV_TEXTURE(gSkyIBL)
GP_END_SHADER_PARAMS()

/// @brief Describes one 2D table.
/// @param[in] name Debug name.
/// @param[in] width Width in texels.
/// @param[in] height Height in texels.
/// @return Creation description.
[[nodiscard]] TextureCreateDesc makeTableDesc(const char* const name, const UInt32 width, const UInt32 height) noexcept
{
    return TextureCreateDesc::create2D(
               name, static_cast<Int32>(width), static_cast<Int32>(height), rhi::PixelFormat::R16G16B16A16_Float
    )
        .setFlags(kTableFlags)
        .setInitialState(ResourceAccess::SRVCompute);
}

/// @brief Describes the write view of a whole table.
/// @param[in] dimension Table dimension.
/// @return View description.
[[nodiscard]] rhi::view::ViewDesc makeTableUAVDesc(
    const rhi::resource::TextureDimension dimension = rhi::resource::TextureDimension::Texture2D
) noexcept
{
    return rhi::view::ViewDesc::createTextureUAV().setDimension(dimension).setMipLevel(0u).asViewDesc();
}

/// @brief Fills the constants both aerial perspective passes share.
/// @param[in] inputs Sky and camera.
/// @param[in] width Target width.
/// @param[in] height Target height.
/// @param[in] writesSky Whether `applyCS` draws the sky.
/// @return The constants.
[[nodiscard]] AerialGlobals makeAerialGlobals(
    const AtmosphereInputs& inputs, const UInt32 width, const UInt32 height, const bool writesSky
) noexcept
{
    AerialGlobals globals{};
    globals.atmosphere = inputs.sky.atmosphere;
    rendercore::toGpuColumnMajor(inputs.invViewProj, globals.invViewProj);
    gp::memory::copyMemory(globals.cameraPosition, inputs.cameraPosition, sizeof(inputs.cameraPosition));
    globals.cameraPosition[3] = inputs.preExposure;
    globals.targetSize[0] = width;
    globals.targetSize[1] = height;
    globals.targetSize[2] = writesSky ? 1u : 0u;
    return globals;
}

/// @brief Adds one dispatch of the sky capture.
/// @param[in,out] builder Graph builder.
/// @param[in] shaders Compiled shaders.
/// @param[in] inputs Sky and sampler.
/// @param[in] skyView Sky view table; any 2D texture with the procedural sky, which never reads it.
/// @param[in] atlas Atlas to write.
/// @param[in] firstQuadrant First quadrant.
/// @param[in] quadrantCount Quadrants to write; 0 declares the pass and dispatches nothing.
void addSkyCapturePass(
    gp::rdg::RDGBuilder& builder,
    const AtmosphereShaders& shaders,
    const AtmosphereInputs& inputs,
    const gp::rdg::RDGTextureHandle skyView,
    const gp::rdg::RDGTextureHandle atlas,
    const UInt32 firstQuadrant,
    const UInt32 quadrantCount
) noexcept
{
    SkyCaptureParams params{};
    params.globals.atmosphere = inputs.sky.atmosphere;
    gp::memory::copyMemory(params.globals.sunDirection, inputs.sky.proceduralSun, sizeof(inputs.sky.proceduralSun));
    params.globals.capture[0] = firstQuadrant;
    params.globals.capture[1] = kSkyCaptureQuadrantSize;
    params.gSkyView = skyView;
    params.gLinearClampSampler = inputs.linearClampSampler;
    params.gSkyIBL = builder.createUAV(atlas, makeTableUAVDesc());
    constexpr UInt32 kGroups = kSkyCaptureQuadrantSize / kGroupSize;
    static_cast<void>(gp::rdg::addComputePass(
        builder,
        "AtmosphereSkyCapture",
        params,
        shaders.skyCapture,
        gp::rdg::RDGGroupCount{ kGroups, kGroups, quadrantCount },
        gp::rdg::RDGPassFlags::AsyncCompute
    ));
}

}   // namespace

bool AtmosphereResources::ensureAllocated() noexcept
{
    if (m_skyCaptures[1].isValid())
    {
        return true;
    }
    if (!rhi::hasValidDynamicRHI())
    {
        return false;
    }
    release();
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    constexpr UInt32 kAtlasSize = kSkyCaptureQuadrantSize * 2u;
    m_transmittance =
        cmdList.createTexture(makeTableDesc("AtmosphereTransmittance", kTransmittanceWidth, kTransmittanceHeight));
    m_multiScattering =
        cmdList.createTexture(makeTableDesc("AtmosphereMultiScattering", kMultiScatteringSize, kMultiScatteringSize));
    m_skyCaptures[0] = cmdList.createTexture(makeTableDesc("SkyIBL0", kAtlasSize, kAtlasSize));
    m_skyCaptures[1] = cmdList.createTexture(makeTableDesc("SkyIBL1", kAtlasSize, kAtlasSize));
    return m_transmittance.isValid() && m_multiScattering.isValid() && m_skyCaptures[0].isValid() &&
           m_skyCaptures[1].isValid();
}

void AtmosphereResources::release() noexcept
{
    *this = AtmosphereResources{};
}

AtmosphereFrameData addAtmospherePasses(
    gp::rdg::RDGBuilder& builder,
    AtmosphereResources& resources,
    const AtmosphereShaders& shaders,
    const AtmosphereInputs& inputs
) noexcept
{
    AtmosphereFrameData frame{};
    frame.params = inputs.sky.atmosphere;
    if (!inputs.hasView || !resources.ensureAllocated())
    {
        // Nothing to light: the readers still need an atlas to declare their edges on.
        constexpr UInt32 kAtlasSize = kSkyCaptureQuadrantSize * 2u;
        frame.skyCapture = builder.createTexture("SkyIBL", makeTableDesc("SkyIBL", kAtlasSize, kAtlasSize));
        addSkyCapturePass(builder, shaders, inputs, gp::rdg::RDGTextureHandle{}, frame.skyCapture, 0u, 0u);
        return frame;
    }

    constexpr gp::rdg::RDGPassFlags kAsync = gp::rdg::RDGPassFlags::AsyncCompute;
    if (inputs.sky.atmosphere.isEnabled != 0u)
    {
        frame.transmittance = builder.importExternalTexture(
            "AtmosphereTransmittance",
            resources.m_transmittance.get(),
            ResourceAccess::SRVCompute,
            ResourceAccess::SRVCompute
        );
        frame.multiScattering = builder.importExternalTexture(
            "AtmosphereMultiScattering",
            resources.m_multiScattering.get(),
            ResourceAccess::SRVCompute,
            ResourceAccess::SRVCompute
        );
        const rendercore::AtmosphereMediumParams& medium = inputs.sky.atmosphere.medium;
        if (!resources.m_hasMediumTables ||
            gp::memory::compareMemory(&resources.m_builtMedium, &medium, sizeof(medium)) != 0)
        {
            TransmittanceParams transmittance{};
            transmittance.globals.atmosphere = frame.params;
            transmittance.gOutTransmittance = builder.createUAV(frame.transmittance, makeTableUAVDesc());
            static_cast<void>(gp::rdg::addComputePass(
                builder,
                "AtmosphereTransmittance",
                transmittance,
                shaders.transmittance,
                gp::rdg::RDGGroupCount{ kTransmittanceWidth / kGroupSize, kTransmittanceHeight / kGroupSize, 1u },
                kAsync
            ));

            MultiScatteringParams multiScattering{};
            multiScattering.globals.atmosphere = frame.params;
            multiScattering.gTransmittance = frame.transmittance;
            multiScattering.gLinearClampSampler = inputs.linearClampSampler;
            multiScattering.gOutMultiScattering = builder.createUAV(frame.multiScattering, makeTableUAVDesc());
            constexpr UInt32 kGroups = kMultiScatteringSize / kGroupSize;
            static_cast<void>(gp::rdg::addComputePass(
                builder,
                "AtmosphereMultiScattering",
                multiScattering,
                shaders.multiScattering,
                gp::rdg::RDGGroupCount{ kGroups, kGroups, 1u },
                kAsync
            ));
            resources.m_builtMedium = medium;
            resources.m_hasMediumTables = true;
        }

        constexpr UInt32 kStride = 4u * static_cast<UInt32>(sizeof(Float32));
        frame.distantSkyLight = builder.createBuffer(
            "AtmosphereDistantSkyLight",
            rhi::resource::BufferCreateDesc::createStructured("AtmosphereDistantSkyLight", 3u * kStride, kStride)
                .setUsage(
                    rhi::resource::BufferUsageFlags::ShaderResource | rhi::resource::BufferUsageFlags::UnorderedAccess |
                    rhi::resource::BufferUsageFlags::StructuredBuffer | rhi::resource::BufferUsageFlags::SourceCopy
                )
        );
        DistantSkyLightParams distant{};
        distant.globals.atmosphere = frame.params;
        distant.gTransmittance = frame.transmittance;
        distant.gMultiScattering = frame.multiScattering;
        distant.gLinearClampSampler = inputs.linearClampSampler;
        distant.gOutDistantSkyLight = builder.createUAV(
            frame.distantSkyLight,
            rhi::view::ViewDesc::createBufferUAV()
                .setType(rhi::view::BufferViewType::Structured)
                .setStride(kStride)
                .setNumElements(3u)
                .asViewDesc()
        );
        static_cast<void>(gp::rdg::addComputePass(
            builder,
            "AtmosphereDistantSkyLight",
            distant,
            shaders.distantSkyLight,
            gp::rdg::RDGGroupCount{ 1u, 1u, 1u },
            kAsync
        ));

        frame.skyView = builder.createTexture(
            "AtmosphereSkyView", makeTableDesc("AtmosphereSkyView", kSkyViewWidth, kSkyViewHeight)
        );
        SkyViewParams skyView{};
        skyView.globals.atmosphere = frame.params;
        skyView.gTransmittance = frame.transmittance;
        skyView.gMultiScattering = frame.multiScattering;
        skyView.gLinearClampSampler = inputs.linearClampSampler;
        skyView.gDistantSkyLight = builder.createSRV(
            frame.distantSkyLight,
            rhi::view::ViewDesc::createBufferSRV()
                .setType(rhi::view::BufferViewType::Structured)
                .setStride(kStride)
                .setNumElements(3u)
                .asViewDesc()
        );
        skyView.gOutSkyView = builder.createUAV(frame.skyView, makeTableUAVDesc());
        static_cast<void>(gp::rdg::addComputePass(
            builder,
            "AtmosphereSkyView",
            skyView,
            shaders.skyView,
            gp::rdg::RDGGroupCount{ kSkyViewWidth / kGroupSize, kSkyViewHeight / kGroupSize, 1u },
            kAsync
        ));

        frame.aerialPerspective = builder.createTexture(
            "AtmosphereAerialPerspective",
            TextureCreateDesc::create3D(
                "AtmosphereAerialPerspective",
                static_cast<Int32>(kAerialSize),
                static_cast<Int32>(kAerialSize),
                static_cast<Int32>(kAerialSliceCount),
                rhi::PixelFormat::R16G16B16A16_Float
            )
                .setFlags(kTableFlags)
                .setInitialState(ResourceAccess::SRVCompute)
        );
        AerialBuildParams aerial{};
        aerial.globals = makeAerialGlobals(inputs, kAerialSize, kAerialSize, false);
        aerial.gTransmittance = frame.transmittance;
        aerial.gLinearClampSampler = inputs.linearClampSampler;
        aerial.gMultiScattering = frame.multiScattering;
        aerial.gOutAerialPerspective =
            builder.createUAV(frame.aerialPerspective, makeTableUAVDesc(rhi::resource::TextureDimension::Texture3D));
        static_cast<void>(gp::rdg::addComputePass(
            builder,
            "AtmosphereAerialPerspective",
            aerial,
            shaders.aerialBuild,
            gp::rdg::RDGGroupCount{ kAerialSize / kGroupSize, kAerialSize / kGroupSize, 1u },
            kAsync
        ));
    }

    const SkyCaptureStep step = resources.m_schedule.advance(inputs.sky);
    const auto importAtlas = [&builder, &resources](const UInt32 index) -> gp::rdg::RDGTextureHandle
    {
        return builder.importExternalTexture(
            (index == 0u) ? "SkyIBL0" : "SkyIBL1",
            resources.m_skyCaptures[index].get(),
            ResourceAccess::SRVCompute,
            ResourceAccess::SRVCompute
        );
    };
    frame.skyCapture = importAtlas(step.readIndex);
    if (step.quadrantCount > 0u)
    {
        const gp::rdg::RDGTextureHandle target =
            (step.writeIndex == step.readIndex) ? frame.skyCapture : importAtlas(step.writeIndex);
        // The procedural sky reads no table: the other atlas keeps the descriptor valid.
        const gp::rdg::RDGTextureHandle skyView =
            frame.skyView.isValid()
                ? frame.skyView
                : ((step.writeIndex == step.readIndex) ? importAtlas(1u - step.writeIndex) : frame.skyCapture);
        // The filtered quadrants read quadrant 0, so it gets its own dispatch, and a barrier after it.
        UInt32 first = step.firstQuadrant;
        UInt32 count = step.quadrantCount;
        if (first == 0u)
        {
            addSkyCapturePass(builder, shaders, inputs, skyView, target, 0u, 1u);
            ++first;
            --count;
        }
        if (count > 0u)
        {
            addSkyCapturePass(builder, shaders, inputs, skyView, target, first, count);
        }
    }
    return frame;
}

void addAtmosphereApplyPass(
    gp::rdg::RDGBuilder& builder,
    const AtmosphereShaders& shaders,
    const AtmosphereInputs& inputs,
    const AtmosphereFrameData& frameData,
    const gp::rdg::RDGTextureHandle sceneDepth,
    const gp::rdg::RDGTextureHandle sceneColor,
    const UInt32 width,
    const UInt32 height,
    const bool writesSky
) noexcept
{
    AerialApplyParams params{};
    params.globals = makeAerialGlobals(inputs, width, height, writesSky);
    params.gTransmittance = frameData.transmittance;
    params.gLinearClampSampler = inputs.linearClampSampler;
    params.gSkyView = frameData.skyView;
    params.gAerialPerspective = frameData.aerialPerspective;
    params.gSceneDepth = sceneDepth;
    params.gSceneColor = builder.createUAV(sceneColor, makeTableUAVDesc());
    static_cast<void>(gp::rdg::addComputePass(
        builder,
        "AtmosphereApply",
        params,
        shaders.aerialApply,
        gp::rdg::RDGGroupCount{
          gp::math::divideAndRoundUp(width, kGroupSize), gp::math::divideAndRoundUp(height, kGroupSize), 1u }
    ));
}

}   // namespace gp::renderer
