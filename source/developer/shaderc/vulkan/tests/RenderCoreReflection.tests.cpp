// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// ADR-0066 rule R6: every `rendercore` GPU layout has one C++ definition and one HLSL mirror
// (`RenderCoreLayouts.hlsli`). This suite compiles the real mirror with the engine's Vulkan DXC options, reflects the
// raw SPIR-V, and checks every struct's stride and every member's offset and size against `sizeof` / `offsetof`.
// Constants that have no reflection (strides, enum values, limits) are checked by `#error` in the probe itself.

#include "commands/CommandTypes.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "containers/strings/String.hpp"
#include "culling/CullingTypes.hpp"
#include "DxcCompiler.hpp"
#include "FileSystemIncludeResolver.hpp"
#include "geometry/ClusterDag.hpp"
#include "geometry/ClusterPageFeedback.hpp"
#include "geometry/ClusterPageResidency.hpp"
#include "geometry/MeshLayout.hpp"
#include "geometry/Meshlet.hpp"
#include "geometry/VertexStreams.hpp"
#include "geometry/VisibleCluster.hpp"
#include "platforms/base/system/FileSystem.hpp"
#include "platforms/base/system/Paths.hpp"
#include "scene/PackedTransform.hpp"
#include "scene/PackedView.hpp"
#include "ShaderCompileDesc.hpp"
#include "SpirvThirdParty.hpp"   // IWYU pragma: keep
#include <cstddef>
#include <gtest/gtest.h>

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
    gp::Vector<ExpectedMember> members;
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
gp::Vector<ExpectedLayout> getExpectedLayouts()
{
    using rendercore::ClusterDagInstanceRecord;
    using rendercore::ClusterDagQueueItem;
    using rendercore::ClusterGroup;
    using rendercore::ClusterHierarchyNode;
    using rendercore::ClusterPositionQuantization;
    using rendercore::MeshBounds;
    using rendercore::Meshlet;
    using rendercore::MeshletBounds;
    using rendercore::MeshLod;
    using rendercore::MeshSection;
    using rendercore::MeshStreamTable;
    using rendercore::PackedView;
    using rendercore::PageFeedbackEntry;
    using rendercore::PageFeedbackHeader;
    using rendercore::PageResidencyEntry;
    using rendercore::QuantizedClusterPosition;
    using rendercore::VisibleCluster;
    using rhi::command::DrawIndexedIndirectParameters;
    using rhi::command::DrawIndirectParameters;

    return {
        ExpectedLayout{
                       "gMeshlets",sizeof(Meshlet),
                       { GP_MEMBER(Meshlet, vertexOffset),
                       GP_MEMBER(Meshlet, triangleOffset),
                       // `vertexCount` (bits 0..7), `triangleCount` (bits 8..15), and `flags` (bits 16..31) in one `uint`.
                       ExpectedMember{ "countsAndFlags",
                       static_cast<UInt32>(offsetof(Meshlet, vertexCount)),
                       static_cast<UInt32>(
                       sizeof(Meshlet::vertexCount) + sizeof(Meshlet::triangleCount) + sizeof(Meshlet::flags)
                       ) },
                       GP_MEMBER(Meshlet, materialSlot) }                                                                                                       },
        ExpectedLayout{       "gMeshletBounds",
                       sizeof(MeshletBounds),
                       { GP_MEMBER(MeshletBounds, center),
                       GP_MEMBER(MeshletBounds, radius),
                       GP_MEMBER(MeshletBounds, coneAxis),
                       GP_MEMBER(MeshletBounds, coneCutoff) }                                                                                                   },
        ExpectedLayout{          "gMeshBounds",
                       sizeof(MeshBounds),
                       { GP_MEMBER(MeshBounds, center),
                       GP_MEMBER(MeshBounds, sphereRadius),
                       GP_MEMBER(MeshBounds, extent),
                       GP_MEMBER(MeshBounds, reserved) }                                                                                                        },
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
                       GP_MEMBER(MeshLod, geometricError) }                                                                                                     },
        ExpectedLayout{        "gMeshSections",
                       sizeof(MeshSection),
                       { GP_MEMBER(MeshSection, uv0ScaleBias),
                       GP_MEMBER(MeshSection, uv1ScaleBias),
                       GP_MEMBER(MeshSection, firstIndex),
                       GP_MEMBER(MeshSection, indexCount),
                       GP_MEMBER(MeshSection, firstMeshlet),
                       GP_MEMBER(MeshSection, meshletCount),
                       GP_MEMBER(MeshSection, materialSlot),
                       GP_MEMBER(MeshSection, reserved) }                                                                                                       },
        ExpectedLayout{
                       "gMeshStreamTables",                sizeof(MeshStreamTable),
                       { GP_MEMBER(MeshStreamTable, vertexOffsets),
                       GP_MEMBER(MeshStreamTable, indexOffset),
                       GP_MEMBER(MeshStreamTable, meshletOffset),
                       GP_MEMBER(MeshStreamTable, meshletVertexOffset),
                       GP_MEMBER(MeshStreamTable, meshletTriangleOffset),
                       // The `IndexFormat` byte plus 3 reserved bytes as one `uint`, then the last 4 reserved bytes.
                       ExpectedMember{ "indexFormat", static_cast<UInt32>(offsetof(MeshStreamTable, indexFormat)), 4u },
                       ExpectedMember{ "reserved", static_cast<UInt32>(offsetof(MeshStreamTable, indexFormat)) + 4u, 4u } }                                     },
        ExpectedLayout{
                       "gTransforms", sizeof(rendercore::PackedTransform3x4),                                { GP_MEMBER(rendercore::PackedTransform3x4, rows) } },
        ExpectedLayout{
                       "gClusterGroups",                   sizeof(ClusterGroup),
                       { GP_MEMBER(ClusterGroup, boundsCenter),
                       GP_MEMBER(ClusterGroup, boundsRadius),
                       GP_MEMBER(ClusterGroup, parentBoundsCenter),
                       GP_MEMBER(ClusterGroup, parentBoundsRadius),
                       GP_MEMBER(ClusterGroup, clusterError),
                       GP_MEMBER(ClusterGroup, parentError),
                       GP_MEMBER(ClusterGroup, firstCluster),
                       ExpectedMember{
                       "countAndLevel",
                       static_cast<UInt32>(offsetof(ClusterGroup, clusterCount)),
                       static_cast<UInt32>(sizeof(ClusterGroup::clusterCount) + sizeof(ClusterGroup::lodLevel)) } }                                             },
        ExpectedLayout{
                       "gClusterNodes",           sizeof(ClusterHierarchyNode),
                       { GP_MEMBER(ClusterHierarchyNode, boundsCenter),
                       GP_MEMBER(ClusterHierarchyNode, boundsRadius),
                       GP_MEMBER(ClusterHierarchyNode, maxParentError),
                       GP_MEMBER(ClusterHierarchyNode, minClusterError),
                       GP_MEMBER(ClusterHierarchyNode, childOffset),
                       ExpectedMember{
                       "countAndFlags",
                       static_cast<UInt32>(offsetof(ClusterHierarchyNode, childCount)),
                       static_cast<UInt32>(sizeof(ClusterHierarchyNode::childCount) + sizeof(ClusterHierarchyNode::flags)) } }                                  },
        ExpectedLayout{
                       "gClusterQuant",    sizeof(ClusterPositionQuantization),
                       { GP_MEMBER(ClusterPositionQuantization, origin), GP_MEMBER(ClusterPositionQuantization, stepSize) }                                     },
        ExpectedLayout{
                       "gClusterPos",       sizeof(QuantizedClusterPosition),                                    { GP_MEMBER(QuantizedClusterPosition, packed) } },
        ExpectedLayout{     "gVisibleClusters",
                       sizeof(VisibleCluster),
                       { GP_MEMBER(VisibleCluster, instanceIndex),
                       GP_MEMBER(VisibleCluster, meshletIndex),
                       GP_MEMBER(VisibleCluster, materialIndex),
                       GP_MEMBER(VisibleCluster, flags) }                                                                                                       },
        ExpectedLayout{        "gDagInstances",
                       sizeof(ClusterDagInstanceRecord),
                       { GP_MEMBER(ClusterDagInstanceRecord, instanceIndex),
                       GP_MEMBER(ClusterDagInstanceRecord, rootNodeIndex),
                       GP_MEMBER(ClusterDagInstanceRecord, materialIndex),
                       GP_MEMBER(ClusterDagInstanceRecord, reserved) }                                                                                          },
        ExpectedLayout{            "gDagQueue",
                       sizeof(ClusterDagQueueItem),
                       { GP_MEMBER(ClusterDagQueueItem, dagInstanceIndex),
                       GP_MEMBER(ClusterDagQueueItem, nodeIndex),
                       GP_MEMBER(ClusterDagQueueItem, viewIndex) }                                                                                              },
        ExpectedLayout{         "gPackedViews",
                       sizeof(PackedView),
                       { GP_MEMBER(PackedView, viewProj),
                       GP_MEMBER(PackedView, hzbViewProj),
                       GP_MEMBER(PackedView, frustumPlanes),
                       GP_MEMBER(PackedView, cameraPosition),
                       GP_MEMBER(PackedView, viewportSize),
                       GP_MEMBER(PackedView, lodParams),
                       GP_MEMBER(PackedView, cullFlags),
                       GP_MEMBER(PackedView, viewFlags),
                       GP_MEMBER(PackedView, hzbIndex),
                       GP_MEMBER(PackedView, hzbMaxMip) }                                                                                                       },
        ExpectedLayout{ "gPageFeedbackHeaders",
                       sizeof(PageFeedbackHeader),
                       { GP_MEMBER(PageFeedbackHeader, requestCount),
                       GP_MEMBER(PageFeedbackHeader, capacity),
                       GP_MEMBER(PageFeedbackHeader, droppedCount),
                       GP_MEMBER(PageFeedbackHeader, dedupMaskWordCount) }                                                                                      },
        ExpectedLayout{ "gPageFeedbackEntries",
                       sizeof(PageFeedbackEntry),
                       { GP_MEMBER(PageFeedbackEntry, virtualPageId), GP_MEMBER(PageFeedbackEntry, priority) }                                                  },
        ExpectedLayout{       "gPageResidency",
                       sizeof(PageResidencyEntry),
                       { GP_MEMBER(PageResidencyEntry, physicalSlot),
                       GP_MEMBER(PageResidencyEntry, byteOffset),
                       GP_MEMBER(PageResidencyEntry, byteSize),
                       GP_MEMBER(PageResidencyEntry, flags) }                                                                                                   },
        ExpectedLayout{            "gDrawArgs",
                       sizeof(DrawIndirectParameters),
                       { GP_MEMBER(DrawIndirectParameters, vertexCountPerInstance),
                       GP_MEMBER(DrawIndirectParameters, instanceCount),
                       GP_MEMBER(DrawIndirectParameters, startVertexLocation),
                       GP_MEMBER(DrawIndirectParameters, startInstanceLocation) }                                                                               },
        ExpectedLayout{     "gDrawIndexedArgs",
                       sizeof(DrawIndexedIndirectParameters),
                       { GP_MEMBER(DrawIndexedIndirectParameters, indexCountPerInstance),
                       GP_MEMBER(DrawIndexedIndirectParameters, instanceCount),
                       GP_MEMBER(DrawIndexedIndirectParameters, startIndexLocation),
                       GP_MEMBER(DrawIndexedIndirectParameters, baseVertexLocation),
                       GP_MEMBER(DrawIndexedIndirectParameters, startInstanceLocation) }                                                                        },
    };
}

