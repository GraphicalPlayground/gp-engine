// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "DxcArgumentBuilder.hpp"

namespace gp::shaderc::dxc
{

namespace
{

/// @brief Appends a UTF-8 argument to `outArgs.storage`.
/// @param[in,out] outArgs Destination argument list.
/// @param[in] arg UTF-8 argument string.
void pushArg(DxcArgumentList& outArgs, const gp::StringView arg) noexcept
{
    outArgs.storage.pushBack(utf8ToWide(arg));
}

}   // namespace

gp::WString utf8ToWide(const gp::StringView utf8) noexcept
{
    gp::WString out{};
    out.reserve(utf8.size());
    gp::USize i = 0u;
    const gp::USize len = utf8.size();

    while (i < len)
    {
        const gp::UInt8 b0 = static_cast<gp::UInt8>(utf8[i]);
        gp::UInt32 cp = 0u;

        if ((b0 & 0x80u) == 0u)
        {
            cp = b0;
            ++i;
        }
        else if (((b0 & 0xE0u) == 0xC0u) && ((i + 1u) < len))
        {
            const gp::UInt8 b1 = static_cast<gp::UInt8>(utf8[i + 1u]);
            cp = (static_cast<gp::UInt32>(b0 & 0x1Fu) << 6u) | static_cast<gp::UInt32>(b1 & 0x3Fu);
            i += 2u;
        }
        else if (((b0 & 0xF0u) == 0xE0u) && ((i + 2u) < len))
        {
            const gp::UInt8 b1 = static_cast<gp::UInt8>(utf8[i + 1u]);
            const gp::UInt8 b2 = static_cast<gp::UInt8>(utf8[i + 2u]);
            cp = (static_cast<gp::UInt32>(b0 & 0x0Fu) << 12u) | (static_cast<gp::UInt32>(b1 & 0x3Fu) << 6u) |
                 static_cast<gp::UInt32>(b2 & 0x3Fu);
            i += 3u;
        }
        else if (((b0 & 0xF8u) == 0xF0u) && ((i + 3u) < len))
        {
            const gp::UInt8 b1 = static_cast<gp::UInt8>(utf8[i + 1u]);
            const gp::UInt8 b2 = static_cast<gp::UInt8>(utf8[i + 2u]);
            const gp::UInt8 b3 = static_cast<gp::UInt8>(utf8[i + 3u]);
            cp = (static_cast<gp::UInt32>(b0 & 0x07u) << 18u) | (static_cast<gp::UInt32>(b1 & 0x3Fu) << 12u) |
                 (static_cast<gp::UInt32>(b2 & 0x3Fu) << 6u) | static_cast<gp::UInt32>(b3 & 0x3Fu);
            i += 4u;
        }
        else
        {
            cp = 0xFFFDu;
            ++i;
        }

        if constexpr (sizeof(wchar_t) == 2u)
        {
            if (cp <= 0xFFFFu)
            {
                out.pushBack(static_cast<wchar_t>(cp));
            }
            else
            {
                const gp::UInt32 adjusted = cp - 0x10000u;
                out.pushBack(static_cast<wchar_t>(0xD800u + (adjusted >> 10u)));
                out.pushBack(static_cast<wchar_t>(0xDC00u + (adjusted & 0x3FFu)));
            }
        }
        else
        {
            out.pushBack(static_cast<wchar_t>(cp));
        }
    }

    return out;
}

void buildDxcArguments(
    const ShaderCompileRequest& request,
    const DxcCompileOptions& options,
    const gp::StringView targetProfile,
    DxcArgumentList& outArgs
) noexcept
{
    outArgs.storage.clear();
    outArgs.pointers.clear();

    // Virtual source filename for diagnostics and relative #include resolution.
    if (!request.virtualPath.isEmpty())
    {
        pushArg(outArgs, request.virtualPath.view());
    }
    else
    {
        pushArg(outArgs, gp::StringView("inline.hlsl"));
    }

    // Entry point and shader model profile.
    pushArg(outArgs, gp::StringView("-E"));
    pushArg(outArgs, request.entryPoint.view());
    pushArg(outArgs, gp::StringView("-T"));
    pushArg(outArgs, targetProfile);

    // Optimization level.
    if (hasShaderCompileFlag(request.flags, ShaderCompileFlags::SkipOptimization))
    {
        pushArg(outArgs, gp::StringView("-Od"));
    }
    else
    {
        switch (request.optimizationLevel)
        {
        case ShaderOptimizationLevel::None:
            pushArg(outArgs, gp::StringView("-O0"));
            break;
        case ShaderOptimizationLevel::Level1:
            pushArg(outArgs, gp::StringView("-O1"));
            break;
        case ShaderOptimizationLevel::Level2:
            pushArg(outArgs, gp::StringView("-O2"));
            break;
        case ShaderOptimizationLevel::Level3:
        default:
            pushArg(outArgs, gp::StringView("-O3"));
            break;
        }
    }

    // Matrix packing convention.
    if (request.matrixPacking == ShaderMatrixPacking::RowMajor)
    {
        pushArg(outArgs, gp::StringView("-Zpr"));
    }
    else
    {
        pushArg(outArgs, gp::StringView("-Zpc"));
    }

    // Debug / strictness / feature flags.
    if (hasShaderCompileFlag(request.flags, ShaderCompileFlags::DebugInfo))
    {
        pushArg(outArgs, gp::StringView("-Zi"));
    }
    if (hasShaderCompileFlag(request.flags, ShaderCompileFlags::EmbedDebugInfo))
    {
        pushArg(outArgs, gp::StringView("-Qembed_debug"));
    }
    if (hasShaderCompileFlag(request.flags, ShaderCompileFlags::WarningsAsErrors))
    {
        pushArg(outArgs, gp::StringView("-WX"));
    }
    if (hasShaderCompileFlag(request.flags, ShaderCompileFlags::Enable16BitTypes))
    {
        pushArg(outArgs, gp::StringView("-enable-16bit-types"));
    }

    // Target IR flags.
    if (options.targetIR == DxcTargetIR::Spirv)
    {
        pushArg(outArgs, gp::StringView("-spirv"));

        gp::String envArg("-fspv-target-env=");
        envArg.append(
            options.vulkan.targetEnv.isEmpty() ? gp::StringView("vulkan1.3") : options.vulkan.targetEnv.view()
        );
        pushArg(outArgs, envArg.view());

        if (options.vulkan.useDxLayout)
        {
            pushArg(outArgs, gp::StringView("-fvk-use-dx-layout"));
        }
        if (options.vulkan.emitReflectDecorations)
        {
            pushArg(outArgs, gp::StringView("-fspv-reflect"));
        }
        if (options.vulkan.autoShiftBindings)
        {
            pushArg(outArgs, gp::StringView("-fvk-auto-shift-bindings"));
        }

        if (hasShaderCompileFlag(request.flags, ShaderCompileFlags::InvertViewportY) &&
            rhi::shader::isValidPreRasterizationFrequency(request.frequency))
        {
            pushArg(outArgs, gp::StringView("-fvk-invert-y"));
        }
    }

    // Canonical sorted preprocessor defines.
    ShaderMacroSet sortedMacros = request.macros;
    sortedMacros.sortAndDeduplicate();
    for (const ShaderMacroDefinition& macro: sortedMacros.getMacros())
    {
        pushArg(outArgs, gp::StringView("-D"));
        pushArg(outArgs, macro.formatAsDefineString().view());
    }

    // Build contiguous pointer array after `storage` has finished growing.
    outArgs.pointers.reserve(outArgs.storage.size());
    for (const gp::WString& arg: outArgs.storage)
    {
        outArgs.pointers.pushBack(arg.cString());
    }
}

}   // namespace gp::shaderc::dxc
