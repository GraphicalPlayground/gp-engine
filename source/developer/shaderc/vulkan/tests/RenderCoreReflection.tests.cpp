// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// ADR-0066 rule R6: every `rendercore` GPU layout has one C++ definition and one HLSL mirror
// (`RenderCoreLayouts.hlsli`). This suite compiles the real mirror with the engine's Vulkan DXC options, reflects the
// raw SPIR-V, and checks every struct's stride and every member's offset and size against `sizeof` / `offsetof`.
// Constants that have no reflection (strides, enum values, limits) are checked by `#error` in the probe itself.

#include "DxcCompiler.hpp"
#include "FileSystemIncludeResolver.hpp"
#include "geometry/MeshLayout.hpp"
#include "geometry/Meshlet.hpp"
#include "geometry/VertexStreams.hpp"
#include "scene/PackedTransform.hpp"
#include "ShaderCompileDesc.hpp"
#include "SpirvThirdParty.hpp"   // IWYU pragma: keep
#include <cstddef>
#include <filesystem>
#include <gtest/gtest.h>
#include <string>
#include <vector>

namespace gp::shaderc::vulkan::tests
{

namespace
{

/// @brief One HLSL struct member as the C++ layout places it.
struct ExpectedMember
{
    const char* name;
    UInt32 offset;
    UInt32 size;
};

/// @brief One mirrored struct: the `StructuredBuffer` exposing it in the probe and its C++ layout.
struct ExpectedLayout
{
    const char* bufferName;
    UInt32 stride;
    std::vector<ExpectedMember> members;
};

/// @brief A `#define` of the mirror and the C++ value it must equal.
struct ExpectedConstant
{
    const char* macro;
    UInt32 value;
};

#define GP_MEMBER(InType, InMember) \
    ExpectedMember { #InMember, static_cast<UInt32>(offsetof(InType, InMember)), static_cast<UInt32>(sizeof(InType::InMember)) }

/// @brief Every mirrored struct. Members the HLSL side merges into one `uint` are spelled out by hand.
std::vector<ExpectedLayout> getExpectedLayouts()
{
    using rendercore::MeshBounds;
    using rendercore::Meshlet;
    using rendercore::MeshletBounds;
    using rendercore::MeshLod;
    using rendercore::MeshSection;
    using rendercore::MeshStreamTable;

    return {
        ExpectedLayout{"gMeshlets",
                       sizeof(Meshlet),
                       { GP_MEMBER(Meshlet, vertexOffset),
                       GP_MEMBER(Meshlet, triangleOffset),
                       GP_MEMBER(Meshlet, vertexCount),
                       GP_MEMBER(Meshlet, triangleCount) }                                                                                            },
        ExpectedLayout{   "gMeshletBounds",
                       sizeof(MeshletBounds),
                       { GP_MEMBER(MeshletBounds, center),
                       GP_MEMBER(MeshletBounds, radius),
                       GP_MEMBER(MeshletBounds, coneAxis),
                       GP_MEMBER(MeshletBounds, coneCutoff) }                                                                                         },
        ExpectedLayout{      "gMeshBounds",
                       sizeof(MeshBounds),
                       { GP_MEMBER(MeshBounds, center),
                       GP_MEMBER(MeshBounds, sphereRadius),
                       GP_MEMBER(MeshBounds, extent),
                       GP_MEMBER(MeshBounds, reserved) }                                                                                              },
        ExpectedLayout{
                       "gMeshLods",                        sizeof(MeshLod),
                       { GP_MEMBER(MeshLod, firstVertex),
                       GP_MEMBER(MeshLod, vertexCount),
                       GP_MEMBER(MeshLod, firstIndex),
                       GP_MEMBER(MeshLod, indexCount),
                       GP_MEMBER(MeshLod, firstMeshlet),
                       GP_MEMBER(MeshLod, meshletCount),
                       // `firstSection` (low 16 bits) and `sectionCount` (high 16 bits) in one `uint`.
                       ExpectedMember{ "sectionRange",
                       static_cast<UInt32>(offsetof(MeshLod, firstSection)),
                       static_cast<UInt32>(sizeof(MeshLod::firstSection) + sizeof(MeshLod::sectionCount)) },
                       GP_MEMBER(MeshLod, geometricError) }                                                                                           },
        ExpectedLayout{    "gMeshSections",
                       sizeof(MeshSection),
                       { GP_MEMBER(MeshSection, uv0ScaleBias),
                       GP_MEMBER(MeshSection, uv1ScaleBias),
                       GP_MEMBER(MeshSection, firstIndex),
                       GP_MEMBER(MeshSection, indexCount),
                       GP_MEMBER(MeshSection, firstMeshlet),
                       GP_MEMBER(MeshSection, meshletCount),
                       GP_MEMBER(MeshSection, materialSlot),
                       GP_MEMBER(MeshSection, reserved) }                                                                                             },
        ExpectedLayout{
                       "gMeshStreamTables",                sizeof(MeshStreamTable),
                       { GP_MEMBER(MeshStreamTable, vertexOffsets),
                       GP_MEMBER(MeshStreamTable, indexOffset),
                       GP_MEMBER(MeshStreamTable, meshletOffset),
                       GP_MEMBER(MeshStreamTable, meshletVertexOffset),
                       GP_MEMBER(MeshStreamTable, meshletTriangleOffset),
                       // The `IndexFormat` byte plus 3 reserved bytes as one `uint`, then the last 4 reserved bytes.
                       ExpectedMember{ "indexFormat", static_cast<UInt32>(offsetof(MeshStreamTable, indexFormat)), 4u },
                       ExpectedMember{ "reserved", static_cast<UInt32>(offsetof(MeshStreamTable, indexFormat)) + 4u, 4u } }                           },
        ExpectedLayout{
                       "gTransforms", sizeof(rendercore::PackedTransform3x4),                      { GP_MEMBER(rendercore::PackedTransform3x4, rows) } },
    };
}

#undef GP_MEMBER

/// @brief Every constant of the mirror with no reflection of its own.
std::vector<ExpectedConstant> getExpectedConstants()
{
    using rendercore::getVertexStreamStride;
    using rendercore::IndexFormat;
    using rendercore::VertexStream;

    return {
        {      "GP_VERTEX_STREAM_POSITION",       static_cast<UInt32>(VertexStream::Position) },
        { "GP_VERTEX_STREAM_TANGENT_FRAME",   static_cast<UInt32>(VertexStream::TangentFrame) },
        {           "GP_VERTEX_STREAM_UV0",            static_cast<UInt32>(VertexStream::UV0) },
        {           "GP_VERTEX_STREAM_UV1",            static_cast<UInt32>(VertexStream::UV1) },
        {         "GP_VERTEX_STREAM_COLOR",          static_cast<UInt32>(VertexStream::Color) },
        {          "GP_VERTEX_STREAM_SKIN",           static_cast<UInt32>(VertexStream::Skin) },
        {         "GP_VERTEX_STREAM_COUNT",                    rendercore::kVertexStreamCount },
        {      "GP_VERTEX_POSITION_STRIDE",     getVertexStreamStride(VertexStream::Position) },
        { "GP_VERTEX_TANGENT_FRAME_STRIDE", getVertexStreamStride(VertexStream::TangentFrame) },
        {            "GP_VERTEX_UV_STRIDE",          getVertexStreamStride(VertexStream::UV0) },
        {         "GP_VERTEX_COLOR_STRIDE",        getVertexStreamStride(VertexStream::Color) },
        {          "GP_VERTEX_SKIN_STRIDE",         getVertexStreamStride(VertexStream::Skin) },
        {         "GP_INDEX_FORMAT_UINT16",          static_cast<UInt32>(IndexFormat::UInt16) },
        {         "GP_INDEX_FORMAT_UINT32",          static_cast<UInt32>(IndexFormat::UInt32) },
        {        "GP_MAX_MESHLET_VERTICES",                   rendercore::kMaxMeshletVertices },
        {       "GP_MAX_MESHLET_TRIANGLES",                  rendercore::kMaxMeshletTriangles },
        {     "GP_MESHLET_TRIANGLE_STRIDE",                rendercore::kMeshletTriangleStride },
    };
}

/// @brief Builds the compute probe: constant checks, then one `StructuredBuffer` per mirrored struct, all read.
std::string buildProbeSource()
{
    std::string source = "#include \"/Engine/RenderCore/RenderCoreLayouts.hlsli\"\n";
    for (const ExpectedConstant& constant: getExpectedConstants())
    {
        const std::string value = std::to_string(constant.value);
        source += "#if " + std::string(constant.macro) + " != " + value + "\n#error \"" + constant.macro +
                  " != C++ value " + value + "\"\n#endif\n";
    }
    source += "StructuredBuffer<Meshlet> gMeshlets;\n"
              "StructuredBuffer<MeshletBounds> gMeshletBounds;\n"
              "StructuredBuffer<MeshBounds> gMeshBounds;\n"
              "StructuredBuffer<MeshLod> gMeshLods;\n"
              "StructuredBuffer<MeshSection> gMeshSections;\n"
              "StructuredBuffer<MeshStreamTable> gMeshStreamTables;\n"
              "StructuredBuffer<PackedTransform3x4> gTransforms;\n"
              "RWByteAddressBuffer gSink;\n"
              "[numthreads(1, 1, 1)]\n"
              "void mainCS()\n"
              "{\n"
              "    uint sum = gMeshlets[0].vertexCount + asuint(gMeshletBounds[0].radius);\n"
              "    sum += asuint(gMeshBounds[0].sphereRadius) + gMeshLods[0].sectionRange;\n"
              "    sum += gMeshSections[0].materialSlot + gMeshStreamTables[0].vertexOffsets[5];\n"
              "    sum += asuint(gTransforms[0].rows[2].w);\n"
              "    gSink.Store(0, sum);\n"
              "}\n";
    return source;
}

/// @brief Finds `source/runtime/rendercore/shaders` by walking up from the working directory (`binaries/bin`).
/// @param[out] outDirectory Receives the directory with forward slashes.
/// @return True if found within 5 parent directories.
bool findRenderCoreShaderDirectory(std::string& outDirectory)
{
    std::filesystem::path probe = std::filesystem::current_path();
    for (UInt32 depth = 0u; depth <= 5u; ++depth)
    {
        const std::filesystem::path candidate = probe / "source" / "runtime" / "rendercore" / "shaders";
        if (std::filesystem::is_regular_file(candidate / "RenderCoreLayouts.hlsli"))
        {
            outDirectory = candidate.generic_string();
            return true;
        }
        if (!probe.has_parent_path() || probe.parent_path() == probe)
        {
            break;
        }
        probe = probe.parent_path();
    }
    return false;
}

/// @brief Compiles the probe exactly as `VulkanShaderFormat` compiles engine shaders (DX layout, Vulkan 1.1).
/// @param[out] outOutput Receives the raw SPIR-V and diagnostics.
/// @return True on a successful compile.
bool compileProbe(dxc::DxcCompileOutput& outOutput)
{
    std::string shaderDirectory{};
    if (!findRenderCoreShaderDirectory(shaderDirectory))
    {
        ADD_FAILURE() << "source/runtime/rendercore/shaders not found above " << std::filesystem::current_path();
        return false;
    }

    FileSystemIncludeResolver resolver{};
    if (!resolver.mountDirectory("/Engine/RenderCore", gp::StringView(shaderDirectory.c_str())))
    {
        ADD_FAILURE() << "failed to mount " << shaderDirectory;
        return false;
    }

    const std::string source = buildProbeSource();
    ShaderCompileRequest request{};
    request.virtualPath = gp::String("/Engine/Tests/RenderCoreReflection.hlsl");
    request.sourceOverride = gp::String(source.c_str());
    request.entryPoint = gp::String("mainCS");
    request.debugName = gp::String("RenderCoreReflection");
    request.frequency = rhi::shader::ShaderFrequency::Compute;
    request.targetFormat = ShaderTargetFormat::VulkanSM6;

    dxc::DxcCompileOptions options{};
    options.targetIR = dxc::DxcTargetIR::Spirv;
    options.vulkan.targetEnv = gp::String("vulkan1.1");
    options.vulkan.useDxLayout = true;
    options.vulkan.autoShiftBindings = true;
    return dxc::DxcCompiler::compile(request, options, &resolver, outOutput) && outOutput.isValid();
}

/// @brief Returns the probe binding named `name`, or null.
const SpvReflectDescriptorBinding* findBinding(const SpvReflectShaderModule& module, const char* name)
{
    for (UInt32 i = 0u; i < module.descriptor_binding_count; ++i)
    {
        const SpvReflectDescriptorBinding& binding = module.descriptor_bindings[i];
        if (binding.name != nullptr && std::string(binding.name) == name)
        {
            return &binding;
        }
    }
    return nullptr;
}

/// @brief Returns the member named `name` of a reflected struct, or null.
const SpvReflectBlockVariable* findMember(const SpvReflectBlockVariable& block, const char* name)
{
    for (UInt32 i = 0u; i < block.member_count; ++i)
    {
        if (block.members[i].name != nullptr && std::string(block.members[i].name) == name)
        {
            return &block.members[i];
        }
    }
    return nullptr;
}

}   // namespace

TEST(RenderCoreReflectionTest, MirrorConstantsMatchCpp)
{
    // Every constant check is an `#error` in the probe: a successful compile is the assertion.
    dxc::DxcCompileOutput output{};
    EXPECT_TRUE(compileProbe(output)) << output.diagnostics.formatAll().cString();
}

TEST(RenderCoreReflectionTest, StructStridesAndMemberOffsetsMatchCpp)
{
    dxc::DxcCompileOutput output{};
    ASSERT_TRUE(compileProbe(output)) << output.diagnostics.formatAll().cString();

    SpvReflectShaderModule module{};
    ASSERT_EQ(
        spvReflectCreateShaderModule(output.bytecode.size(), output.bytecode.data(), &module),
        SPV_REFLECT_RESULT_SUCCESS
    );

    for (const ExpectedLayout& layout: getExpectedLayouts())
    {
        SCOPED_TRACE(layout.bufferName);
        const SpvReflectDescriptorBinding* const binding = findBinding(module, layout.bufferName);
        ASSERT_NE(binding, nullptr);

        // A `StructuredBuffer<T>` is a block holding one runtime array of `T`.
        ASSERT_EQ(binding->block.member_count, 1u);
        const SpvReflectBlockVariable& elements = binding->block.members[0];
        // `ArrayStride` decorates the runtime array type; spirv-reflect leaves the block variable's copy at 0.
        ASSERT_NE(elements.type_description, nullptr);
        EXPECT_EQ(elements.type_description->traits.array.stride, layout.stride);
        EXPECT_EQ(elements.member_count, static_cast<UInt32>(layout.members.size()));

        for (const ExpectedMember& expected: layout.members)
        {
            SCOPED_TRACE(expected.name);
            const SpvReflectBlockVariable* const member = findMember(elements, expected.name);
            ASSERT_NE(member, nullptr);
            EXPECT_EQ(member->offset, expected.offset);
            EXPECT_EQ(member->size, expected.size);
        }
    }

    spvReflectDestroyShaderModule(&module);
}

}   // namespace gp::shaderc::vulkan::tests