#undef GP_MEMBER

/// @brief Every constant of the mirror with no reflection of its own.
gp::Vector<ExpectedConstant> getExpectedConstants()
{
    using rendercore::getVertexStreamStride;
    using rendercore::IndexFormat;
    using rendercore::VertexStream;

    return {
        { "GP_VERTEX_STREAM_POSITION", static_cast<UInt32>(VertexStream::Position) },
        { "GP_VERTEX_STREAM_TANGENT_FRAME", static_cast<UInt32>(VertexStream::TangentFrame) },
        { "GP_VERTEX_STREAM_UV0", static_cast<UInt32>(VertexStream::UV0) },
        { "GP_VERTEX_STREAM_UV1", static_cast<UInt32>(VertexStream::UV1) },
        { "GP_VERTEX_STREAM_COLOR", static_cast<UInt32>(VertexStream::Color) },
        { "GP_VERTEX_STREAM_SKIN", static_cast<UInt32>(VertexStream::Skin) },
        { "GP_VERTEX_STREAM_COUNT", rendercore::kVertexStreamCount },
        { "GP_VERTEX_POSITION_STRIDE", getVertexStreamStride(VertexStream::Position) },
        { "GP_VERTEX_TANGENT_FRAME_STRIDE", getVertexStreamStride(VertexStream::TangentFrame) },
        { "GP_VERTEX_UV_STRIDE", getVertexStreamStride(VertexStream::UV0) },
        { "GP_VERTEX_COLOR_STRIDE", getVertexStreamStride(VertexStream::Color) },
        { "GP_VERTEX_SKIN_STRIDE", getVertexStreamStride(VertexStream::Skin) },
        { "GP_INDEX_FORMAT_UINT16", static_cast<UInt32>(IndexFormat::UInt16) },
        { "GP_INDEX_FORMAT_UINT32", static_cast<UInt32>(IndexFormat::UInt32) },
        { "GP_MAX_MESHLET_VERTICES", rendercore::kMaxMeshletVertices },
        { "GP_MAX_MESHLET_TRIANGLES", rendercore::kMaxMeshletTriangles },
        { "GP_MESHLET_TRIANGLE_STRIDE", rendercore::kMeshletTriangleStride },
        { "GP_MESHLET_FLAG_NONE", static_cast<UInt32>(rendercore::MeshletFlags::None) },
        { "GP_MESHLET_FLAG_ALPHA_MASKED", static_cast<UInt32>(rendercore::MeshletFlags::AlphaMasked) },
        { "GP_MESHLET_FLAG_DOUBLE_SIDED", static_cast<UInt32>(rendercore::MeshletFlags::DoubleSided) },
        { "GP_MESHLET_FLAG_LEAF_CLUSTER", static_cast<UInt32>(rendercore::MeshletFlags::LeafCluster) },
        { "GP_MESHLET_FLAG_HAS_BOUNDARY", static_cast<UInt32>(rendercore::MeshletFlags::HasBoundary) },
        { "GP_MAX_CLUSTERS_PER_GROUP", rendercore::kMaxClustersPerGroup },
        { "GP_CLUSTER_HIERARCHY_BRANCH_FACTOR", rendercore::kClusterHierarchyBranchingFactor },
        { "GP_CLUSTER_NODE_FLAG_NONE", static_cast<UInt32>(rendercore::ClusterHierarchyNodeFlags::None) },
        { "GP_CLUSTER_NODE_FLAG_LEAF", static_cast<UInt32>(rendercore::ClusterHierarchyNodeFlags::Leaf) },
        { "GP_CLUSTER_POS_BITS_X", rendercore::kClusterPosBitsX },
        { "GP_CLUSTER_POS_BITS_Y", rendercore::kClusterPosBitsY },
        { "GP_CLUSTER_POS_BITS_Z", rendercore::kClusterPosBitsZ },
        { "GP_CLUSTER_POS_SHIFT_Y", rendercore::kClusterPosShiftY },
        { "GP_CLUSTER_POS_SHIFT_Z", rendercore::kClusterPosShiftZ },
        { "GP_CLUSTER_POS_MAX_X", rendercore::kClusterPosMaxX },
        { "GP_CLUSTER_POS_MAX_Y", rendercore::kClusterPosMaxY },
        { "GP_CLUSTER_POS_MAX_Z", rendercore::kClusterPosMaxZ },
        { "GP_VISIBLE_CLUSTER_FLAG_SW_RASTER", rendercore::kVisibleClusterFlagSwRaster },
        { "GP_VISIBLE_CLUSTER_FLAG_PAGED", rendercore::kVisibleClusterFlagPaged },
        { "GP_VISIBLE_CLUSTER_LOD_SHIFT", rendercore::kVisibleClusterLodShift },
        { "GP_VISIBLE_CLUSTER_LOD_MASK", rendercore::kVisibleClusterLodMask },
        { "GP_VISIBLE_CLUSTER_VIEW_SHIFT", rendercore::kVisibleClusterViewShift },
        { "GP_VISIBLE_CLUSTER_VIEW_MASK", rendercore::kVisibleClusterViewMask },
        { "GP_PACKED_VIEW_NO_HZB", rendercore::kPackedViewNoHzb },
        { "GP_PACKED_VIEW_FLAG_SW_RASTER", rendercore::kPackedViewFlagSwRaster },
        { "GP_PAGE_RESIDENCY_INVALID_SLOT", rendercore::kInvalidPhysicalPageSlot },
        { "GP_PAGE_RESIDENCY_FLAG_NONE", static_cast<UInt32>(rendercore::PageResidencyFlags::None) },
        { "GP_PAGE_RESIDENCY_FLAG_RESIDENT", static_cast<UInt32>(rendercore::PageResidencyFlags::Resident) },
        { "GP_PAGE_RESIDENCY_FLAG_PINNED", static_cast<UInt32>(rendercore::PageResidencyFlags::Pinned) },
        { "GP_PAGE_RESIDENCY_FLAG_PENDING_UPLOAD", static_cast<UInt32>(rendercore::PageResidencyFlags::PendingUpload) },
        { "GP_PAGE_FEEDBACK_HEADER_BYTES", static_cast<UInt32>(sizeof(rendercore::PageFeedbackHeader)) },
        { "GP_PAGE_FEEDBACK_ENTRY_BYTES", static_cast<UInt32>(sizeof(rendercore::PageFeedbackEntry)) },
        { "GP_PAGE_FEEDBACK_REQUEST_COUNT_OFFSET",
         static_cast<UInt32>(offsetof(rendercore::PageFeedbackHeader, requestCount)) },
        { "GP_PAGE_FEEDBACK_CAPACITY_OFFSET", static_cast<UInt32>(offsetof(rendercore::PageFeedbackHeader, capacity)) },
        { "GP_PAGE_FEEDBACK_DROPPED_COUNT_OFFSET",
         static_cast<UInt32>(offsetof(rendercore::PageFeedbackHeader, droppedCount)) },
        { "GP_PAGE_FEEDBACK_MASK_WORD_COUNT_OFFSET",
         static_cast<UInt32>(offsetof(rendercore::PageFeedbackHeader, dedupMaskWordCount)) },
    };
}

