// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "DxcCompiler.hpp"
#include "FileSystemIncludeResolver.hpp"
#include "memory/pointers/UniquePtr.hpp"
#include "platforms/base/system/ScopedThread.hpp"
#include "ShaderCompileDesc.hpp"
#include "threading/atomics/Atomic.hpp"
#include <gtest/gtest.h>

namespace gp::shaderc::dxc::tests
{

namespace
{

/// @brief Standard SPIR-V magic word (`0x07230203`).
inline constexpr gp::UInt32 kSpirvMagic = 0x07230203u;

/// @brief Reads the first 32-bit little-endian word from a byte buffer.
/// @param[in] bytes Compiled bytecode buffer.
/// @return First 32-bit word, or `0` if buffer has fewer than 4 bytes.
[[nodiscard]] gp::UInt32 readFirstWord(const gp::Vector<gp::UInt8>& bytes) noexcept
{
    if (bytes.size() < 4u)
    {
        return 0u;
    }
    return static_cast<gp::UInt32>(bytes[0u]) | (static_cast<gp::UInt32>(bytes[1u]) << 8u) |
           (static_cast<gp::UInt32>(bytes[2u]) << 16u) | (static_cast<gp::UInt32>(bytes[3u]) << 24u);
}

}   // namespace

TEST(DxcCompilerTest, TargetProfileMapsFrequenciesAndShaderModels)
{
    gp::String profile{};
    ASSERT_TRUE(DxcCompiler::getTargetProfile(rhi::shader::ShaderFrequency::Vertex, ShaderModel::SM_6_6, profile));
    EXPECT_EQ(profile.view(), gp::StringView("vs_6_6"));

    ASSERT_TRUE(DxcCompiler::getTargetProfile(rhi::shader::ShaderFrequency::Pixel, ShaderModel::SM_6_5, profile));
    EXPECT_EQ(profile.view(), gp::StringView("ps_6_5"));

    ASSERT_TRUE(DxcCompiler::getTargetProfile(rhi::shader::ShaderFrequency::Compute, ShaderModel::SM_6_8, profile));
    EXPECT_EQ(profile.view(), gp::StringView("cs_6_8"));

    ASSERT_TRUE(DxcCompiler::getTargetProfile(rhi::shader::ShaderFrequency::Mesh, ShaderModel::SM_6_6, profile));
    EXPECT_EQ(profile.view(), gp::StringView("ms_6_6"));

    ASSERT_TRUE(DxcCompiler::getTargetProfile(rhi::shader::ShaderFrequency::RayGen, ShaderModel::SM_6_6, profile));
    EXPECT_EQ(profile.view(), gp::StringView("lib_6_6"));
}

TEST(DxcCompilerTest, ParseDiagnosticsHandlesClangMsvcAndGlobalFormats)
{
    const gp::StringView sample(
        "/Engine/Shaders/Test.hlsl:14:9: error: use of undeclared identifier 'foo'\n"
        "C:/Shaders/Lit.hlsl(22,5): warning: truncation of float4 to float3\n"
        "/Engine/Shaders/Common.hlsli:3:1: note: expanded from macro\n"
        "error: entry point 'mainVS' not found\n"
    );

    ShaderDiagnosticList list{};
    DxcCompiler::parseDiagnostics(sample, list);

    ASSERT_EQ(list.getTotalCount(), 4u);
    EXPECT_EQ(list.getErrorCount(), 2u);
    EXPECT_EQ(list.getWarningCount(), 1u);

    const gp::ConstVectorView<ShaderDiagnostic> diags = list.getDiagnostics();
    EXPECT_EQ(diags[0u].filePath.view(), gp::StringView("/Engine/Shaders/Test.hlsl"));
    EXPECT_EQ(diags[0u].line, 14u);
    EXPECT_EQ(diags[0u].column, 9u);
    EXPECT_TRUE(diags[0u].isError());

    EXPECT_EQ(diags[1u].filePath.view(), gp::StringView("C:/Shaders/Lit.hlsl"));
    EXPECT_EQ(diags[1u].line, 22u);
    EXPECT_EQ(diags[1u].column, 5u);
    EXPECT_TRUE(diags[1u].isWarning());

    EXPECT_TRUE(diags[2u].isNote());
    EXPECT_EQ(diags[2u].line, 3u);

    EXPECT_TRUE(diags[3u].isError());
    EXPECT_TRUE(diags[3u].filePath.isEmpty());
}

TEST(DxcCompilerTest, CompilesVertexPixelAndComputeShadersToValidSpirv)
{
    DxcCompileOptions options{};
    options.targetIR = DxcTargetIR::Spirv;

    // 1. Vertex shader
    {
        ShaderCompileRequest req{};
        req.virtualPath = gp::String("/Engine/Shaders/Triangle.hlsl");
        req.entryPoint = gp::String("mainVS");
        req.frequency = rhi::shader::ShaderFrequency::Vertex;
        req.sourceOverride = gp::String(
            "float4 mainVS(uint vid : SV_VertexID) : SV_Position {\n"
            "    return float4(0.0, 0.0, 0.0, 1.0);\n"
            "}\n"
        );

        DxcCompileOutput out{};
        ASSERT_TRUE(DxcCompiler::compile(req, options, nullptr, out)) << out.diagnostics.formatAll().cString();
        EXPECT_TRUE(out.isValid());
        EXPECT_EQ(out.bytecode.size() % 4u, 0u);
        EXPECT_EQ(readFirstWord(out.bytecode), kSpirvMagic);
    }

    // 2. Pixel shader with descriptor set shift (set 1)
    {
        DxcCompileOptions psOptions = options;
        psOptions.vulkan.descriptorSetIndex = 1u;

        ShaderCompileRequest req{};
        req.virtualPath = gp::String("/Engine/Shaders/Triangle.hlsl");
        req.entryPoint = gp::String("mainPS");
        req.frequency = rhi::shader::ShaderFrequency::Pixel;
        req.sourceOverride = gp::String(
            "cbuffer Material : register(b0) { float4 baseColor; };\n" "float4 mainPS() : SV_Target0 { return baseColor; }\n"
        );

        DxcCompileOutput out{};
        ASSERT_TRUE(DxcCompiler::compile(req, psOptions, nullptr, out)) << out.diagnostics.formatAll().cString();
        EXPECT_TRUE(out.isValid());
        EXPECT_EQ(readFirstWord(out.bytecode), kSpirvMagic);
    }

    // 3. Compute shader
    {
        ShaderCompileRequest req{};
        req.virtualPath = gp::String("/Engine/Shaders/Clear.hlsl");
        req.entryPoint = gp::String("mainCS");
        req.frequency = rhi::shader::ShaderFrequency::Compute;
        req.sourceOverride = gp::String(
            "RWStructuredBuffer<uint> g_out : register(u0);\n"
            "[numthreads(64, 1, 1)]\n"
            "void mainCS(uint3 tid : SV_DispatchThreadID) { g_out[tid.x] = tid.x; }\n"
        );

        DxcCompileOutput out{};
        ASSERT_TRUE(DxcCompiler::compile(req, options, nullptr, out)) << out.diagnostics.formatAll().cString();
        EXPECT_TRUE(out.isValid());
        EXPECT_EQ(readFirstWord(out.bytecode), kSpirvMagic);
    }
}

TEST(DxcCompilerTest, ResolvesVirtualIncludesAndRecordsDependencies)
{
    FileSystemIncludeResolver resolver{};
    ASSERT_TRUE(resolver.addVirtualFile(
        gp::StringView("/Engine/Shaders/Common.hlsli"),
        gp::StringView("float4 makeColor(float scale) { return float4(scale, scale, scale, 1.0); }\n")
    ));
    ASSERT_TRUE(resolver.addVirtualFile(
        gp::StringView("/Engine/Shaders/SimplePS.hlsl"),
        gp::StringView(
            "#include \"Common.hlsli\"\n" "float4 mainPS() : SV_Target0 {\n" "#if USE_BRIGHT\n" "    return makeColor(2.0);\n" "#else\n" "    return makeColor(0.5);\n" "#endif\n" "}\n"
        )
    ));

    ShaderCompileRequest req{};
    req.virtualPath = gp::String("/Engine/Shaders/SimplePS.hlsl");
    req.entryPoint = gp::String("mainPS");
    req.frequency = rhi::shader::ShaderFrequency::Pixel;
    req.macros.defineBool(gp::StringView("USE_BRIGHT"), true);

    DxcCompileOptions options{};
    options.targetIR = DxcTargetIR::Spirv;

    DxcCompileOutput out{};
    ASSERT_TRUE(DxcCompiler::compile(req, options, &resolver, out)) << out.diagnostics.formatAll().cString();
    EXPECT_TRUE(out.isValid());
    EXPECT_EQ(readFirstWord(out.bytecode), kSpirvMagic);

    // Root file + included Common.hlsli must both be recorded
    ASSERT_EQ(out.dependencies.size(), 2u);
    EXPECT_EQ(out.dependencies[0u].virtualPath.view(), gp::StringView("/Engine/Shaders/SimplePS.hlsl"));
    EXPECT_EQ(out.dependencies[1u].virtualPath.view(), gp::StringView("/Engine/Shaders/Common.hlsli"));
}

TEST(DxcCompilerTest, SyntaxErrorReturnsFalseWithStructuredDiagnostics)
{
    ShaderCompileRequest req{};
    req.virtualPath = gp::String("/Engine/Shaders/Broken.hlsl");
    req.entryPoint = gp::String("mainPS");
    req.frequency = rhi::shader::ShaderFrequency::Pixel;
    req.sourceOverride = gp::String("float4 mainPS() : SV_Target0 { return undeclaredSymbol; }\n");

    DxcCompileOptions options{};
    options.targetIR = DxcTargetIR::Spirv;

    DxcCompileOutput out{};
    EXPECT_FALSE(DxcCompiler::compile(req, options, nullptr, out));
    EXPECT_FALSE(out.isValid());
    EXPECT_TRUE(out.diagnostics.hasErrors());
    ASSERT_GE(out.diagnostics.getErrorCount(), 1u);
}

TEST(DxcCompilerTest, ParallelMultiThreadedCompilationIsThreadSafe)
{
    constexpr gp::UInt32 kThreadCount = 4u;
    constexpr gp::UInt32 kCompilesPerThread = 4u;

    gp::thread::Atomic<gp::UInt32> successCount{ 0u };
    gp::Vector<gp::UniquePtr<gp::platform::ScopedThread>> workers{};
    workers.reserve(kThreadCount);

    for (gp::UInt32 t = 0u; t < kThreadCount; ++t)
    {
        workers.pushBack(
            gp::makeUnique<gp::platform::ScopedThread>(
                [t, &successCount]() -> void
        {
            DxcCompileOptions options{};
            options.targetIR = DxcTargetIR::Spirv;

            for (gp::UInt32 i = 0u; i < kCompilesPerThread; ++i)
            {
                ShaderCompileRequest req{};
                req.virtualPath = gp::String("/Engine/Shaders/Parallel.hlsl");
                req.entryPoint = gp::String("mainCS");
                req.frequency = rhi::shader::ShaderFrequency::Compute;
                req.macros.defineInt(gp::StringView("WORKER_VAL"), static_cast<gp::Int32>((t * 10u) + i));
                req.sourceOverride = gp::String(
                        "RWStructuredBuffer<int> g_buf : register(u0);\n"
                        "[numthreads(1, 1, 1)]\n"
                        "void mainCS() { g_buf[0] = WORKER_VAL; }\n"
                    );

                DxcCompileOutput out{};
                if (DxcCompiler::compile(req, options, nullptr, out) && (readFirstWord(out.bytecode) == kSpirvMagic))
                {
                    successCount.fetchAdd(1u, gp::MemoryOrder::Relaxed);
                }
            }
        }
            )
        );
    }

    for (gp::UniquePtr<gp::platform::ScopedThread>& worker: workers)
    {
        worker->join();
    }

    EXPECT_EQ(successCount.load(gp::MemoryOrder::Acquire), kThreadCount * kCompilesPerThread);
}

}   // namespace gp::shaderc::dxc::tests
