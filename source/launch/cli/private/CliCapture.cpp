// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Linear HDR readback: `capture` writes it to disk, `converge` watches it settle.

#include "builder/RDGBuilder.hpp"
#include "CliApplication.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "device/DynamicRHI.hpp"
#include "logging/LogFormatter.hpp"
#include "maths/simd/packing/PackVector4F.hpp"
#include "memory/Memory.hpp"
#include "platforms/base/system/FileSystem.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "transfer/RDGCopyPasses.hpp"
#include <charconv>
#include <utility>

namespace gp::cli
{

namespace
{

/// @brief Texture `capture` writes by default: scene color before anti-aliasing and tone mapping.
constexpr gp::StringView kDefaultHdrTexture = "SceneColorHDR";

/// @brief First frame `converge` looks at; every later check doubles the frame count.
constexpr gp::UInt32 kFirstConvergeCheck = 16u;

/// @brief Share of the image's mean radiance below which `converge` stops counting relative changes: black must not
///        decide, however dark the scene is.
constexpr gp::Float64 kConvergeFloorShare = 0.1;

/// @brief Parses a whole token as a number.
/// @param[in] text Token.
/// @param[out] outValue Receives the number.
/// @return True when all of `text` is a number.
template <typename InValue>
[[nodiscard]] bool parseNumber(const gp::StringView text, InValue& outValue) noexcept
{
    const char* const end = text.data() + text.size();
    const std::from_chars_result result = std::from_chars(text.data(), end, outValue);
    return result.ec == std::errc{} && result.ptr == end;
}

/// @brief Mean per-channel change between two images, relative to their mean.
/// @param[in] a First image.
/// @param[in] b Second image, of the same size.
/// @return `0` for equal images; `0.01` when values moved by 1% on average.
[[nodiscard]] gp::Float32
    computeRelativeChange(const gp::Vector<gp::Float32>& a, const gp::Vector<gp::Float32>& b) noexcept
{
    if (a.isEmpty())
    {
        return 0.0f;
    }
    gp::Float64 total = 0.0;
    for (const gp::Float32 value: b)
    {
        total += static_cast<gp::Float64>(value);
    }
    const gp::Float64 count = static_cast<gp::Float64>(a.size());
    const gp::Float32 floor = static_cast<gp::Float32>(kConvergeFloorShare * total / count) + 1e-6f;
    gp::Float64 sum = 0.0;
    for (gp::USize i = 0u; i < a.size(); ++i)
    {
        const gp::Float32 difference = gp::math::abs(a[i] - b[i]);
        sum += static_cast<gp::Float64>(difference / (0.5f * (a[i] + b[i]) + floor));
    }
    return static_cast<gp::Float32>(sum / count);
}

}   // namespace

bool CliApplication::armHdrCapture(const gp::Name texture) noexcept
{
    if (!m_hdrTarget.isValid())
    {
        const gp::rhi::resource::TextureCreateDesc desc =
            gp::rhi::resource::TextureCreateDesc::create2D(
                "CliHdrCapture",
                static_cast<gp::Int32>(m_width),
                static_cast<gp::Int32>(m_height),
                gp::rhi::PixelFormat::R16G16B16A16_Float
            )
                .setFlags(gp::rhi::resource::TextureCreateFlags::ShaderResource)
                .setInitialState(gp::rhi::sync::ResourceAccess::CopySrc);
        m_hdrTarget = gp::rhi::command::getImmediateCommandList().createTexture(desc);
        if (!m_hdrTarget.isValid())
        {
            writeError("Cannot create the HDR capture target.");
            return false;
        }
    }
    m_hdrSource = texture;
    m_hasHdrCapture = false;
    return true;
}

void CliApplication::copyHdrCapture(
    rdg::RDGBuilder& builder, [[maybe_unused]] const rdg::RDGTextureHandle backBuffer, void* const userData
) noexcept
{
    CliApplication& application = *static_cast<CliApplication*>(userData);
    if (application.m_hdrSource == gp::Name{})
    {
        return;
    }
    const rdg::RDGTextureHandle source = builder.findTextureByName(application.m_hdrSource);
    if (!source.isValid())
    {
        return;
    }
    const gp::rhi::resource::TextureDesc& desc = builder.getTextureNode(source)->desc;
    if (desc.format != gp::rhi::PixelFormat::R16G16B16A16_Float ||
        desc.extent.x != static_cast<gp::Int32>(application.m_width) ||
        desc.extent.y != static_cast<gp::Int32>(application.m_height))
    {
        return;
    }
    const rdg::RDGTextureHandle target = builder.importExternalTexture(
        "CliHdrCapture",
        application.m_hdrTarget.get(),
        gp::rhi::sync::ResourceAccess::CopySrc,
        gp::rhi::sync::ResourceAccess::CopySrc
    );
    application.m_hasHdrCapture = rdg::addCopyTexturePass(builder, source, target).isValid();
}

bool CliApplication::readHdrCapture(gp::Vector<gp::Float32>& outRgb) noexcept
{
    const gp::Name source = m_hdrSource;
    m_hdrSource = gp::Name{};
    if (!m_hasHdrCapture)
    {
        gp::FixedString<511> message{};
        writeError(
            gp::log::formatTo(
                message, "The frame has no R16G16B16A16_Float texture '{}' of the render size (see 'textures').", source
            )
        );
        return false;
    }

    gp::rhi::DynamicRHI* const rhi = gp::rhi::getDynamicRHI();
    gp::rhi::command::CommandListImmediate& cmdList = gp::rhi::command::getImmediateCommandList();
    cmdList.blockUntilGPUIdle(true);
    gp::rhi::resource::TextureLockArgs lockArgs{};
    lockArgs.texture = m_hdrTarget.get();
    lockArgs.mipIndex = 0u;
    lockArgs.lockMode = gp::rhi::resource::ResourceLockMode::ReadOnly;
    const gp::rhi::resource::TextureLockResult locked = rhi->lockTexture(cmdList, lockArgs);
    if (locked.data == nullptr)
    {
        writeError("Cannot lock the HDR capture target for readback.");
        return false;
    }
    // Scene color is stored pre-exposed; the file holds radiance.
    const bool isSceneColor = source == gp::Name("SceneColorHDR") || source == gp::Name("SceneColorTAA");
    const gp::Float32 toRadiance = isSceneColor ? 1.0f / m_engine.getDeferredRenderer().getPreExposure() : 1.0f;
    outRgb.resize(static_cast<gp::USize>(m_width) * m_height * 3u, 0.0f);
    gp::Float32* out = outRgb.data();
    for (gp::UInt32 y = 0u; y < m_height; ++y)
    {
        const gp::UInt16* const row = reinterpret_cast<const gp::UInt16*>(
            static_cast<const gp::UInt8*>(locked.data) + static_cast<gp::USize>(y) * locked.stride
        );
        for (gp::UInt32 x = 0u; x < m_width; ++x)
        {
            for (gp::UInt32 channel = 0u; channel < 3u; ++channel)
            {
                *out++ = gp::simd::detail::halfToFloat(row[x * 4u + channel]) * toRadiance;
            }
        }
    }
    rhi->unlockTexture(cmdList, lockArgs);
    return true;
}

CommandResult CliApplication::cmdCapture(const gp::StringView* const args, const gp::UInt32 argCount) noexcept
{
    if (argCount < 2u || argCount > 3u)
    {
        return CommandResult::Usage;
    }
    if (m_yieldCount == 0u)
    {
        return armHdrCapture(gp::Name((argCount == 3u) ? args[2] : kDefaultHdrTexture)) ? CommandResult::Yield
                                                                                        : CommandResult::Failed;
    }
    gp::Vector<gp::Float32> rgb{};
    if (!readHdrCapture(rgb))
    {
        return CommandResult::Failed;
    }

    // Portable float map: a text header (negative scale: little-endian), then rows from the bottom up.
    gp::FixedString<1023> path{};
    gp::log::formatTo(path, "{}/{}.pfm", m_outputDirectory, args[1]);
    gp::FixedString<1023> message{};
    gp::FixedString<63> header{};
    gp::log::formatTo(header, "PF\n{} {}\n-1.0\n", m_width, m_height);
    const gp::USize rowBytes = static_cast<gp::USize>(m_width) * 3u * sizeof(gp::Float32);
    gp::Vector<gp::UInt8> bytes(header.size() + rowBytes * m_height, 0u);
    gp::memory::copyMemory(bytes.data(), header.data(), header.size());
    for (gp::UInt32 y = 0u; y < m_height; ++y)
    {
        gp::memory::copyMemory(
            bytes.data() + header.size() + (m_height - 1u - y) * rowBytes,
            reinterpret_cast<const gp::UInt8*>(rgb.data()) + y * rowBytes,
            rowBytes
        );
    }
    const bool isWritten = gp::platform::FileSystem::writeAllBytes(path, bytes.data(), bytes.size()).hasValue();
    if (!isWritten)
    {
        writeError(gp::log::formatTo(message, "Cannot write '{}'.", path));
        return CommandResult::Failed;
    }
    writeOutput(gp::log::formatTo(message, "wrote {}", path));
    return CommandResult::Done;
}

CommandResult CliApplication::cmdConverge(const gp::StringView* const args, const gp::UInt32 argCount) noexcept
{
    gp::Float32 threshold = 0.01f;
    gp::UInt32 maxFrames = 4096u;
    if (argCount > 3u || (argCount > 1u && !parseNumber(args[1], threshold)) ||
        (argCount > 2u && !parseNumber(args[2], maxFrames)) || !(threshold > 0.0f))
    {
        return CommandResult::Usage;
    }

    const gp::UInt32 sampleCount = m_engine.getDeferredRenderer().getPathTracingSampleCount();
    if (m_yieldCount == 0u)
    {
        m_convergeImage.clear();
        m_convergeCheckFrame = kFirstConvergeCheck;
        m_convergeSampleCount = 0u;
        return CommandResult::Yield;
    }
    if (sampleCount <= m_convergeSampleCount)
    {
        writeError(
            (sampleCount == 0u)
                ? "No path tracing: 'set enablePathTracing 1' and 'set pathTracingReferenceMode 1' first."
                : "The accumulation restarted or is off: is 'pathTracingReferenceMode' on and the scene still?"
        );
        return CommandResult::Failed;
    }
    m_convergeSampleCount = sampleCount;

    if (m_yieldCount + 1u == m_convergeCheckFrame)
    {
        return armHdrCapture(gp::Name(kDefaultHdrTexture)) ? CommandResult::Yield : CommandResult::Failed;
    }
    if (m_yieldCount < m_convergeCheckFrame)
    {
        return CommandResult::Yield;
    }

    gp::Vector<gp::Float32> image{};
    if (!readHdrCapture(image))
    {
        return CommandResult::Failed;
    }
    // Twice the samples moved the image by about the error that is left in it.
    const bool hasPrevious = !m_convergeImage.isEmpty();
    const gp::Float32 change = hasPrevious ? computeRelativeChange(m_convergeImage, image) : 1.0f;
    const bool isConverged = hasPrevious && change < threshold;
    if (isConverged || m_convergeCheckFrame * 2u > maxFrames)
    {
        gp::FixedString<255> message{};
        writeOutput(
            gp::log::formatTo(
                message,
                "{} at {} samples per pixel: last doubling changed the image by {:.3f}% (threshold {:.3f}%)",
                isConverged ? "converged" : "NOT converged",
                sampleCount,
                static_cast<gp::Float64>(change * 100.0f),
                static_cast<gp::Float64>(threshold * 100.0f)
            )
        );
        m_convergeImage.clear();
        return CommandResult::Done;
    }
    m_convergeImage = std::move(image);
    m_convergeCheckFrame *= 2u;
    return CommandResult::Yield;
}

CommandResult CliApplication::cmdAmbient(const gp::StringView* const args, const gp::UInt32 argCount) noexcept
{
    gp::Float32 scale = 0.0f;
    if (argCount != 2u || !parseNumber(args[1], scale) || !(scale >= 0.0f))
    {
        return CommandResult::Usage;
    }
    m_ambientIntensity = scale;
    return CommandResult::Done;
}

}   // namespace gp::cli