/// @brief Builds the compute probe: constant checks, then one `StructuredBuffer` per mirrored struct, all read.
gp::String buildProbeSource()
{
    // Every shared header is included so the probe also proves they compile together without redefinitions.
    gp::String source = "#include \"/Engine/RenderCore/RenderCoreLayouts.hlsli\"\n"
                        "#include \"/Engine/RenderCore/culling/CullingCommon.hlsli\"\n"
                        "#include \"/Engine/RenderCore/culling/CullingTypes.hlsli\"\n"
                        "#include \"/Engine/RenderCore/culling/DrawIndirectArgs.hlsli\"\n"
                        "#include \"/Engine/RenderCore/geometry/ClusterCommon.hlsli\"\n"
                        "#include \"/Engine/RenderCore/geometry/ClusterPageFeedback.hlsli\"\n"
                        "#include \"/Engine/RenderCore/lighting/BRDF.hlsli\"\n"
                        "#include \"/Engine/RenderCore/lighting/ShadowSampling.hlsli\"\n"
                        "#include \"/Engine/RenderCore/lighting/SkyLighting.hlsli\"\n"
                        "#include \"/Engine/RenderCore/scene/PackedView.hlsli\"\n";
    for (const ExpectedConstant& constant: getExpectedConstants())
    {
        const gp::String value = gp::String::fromInt(constant.value);
        source += "#if " + gp::String(constant.macro) + " != " + value + "\n#error \"" + constant.macro +
                  " != C++ value " + value + "\"\n#endif\n";
    }
    source += "StructuredBuffer<Meshlet> gMeshlets;\n"
              "StructuredBuffer<MeshletBounds> gMeshletBounds;\n"
              "StructuredBuffer<MeshBounds> gMeshBounds;\n"
              "StructuredBuffer<MeshLod> gMeshLods;\n"
              "StructuredBuffer<MeshSection> gMeshSections;\n"
              "StructuredBuffer<MeshStreamTable> gMeshStreamTables;\n"
              "StructuredBuffer<PackedTransform3x4> gTransforms;\n"
              "StructuredBuffer<ClusterGroup> gClusterGroups;\n"
              "StructuredBuffer<ClusterHierarchyNode> gClusterNodes;\n"
              "StructuredBuffer<ClusterPositionQuantization> gClusterQuant;\n"
              "StructuredBuffer<QuantizedClusterPosition> gClusterPos;\n"
              "StructuredBuffer<VisibleCluster> gVisibleClusters;\n"
              "StructuredBuffer<ClusterDagInstanceRecord> gDagInstances;\n"
              "StructuredBuffer<ClusterDagQueueItem> gDagQueue;\n"
              "StructuredBuffer<PackedView> gPackedViews;\n"
              "StructuredBuffer<PageFeedbackHeader> gPageFeedbackHeaders;\n"
              "StructuredBuffer<PageFeedbackEntry> gPageFeedbackEntries;\n"
              "StructuredBuffer<PageResidencyEntry> gPageResidency;\n"
              "StructuredBuffer<DrawIndirectArgs> gDrawArgs;\n"
              "StructuredBuffer<DrawIndexedIndirectArgs> gDrawIndexedArgs;\n"
              "RWByteAddressBuffer gSink;\n"
              "[numthreads(1, 1, 1)]\n"
              "void mainCS()\n"
              "{\n"
              "    uint sum = getMeshletVertexCount(gMeshlets[0]) + gMeshlets[0].materialSlot + asuint(gMeshletBounds[0].radius);\n"
              "    sum += asuint(gMeshBounds[0].sphereRadius) + gMeshLods[0].sectionRange;\n"
              "    sum += gMeshSections[0].materialSlot + gMeshStreamTables[0].vertexOffsets[5];\n"
              "    sum += asuint(gTransforms[0].rows[2].w);\n"
              "    sum += getClusterGroupCount(gClusterGroups[0]) + getClusterGroupLodLevel(gClusterGroups[0]);\n"
              "    sum += getClusterNodeChildCount(gClusterNodes[0]) + getClusterNodeFlags(gClusterNodes[0]);\n"
              "    sum += asuint(computeProjectedClusterError(gClusterGroups[0].clusterError, 10.0f, 500.0f));\n"
              "    sum += asuint(decodeQuantizedClusterPosition(gClusterPos[0].packed, gClusterQuant[0]).x);\n"
              "    sum += gVisibleClusters[0].flags + gDagInstances[0].reserved + gDagQueue[0].viewIndex;\n"
              "    sum += gPackedViews[0].hzbMaxMip + asuint(gPackedViews[0].frustumPlanes[5].w);\n"
              "    sum += gPageFeedbackHeaders[0].dedupMaskWordCount + gPageFeedbackEntries[0].priority;\n"
              "    sum += gPageResidency[0].flags + gDrawArgs[0].startInstanceLocation;\n"
              "    sum += gDrawIndexedArgs[0].startInstanceLocation;\n"
              "    gSink.Store(0, sum);\n"
              "}\n";
    return source;
}

/// @brief Finds `source/runtime/rendercore/shaders` by walking up from the working directory (`binaries/bin`).
/// @param[out] outDirectory Receives the directory with forward slashes.
/// @return True if found within 5 parent directories.
bool findRenderCoreShaderDirectory(gp::String& outDirectory)
{
    gp::String probe(gp::platform::Paths::executableDir());
    while (probe.size() > 1u && (probe[probe.size() - 1u] == '/' || probe[probe.size() - 1u] == '\\'))
    {
        probe.popBack();
    }
    for (UInt32 depth = 0u; depth <= 5u; ++depth)
    {
        gp::String candidate = probe;
        candidate.append("/source/runtime/rendercore/shaders");
        gp::String layoutFile = candidate;
        layoutFile.append("/RenderCoreLayouts.hlsli");
        if (gp::platform::FileSystem::isFile(layoutFile))
        {
            outDirectory = std::move(candidate);
            return true;
        }
        const gp::USize lastSlash = probe.findLastOf("/\\");
        if (lastSlash == gp::String::npos || lastSlash == 0u)
        {
            break;
        }
        probe.resize(lastSlash);
    }
    return false;
}

/// @brief Compiles `source` with `VulkanShaderFormat`'s Vulkan 1.2+ / SPIR-V 1.5 DXC options.
/// @param[in] source HLSL source string.
/// @param[out] outOutput Receives the raw SPIR-V and diagnostics.
/// @return True on a successful compile.
bool compileSource(const gp::String& source, dxc::DxcCompileOutput& outOutput)
{
    gp::String shaderDirectory{};
    if (!findRenderCoreShaderDirectory(shaderDirectory))
    {
        ADD_FAILURE() << "source/runtime/rendercore/shaders not found above "
                      << gp::String(gp::platform::Paths::executableDir()).cString();
        return false;
    }

    FileSystemIncludeResolver resolver{};
    if (!resolver.mountDirectory("/Engine/RenderCore", gp::StringView(shaderDirectory.cString())))
    {
        ADD_FAILURE() << "failed to mount " << shaderDirectory;
        return false;
    }

    ShaderCompileRequest request{};
    request.virtualPath = gp::String("/Engine/Tests/RenderCoreReflection.hlsl");
    request.sourceOverride = gp::String(source.cString());
    request.entryPoint = gp::String("mainCS");
    request.debugName = gp::String("RenderCoreReflection");
    request.frequency = rhi::shader::ShaderFrequency::Compute;
    request.targetFormat = ShaderTargetFormat::VulkanSM6;

    dxc::DxcCompileOptions options{};
    options.targetIR = dxc::DxcTargetIR::Spirv;
    options.vulkan.targetEnv = gp::String("vulkan1.2");
    options.vulkan.useDxLayout = true;
    options.vulkan.autoShiftBindings = true;
    return dxc::DxcCompiler::compile(request, options, &resolver, outOutput) && outOutput.isValid();
}

/// @brief Compiles the layout probe with `VulkanShaderFormat`'s Vulkan 1.2+ DXC options.
/// @param[out] outOutput Receives the raw SPIR-V and diagnostics.
/// @return True on a successful compile.
bool compileProbe(dxc::DxcCompileOutput& outOutput)
{
    return compileSource(buildProbeSource(), outOutput);
}

/// @brief Returns the probe binding named `name`, or null.
const SpvReflectDescriptorBinding* findBinding(const SpvReflectShaderModule& module, const char* name)
{
    for (UInt32 i = 0u; i < module.descriptor_binding_count; ++i)
    {
        const SpvReflectDescriptorBinding& binding = module.descriptor_bindings[i];
        if (binding.name != nullptr && gp::String(binding.name) == name)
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
        if (block.members[i].name != nullptr && gp::String(block.members[i].name) == name)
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

TEST(RenderCoreReflectionTest, BdaHelpersCompileToSpirv14PlusWithPhysicalStorageBuffer)
{
    const gp::String source =
        "#include \"/Engine/RenderCore/RenderCoreLayouts.hlsli\"\n"
        "cbuffer BdaParams\n"
        "{\n"
        "    uint64_t gPositionAddr;\n"
        "    uint64_t gTangentAddr;\n"
        "    uint64_t gUvAddr;\n"
        "    uint64_t gMeshletAddr;\n"
        "    uint64_t gTransformAddr;\n"
        "    uint64_t gOutAddr;\n"
        "};\n"
        "[numthreads(1, 1, 1)]\n"
        "void mainCS()\n"
        "{\n"
        "    if (!bdaIsValid(gPositionAddr) || !bdaIsValid(gOutAddr))\n"
        "    {\n"
        "        return;\n"
        "    }\n"
        "    const float3 pos = loadVertexPositionBda(gPositionAddr, 0u);\n"
        "    const TangentFrame frame = loadVertexTangentFrameBda(gTangentAddr, 0u);\n"
        "    const float2 uv = loadVertexUVBda(gUvAddr, 0u, float4(1.0f, 1.0f, 0.0f, 0.0f));\n"
        "    const Meshlet m = loadMeshletBda(gMeshletAddr, 0u);\n"
        "    const PackedTransform3x4 xf = loadPackedTransformBda(gTransformAddr, 0u);\n"
        "    const float3 worldPos = transformPoint(xf, pos + frame.normal + float3(uv, 0.0f));\n"
        "    bdaStoreUint64(gOutAddr, uint64_t(asuint(worldPos.x) + getMeshletVertexCount(m) + m.materialSlot));\n"
        "}\n";

    dxc::DxcCompileOutput output{};
    ASSERT_TRUE(compileSource(source, output)) << output.diagnostics.formatAll().cString();
    ASSERT_GE(output.bytecode.size(), sizeof(UInt32) * 5u);

    // SPIR-V header word 1 holds the SPIR-V version: 0x00MMmm00 (Vulkan 1.2 targets SPIR-V 1.5 >= 1.4).
    const UInt32* const words = reinterpret_cast<const UInt32*>(output.bytecode.data());
    EXPECT_EQ(words[0], 0x07230203u);
    EXPECT_GE(words[1], 0x00010400u);

    // Verify `OpCapability PhysicalStorageBuffer` (opcode 17, capability 5347) is present.
    constexpr UInt32 kOpCapability = 17u;
    constexpr UInt32 kSpvCapabilityPhysicalStorageBuffer = 5347u;
    bool hasPhysicalStorageBuffer = false;
    const USize wordCount = output.bytecode.size() / sizeof(UInt32);
    USize index = 5u;
    while (index < wordCount)
    {
        const UInt32 header = words[index];
        const UInt32 opcode = header & 0xFFFFu;
        const UInt32 count = header >> 16u;
        ASSERT_GT(count, 0u);
        if ((opcode == kOpCapability) && (count >= 2u) && (words[index + 1u] == kSpvCapabilityPhysicalStorageBuffer))
        {
            hasPhysicalStorageBuffer = true;
            break;
        }
        index += count;
    }
    EXPECT_TRUE(hasPhysicalStorageBuffer);
}

TEST(RenderCoreReflectionTest, VirtualGeometryShadersCompileToValidSpirv)
{
    gp::String renderCoreDir{};
    ASSERT_TRUE(findRenderCoreShaderDirectory(renderCoreDir));
    // renderCoreDir is `<repo>/source/runtime/rendercore/shaders`: strip the last four components.
    gp::String engineShaderDir = renderCoreDir;
    for (UInt32 i = 0u; i < 4u; ++i)
    {
        engineShaderDir.resize(engineShaderDir.findLastOf("/\\"));
    }
    engineShaderDir.append("/source/shaders");
    gp::String privateShaderDir = engineShaderDir;
    privateShaderDir.append("/private");
    ASSERT_TRUE(gp::platform::FileSystem::isFile(privateShaderDir + "/virtualgeometry/ClusterDagTraverse.hlsl"));

    FileSystemIncludeResolver resolver{};
    ASSERT_TRUE(resolver.mountDirectory("/Engine/RenderCore", gp::StringView(renderCoreDir.cString())));
    ASSERT_TRUE(resolver.mountDirectory("/Engine/Shaders", gp::StringView(engineShaderDir.cString())));

    const auto compileEngineShader = [&resolver, &privateShaderDir](
                                         const char* const filename,
                                         const char* const entryPoint,
                                         const rhi::shader::ShaderFrequency freq,
                                         const ShaderModel model,
                                         const char* const defineName
                                     ) -> bool
    {
        const gp::String fullPath = privateShaderDir + "/" + filename;
        gp::String vPath = gp::String("/Engine/Shaders/private/") + filename;
        ShaderCompileRequest req{};
        req.virtualPath = gp::String(vPath.cString());
        req.entryPoint = gp::String(entryPoint);
        req.debugName = gp::String(filename);
        req.frequency = freq;
        req.shaderModel = model;
        req.targetFormat = ShaderTargetFormat::VulkanSM6;
        if (defineName != nullptr)
        {
            req.macros.define(defineName, "1");
        }

        dxc::DxcCompileOptions opts{};
        opts.targetIR = dxc::DxcTargetIR::Spirv;
        opts.vulkan.targetEnv = gp::String("vulkan1.2");
        opts.vulkan.useDxLayout = true;
        opts.vulkan.autoShiftBindings = true;

        dxc::DxcCompileOutput out{};
        const bool ok = dxc::DxcCompiler::compile(req, opts, &resolver, out) && out.isValid();
        if (!ok)
        {
            ADD_FAILURE() << filename << ":" << entryPoint << " (" << fullPath.cString() << ") failed:\n"
                          << out.diagnostics.formatAll().cString();
        }
        return ok;
    };

    using rhi::shader::ShaderFrequency;
    EXPECT_TRUE(compileEngineShader(
        "virtualgeometry/ClusterDagTraverse.hlsl",
        "seedCS",
        ShaderFrequency::Compute,
        ShaderModel::SM_6_0,
        "GP_DAG_ENTRY_SEED"
    ));
    EXPECT_TRUE(compileEngineShader(
        "virtualgeometry/ClusterDagTraverse.hlsl",
        "traverseNodeCS",
        ShaderFrequency::Compute,
        ShaderModel::SM_6_0,
        nullptr
    ));
    EXPECT_TRUE(compileEngineShader(
        "virtualgeometry/ClusterDagTraverse.hlsl",
        "retestOccludedClustersCS",
        ShaderFrequency::Compute,
        ShaderModel::SM_6_0,
        "GP_DAG_ENTRY_RETEST_CLUSTERS"
    ));
    EXPECT_TRUE(compileEngineShader(
        "virtualgeometry/raster/MicropolyRaster.hlsl", "clearCS", ShaderFrequency::Compute, ShaderModel::SM_6_6, nullptr
    ));
    EXPECT_TRUE(compileEngineShader(
        "virtualgeometry/raster/MicropolyRaster.hlsl", "mainCS", ShaderFrequency::Compute, ShaderModel::SM_6_6, nullptr
    ));
    EXPECT_TRUE(compileEngineShader(
        "visbuffer/VisBufferRaster.hlsl", "mainVS", ShaderFrequency::Vertex, ShaderModel::SM_6_0, nullptr
    ));
    EXPECT_TRUE(compileEngineShader(
        "visbuffer/VisBufferRaster.hlsl", "mainPS", ShaderFrequency::Pixel, ShaderModel::SM_6_0, nullptr
    ));
    EXPECT_TRUE(compileEngineShader(
        "visbuffer/VisBufferRaster.hlsl",
        "mainPSUnified",
        ShaderFrequency::Pixel,
        ShaderModel::SM_6_6,
        "GP_VISBUFFER_UNIFIED_64"
    ));
    EXPECT_TRUE(compileEngineShader(
        "visbuffer/VisBufferShade.hlsl", "mainCS", ShaderFrequency::Compute, ShaderModel::SM_6_6, nullptr
    ));
    EXPECT_TRUE(compileEngineShader(
        "debug/BufferVisualization.hlsl", "mainPS", ShaderFrequency::Pixel, ShaderModel::SM_6_0, nullptr
    ));
    // Froxel light grid build and its consumers (raster shading reads the grid; the path tracer shares GpuLight).
    const char* const lightGridEntries[3] = { "countCS", "prefixSumCS", "scatterCS" };
    for (const char* const entry: lightGridEntries)
    {
        EXPECT_TRUE(compileEngineShader(
            "lighting/LightGridBuild.hlsl", entry, ShaderFrequency::Compute, ShaderModel::SM_6_0, nullptr
        ));
    }
    EXPECT_TRUE(compileEngineShader(
        "lighting/DeferredLighting.hlsl", "mainCS", ShaderFrequency::Compute, ShaderModel::SM_6_0, nullptr
    ));
    EXPECT_TRUE(compileEngineShader(
        "pathtracing/DeferredPathTrace.hlsl", "mainCS", ShaderFrequency::Compute, ShaderModel::SM_6_6, nullptr
    ));

    // Every other consumer of the shared culling, cluster and lighting headers (`/Engine/RenderCore/...`).
    EXPECT_TRUE(compileEngineShader(
        "culling/InstanceCull.hlsl", "mainCS", ShaderFrequency::Compute, ShaderModel::SM_6_0, nullptr
    ));
    EXPECT_TRUE(compileEngineShader(
        "virtualgeometry/ClusterCull.hlsl", "mainCS", ShaderFrequency::Compute, ShaderModel::SM_6_0, nullptr
    ));
    EXPECT_TRUE(compileEngineShader(
        "virtualgeometry/ClusterGeometry.hlsl", "mainVS", ShaderFrequency::Vertex, ShaderModel::SM_6_0, nullptr
    ));
    EXPECT_TRUE(compileEngineShader(
        "virtualgeometry/ClusterGeometry.hlsl", "mainMS", ShaderFrequency::Mesh, ShaderModel::SM_6_5, nullptr
    ));
    EXPECT_TRUE(compileEngineShader(
        "virtualgeometry/ClusterVelocity.hlsl", "mainVS", ShaderFrequency::Vertex, ShaderModel::SM_6_0, nullptr
    ));
    EXPECT_TRUE(compileEngineShader(
        "virtualgeometry/ClusterVelocity.hlsl", "mainMS", ShaderFrequency::Mesh, ShaderModel::SM_6_5, nullptr
    ));
    EXPECT_TRUE(compileEngineShader(
        "visbuffer/VisBufferTileClassify.hlsl", "mainCS", ShaderFrequency::Compute, ShaderModel::SM_6_6, nullptr
    ));
    EXPECT_TRUE(compileEngineShader(
        "atmosphere/AtmosphereSkyCapture.hlsl", "mainCS", ShaderFrequency::Compute, ShaderModel::SM_6_0, nullptr
    ));
    EXPECT_TRUE(compileEngineShader(
        "editor/SelectionOutline.hlsl", "mainPS", ShaderFrequency::Pixel, ShaderModel::SM_6_0, nullptr
    ));
    EXPECT_TRUE(compileEngineShader(
        "editor/SelectionOutline.hlsl", "resolvePS", ShaderFrequency::Pixel, ShaderModel::SM_6_0, nullptr
    ));
}

}   // namespace gp::shaderc::vulkan::tests
