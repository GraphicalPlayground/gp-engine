// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "ClusterDagGpuRunner.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "commands/CommandTypes.hpp"
#include "core/ResourceEnums.hpp"
#include "CubeSphereClusterDag.hpp"
#include "device/DynamicRHI.hpp"
#include "device/RHIGlobals.hpp"   // IWYU pragma: keep
#include "geometry/ClusterPage.hpp"
#include "maths/base/Arithmetic.hpp"
#include "memory/Memory.hpp"
#include "pipeline/GraphicsPipelineStateDesc.hpp"
#include "pipeline/SamplerStateDesc.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "scene/GpuScene.hpp"
#include "scene/PackedTransform.hpp"
#include "shaders/ShaderParameters.hpp"
#include "sync/Transition.hpp"   // IWYU pragma: keep
#include "TestShaderCompiler.hpp"
#include "views/ViewDesc.hpp"
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

/// @brief Creates a structured SRV over `count` elements of `buf`.
[[nodiscard]] rhi::view::ShaderResourceViewRef
    makeStructuredSrv(rhi::resource::Buffer* const buf, const gp::UInt32 stride, const gp::UInt32 count)
{
    return rhi::getDynamicRHI()->createShaderResourceView(
        rhi::command::getImmediateCommandList(),
        buf,
        rhi::view::ViewDesc::createBufferSRV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(stride)
            .setNumElements(count)
            .asViewDesc()
    );
}

/// @brief Creates a structured UAV over `count` elements of `buf`.
[[nodiscard]] rhi::view::UnorderedAccessViewRef
    makeStructuredUav(rhi::resource::Buffer* const buf, const gp::UInt32 stride, const gp::UInt32 count)
{
    return rhi::getDynamicRHI()->createUnorderedAccessView(
        rhi::command::getImmediateCommandList(),
        buf,
        rhi::view::ViewDesc::createBufferUAV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(stride)
            .setNumElements(count)
            .asViewDesc()
    );
}

/// @brief Creates a raw (byte address) UAV over the whole of `buf`.
[[nodiscard]] rhi::view::UnorderedAccessViewRef makeRawUav(rhi::resource::Buffer* const buf)
{
    return rhi::getDynamicRHI()->createUnorderedAccessView(
        rhi::command::getImmediateCommandList(),
        buf,
        rhi::view::ViewDesc::createBufferUAV().setType(rhi::view::BufferViewType::Raw).asViewDesc()
    );
}

}   // namespace

rendercore::PackedView makeClusterDagTestView(
    const gp::math::Vector3<gp::Float32>& eye, const gp::UInt32 cullFlags, const gp::Float32 pixelThreshold
)
{
    rendercore::PackedView view{};
    buildReverseZCamera(eye, gp::math::Vector3<gp::Float32>{ 0.0f }, view.viewProj, view.frustumPlanes);
    gp::memory::copyMemory(view.hzbViewProj, view.viewProj, sizeof(view.hzbViewProj));
    view.cameraPosition[0] = eye.x;
    view.cameraPosition[1] = eye.y;
    view.cameraPosition[2] = eye.z;
    view.viewportSize[0] = 1080.0f;
    view.viewportSize[1] = 1080.0f;
    view.viewportSize[2] = 8.0f;
    view.viewportSize[3] = 8.0f;
    view.lodParams[0] = 540.0f * 1.7320508f;   // 0.5 * 1080 * P[1][1]
    view.lodParams[1] = pixelThreshold;
    view.cullFlags = cullFlags;
    view.viewFlags = rendercore::kPackedViewFlagSwRaster;
    view.hzbIndex = 0u;
    view.hzbMaxMip = 0u;   // Single-mip HZB.
    return view;
}

rhi::resource::BufferRef createDagBuffer(
    const char* const name,
    const gp::UInt32 byteSize,
    const gp::UInt32 stride,
    const void* const data,
    const rhi::resource::BufferUsageFlags usage,
    const rhi::sync::ResourceAccess finalAccess
)
{
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    rhi::resource::BufferRef buf = cmdList.createBuffer(
        rhi::resource::BufferCreateDesc::create(name, byteSize, stride, usage)
            .setInitialState(rhi::sync::ResourceAccess::CopyDest)
    );
    if (buf.isValid())
    {
        void* const mapped = cmdList.lockBuffer(buf.get(), 0u, byteSize, rhi::resource::ResourceLockMode::WriteOnly);
        if (mapped != nullptr)
        {
            if (data != nullptr)
            {
                gp::memory::copyMemory(mapped, data, byteSize);
            }
            else
            {
                gp::memory::setMemory(mapped, 0, byteSize);
            }
            cmdList.unlockBuffer(buf.get());
        }
        const rhi::sync::TransitionInfo tr(buf.get(), rhi::sync::ResourceAccess::CopyDest, finalAccess);
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&tr, 1u));
    }
    return buf;
}

rhi::resource::TextureRef createSolidHzbTexture(const char* const name, const gp::Float32 depthValue)
{
    return createSplitHzbTexture(name, depthValue, depthValue);
}

rhi::resource::TextureRef
    createSplitHzbTexture(const char* const name, const gp::Float32 leftDepth, const gp::Float32 rightDepth)
{
    rhi::DynamicRHI* const rhi = rhi::getDynamicRHI();
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    rhi::resource::TextureRef tex = cmdList.createTexture(
        rhi::resource::TextureCreateDesc::create2D(name, 8, 8, rhi::PixelFormat::R32_Float)
            .setFlags(rhi::resource::TextureCreateFlags::ShaderResource)
            .setInitialState(rhi::sync::ResourceAccess::CopyDest)
    );
    if (tex.isValid())
    {
        rhi::resource::TextureLockArgs la{};
        la.texture = tex.get();
        la.lockMode = rhi::resource::ResourceLockMode::WriteOnly;
        const rhi::resource::TextureLockResult lr = rhi->lockTexture(cmdList, la);
        if (lr.data != nullptr)
        {
            for (gp::UInt32 y = 0u; y < 8u; ++y)
            {
                gp::Float32* const row = reinterpret_cast<gp::Float32*>(
                    static_cast<gp::UInt8*>(lr.data) + static_cast<gp::USize>(y) * lr.stride
                );
                for (gp::UInt32 x = 0u; x < 8u; ++x)
                {
                    row[x] = (x < 4u) ? leftDepth : rightDepth;
                }
            }
            rhi->unlockTexture(cmdList, la);
        }
        const rhi::sync::TransitionInfo tr(
            tex.get(), rhi::sync::ResourceAccess::CopyDest, rhi::sync::ResourceAccess::SRVCompute
        );
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&tr, 1u));
    }
    return tex;
}

ClusterDagGpuRunner::ClusterDagGpuRunner(const ProceduralCubeSphereDag& dag, const ClusterDagGpuRunnerConfig& config)
    : m_config(config)
{
    rhi::DynamicRHI* const rhi = rhi::getDynamicRHI();
    const rhi::shader::ShaderHash hash{};
    const gp::StringView kDagShader = "virtualgeometry/ClusterDagTraverse.hlsl";
    m_seedCS = rhi->createComputeShader(
        compileTestShader(
            kDagShader,
            "seedCS",
            rhi::shader::ShaderFrequency::Compute,
            shaderc::ShaderModel::SM_6_0,
            "GP_DAG_ENTRY_SEED"
        ),
        hash
    );
    m_traverseCS = rhi->createComputeShader(
        compileTestShader(kDagShader, "traverseNodeCS", rhi::shader::ShaderFrequency::Compute), hash
    );
    m_retestClustersCS = rhi->createComputeShader(
        compileTestShader(
            kDagShader,
            "retestOccludedClustersCS",
            rhi::shader::ShaderFrequency::Compute,
            shaderc::ShaderModel::SM_6_0,
            "GP_DAG_ENTRY_RETEST_CLUSTERS"
        ),
        hash
    );
    if (!m_seedCS.isValid() || !m_traverseCS.isValid() || !m_retestClustersCS.isValid() || config.instanceCount == 0u)
    {
        return;
    }
    m_seedPipe = rhi->createComputePipelineState(m_seedCS.get());
    m_pointSampler = rhi->createSamplerState(
        rhi::pipeline::SamplerStateDesc(
            rhi::pipeline::SamplerFilter::Point,
            rhi::pipeline::SamplerAddressMode::Clamp,
            rhi::pipeline::SamplerAddressMode::Clamp,
            rhi::pipeline::SamplerAddressMode::Clamp
        )
    );

    // Every instance shares the DAG and an identity transform; distinct draw slots tell their clusters apart.
    const gp::UInt32 instanceCount = config.instanceCount;
    gp::Vector<rendercore::ClusterDagInstanceRecord> dagInstances{};
    gp::Vector<rendercore::PackedTransform3x4> transforms{};
    dagInstances.resize(instanceCount);
    transforms.resize(instanceCount);
    for (gp::UInt32 i = 0u; i < instanceCount; ++i)
    {
        dagInstances[i] = rendercore::ClusterDagInstanceRecord{ i, config.rootNodeIndex, 0u, 0u };
        transforms[i] = rendercore::PackedTransform3x4{};
        transforms[i].rows[0][0] = 1.0f;
        transforms[i].rows[1][1] = 1.0f;
        transforms[i].rows[2][2] = 1.0f;
    }

    const rhi::resource::BufferUsageFlags kSrvUsage = rhi::resource::BufferUsageFlags::Static |
                                                      rhi::resource::BufferUsageFlags::StructuredBuffer |
                                                      rhi::resource::BufferUsageFlags::ShaderResource;
    const rhi::sync::ResourceAccess kSrv = rhi::sync::ResourceAccess::SRVCompute;

    const gp::UInt32 nodeCount = static_cast<gp::UInt32>(dag.nodes.size());
    const gp::UInt32 groupCount = static_cast<gp::UInt32>(dag.groups.size());
    const gp::UInt32 clusterCount = static_cast<gp::UInt32>(dag.clusters.size());
    m_instBuf = createDagBuffer(
        "DagInst",
        instanceCount * static_cast<gp::UInt32>(sizeof(rendercore::ClusterDagInstanceRecord)),
        sizeof(rendercore::ClusterDagInstanceRecord),
        dagInstances.data(),
        kSrvUsage,
        kSrv
    );
    m_xformBuf = createDagBuffer(
        "DagXform",
        instanceCount * static_cast<gp::UInt32>(sizeof(rendercore::PackedTransform3x4)),
        sizeof(rendercore::PackedTransform3x4),
        transforms.data(),
        kSrvUsage,
        kSrv
    );
    m_nodeBuf = createDagBuffer(
        "DagNodes",
        nodeCount * static_cast<gp::UInt32>(sizeof(rendercore::ClusterHierarchyNode)),
        sizeof(rendercore::ClusterHierarchyNode),
        dag.nodes.data(),
        kSrvUsage,
        kSrv
    );
    m_groupBuf = createDagBuffer(
        "DagGroups",
        groupCount * static_cast<gp::UInt32>(sizeof(rendercore::ClusterGroup)),
        sizeof(rendercore::ClusterGroup),
        dag.groups.data(),
        kSrvUsage,
        kSrv
    );
    m_meshletBuf = createDagBuffer(
        "DagMeshlets",
        clusterCount * static_cast<gp::UInt32>(sizeof(rendercore::Meshlet)),
        sizeof(rendercore::Meshlet),
        dag.clusters.data(),
        kSrvUsage,
        kSrv
    );
    m_boundsBuf = createDagBuffer(
        "DagBounds",
        clusterCount * static_cast<gp::UInt32>(sizeof(rendercore::MeshletBounds)),
        sizeof(rendercore::MeshletBounds),
        dag.clusterBounds.data(),
        kSrvUsage,
        kSrv
    );
    m_srcGrpBuf = createDagBuffer(
        "DagSrcGrps",
        clusterCount * static_cast<gp::UInt32>(sizeof(gp::UInt32)),
        sizeof(gp::UInt32),
        dag.clusterSourceGroups.data(),
        kSrvUsage,
        kSrv
    );

    // GPU Scene instance data + payload: one shared local-bounds slice when the instances deform, else no slice.
    gp::Vector<GpuSceneInstanceData> instanceData{};
    instanceData.resize(instanceCount);
    GpuSceneInstancePayloadElement payload[rendercore::kInstancePayloadLocalBoundsSize]{};
    if (config.hasLocalBounds)
    {
        payload[0].values[0] = config.localBoundsCenter.x;
        payload[0].values[1] = config.localBoundsCenter.y;
        payload[0].values[2] = config.localBoundsCenter.z;
        payload[1].values[0] = config.localBoundsExtent.x;
        payload[1].values[1] = config.localBoundsExtent.y;
        payload[1].values[2] = config.localBoundsExtent.z;
        for (GpuSceneInstanceData& data: instanceData)
        {
            data.payload.payloadOffset = 0u;
            data.payload.payloadFlags = static_cast<gp::UInt32>(rendercore::InstancePayloadFlags::HasLocalBounds);
        }
    }
    m_instDataBuf = createDagBuffer(
        "DagInstData",
        instanceCount * static_cast<gp::UInt32>(sizeof(GpuSceneInstanceData)),
        sizeof(GpuSceneInstanceData),
        instanceData.data(),
        kSrvUsage,
        kSrv
    );
    m_payloadBuf = createDagBuffer(
        "DagPayload", sizeof(payload), sizeof(GpuSceneInstancePayloadElement), payload, kSrvUsage, kSrv
    );

    m_instSrv = makeStructuredSrv(m_instBuf.get(), sizeof(rendercore::ClusterDagInstanceRecord), instanceCount);
    m_instDataSrv = makeStructuredSrv(m_instDataBuf.get(), sizeof(GpuSceneInstanceData), instanceCount);
    m_payloadSrv = makeStructuredSrv(
        m_payloadBuf.get(), sizeof(GpuSceneInstancePayloadElement), rendercore::kInstancePayloadLocalBoundsSize
    );
    m_xformSrv = makeStructuredSrv(m_xformBuf.get(), sizeof(rendercore::PackedTransform3x4), instanceCount);
    m_nodeSrv = makeStructuredSrv(m_nodeBuf.get(), sizeof(rendercore::ClusterHierarchyNode), nodeCount);
    m_groupSrv = makeStructuredSrv(m_groupBuf.get(), sizeof(rendercore::ClusterGroup), groupCount);
    m_meshletSrv = makeStructuredSrv(m_meshletBuf.get(), sizeof(rendercore::Meshlet), clusterCount);
    m_boundsSrv = makeStructuredSrv(m_boundsBuf.get(), sizeof(rendercore::MeshletBounds), clusterCount);
    m_srcGrpSrv = makeStructuredSrv(m_srcGrpBuf.get(), sizeof(gp::UInt32), clusterCount);

    const gp::UInt32 itemStride = static_cast<gp::UInt32>(sizeof(rendercore::ClusterDagQueueItem));
    const gp::UInt32 occludedClusterStride = static_cast<gp::UInt32>(sizeof(rendercore::ClusterDagOccludedCluster));
    const gp::UInt32 maxVisible = config.visibleCapacity;
    const gp::UInt32 maxOccludedClusters =
        (config.occludedClusterCapacity != 0u) ? config.occludedClusterCapacity : maxVisible;
    const gp::UInt32 sharedVisible = config.visibleCapacity * gp::math::max(config.viewCapacity, 1u);
    createRwBuffer("DagQueueA", itemStride, config.queueCapacity, m_queueA);
    createRwBuffer("DagQueueB", itemStride, config.queueCapacity, m_queueB);
    createRwBuffer("DagOccNodes", itemStride, config.queueCapacity, m_occNodes);
    createRwBuffer("DagInstArgs", 4u, kClusterDagQueueArgsUintCount, m_instArgs);
    createRwBuffer("DagOccArgs", 4u, kClusterDagQueueArgsUintCount, m_occArgs);
    createRwBuffer("DagOccClusters", occludedClusterStride, maxOccludedClusters, m_occClusters);
    createRwBuffer("DagOccClusterArgs", 4u, kClusterDagQueueArgsUintCount, m_occClusterArgs);
    for (RwBuffer& levelArgs: m_levelArgs)
    {
        createRwBuffer("DagLevelArgs", 4u, kClusterDagQueueArgsUintCount, levelArgs);
    }
    createRwBuffer("DagVisClusters", sizeof(rendercore::VisibleCluster), sharedVisible, m_visClusters);
    createRwBuffer("DagVisDrawArgs", sizeof(rhi::command::DrawIndirectParameters), sharedVisible, m_visDrawArgs);
    createRwBuffer("DagDisoccDrawArgs", sizeof(rhi::command::DrawIndirectParameters), maxVisible, m_disoccDrawArgs);
    createRwBuffer("DagVisCounts", 4u, kClusterDagCountSlotCount, m_visCounts);
    createRwBuffer("DagStats", 4u, kClusterDagStatsCounterCount, m_stats);
    createRwBuffer("DagSwClusterIndices", 4u, maxVisible, m_swIdx);
    createRwBuffer("DagDisoccSwClusterIndices", 4u, maxVisible, m_disoccSwIdx);
    createRwBuffer("DagSwIndirectArgs", 4u, kSwClusterIndirectArgsUintCount, m_swArgs);
    createRwBuffer("DagGpuMessages", 4u, kGpuMessageBufferWords, m_messages);
}

bool ClusterDagGpuRunner::isValid() const noexcept
{
    return m_seedPipe.isValid() && m_traverseCS.isValid() && m_retestClustersCS.isValid() && m_pointSampler.isValid() &&
           m_srcGrpBuf.isValid() && m_swArgs.buffer.isValid() && m_swArgs.uav.isValid();
}

rhi::pipeline::ComputePipelineState* ClusterDagGpuRunner::getOrCreateSpecializedPipeline(
    rhi::shader::ComputeShader* const shader,
    const ClusterDagTraverseDomain& domain,
    gp::Array<rhi::pipeline::ComputePipelineStateRef, ClusterDagTraverseDomain::kSpecializationVariantCount>& cache
)
{
    const gp::UInt32 specId = domain.toSpecializationId();
    if (!cache[specId].isValid() && shader != nullptr)
    {
        rhi::shader::SpecializationContainer constants{};
        constants.reserve(ClusterDagTraverseDomain::kSpecializationCount);
        domain.collectSpecializationConstants(constants);
        const rhi::pipeline::ComputePipelineStateInitializer init(
            shader, rhi::shader::SpecializationView(constants.data(), constants.size())
        );
        cache[specId] = rhi::getDynamicRHI()->createComputePipelineState(init);
    }
    return cache[specId].get();
}

void ClusterDagGpuRunner::createRwBuffer(
    const char* const name, const gp::UInt32 stride, const gp::UInt32 count, RwBuffer& outBuffer
)
{
    const rhi::resource::BufferUsageFlags kRwUsage =
        rhi::resource::BufferUsageFlags::StructuredBuffer | rhi::resource::BufferUsageFlags::UnorderedAccess |
        rhi::resource::BufferUsageFlags::ShaderResource | rhi::resource::BufferUsageFlags::DrawIndirect;
    outBuffer.buffer =
        createDagBuffer(name, stride * count, stride, nullptr, kRwUsage, rhi::sync::ResourceAccess::UAVCompute);
    outBuffer.srv = makeStructuredSrv(outBuffer.buffer.get(), stride, count);
    outBuffer.uav = makeStructuredUav(outBuffer.buffer.get(), stride, count);
    outBuffer.state = rhi::sync::ResourceAccess::UAVCompute;
}

void ClusterDagGpuRunner::transition(RwBuffer& buffer, const rhi::sync::ResourceAccess dstState)
{
    const rhi::sync::TransitionInfo tr(buffer.buffer.get(), buffer.state, dstState);
    rhi::command::getImmediateCommandList().transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&tr, 1u));
    buffer.state = dstState;
}

ClusterDagGpuRunner::RwBuffer& ClusterDagGpuRunner::getNodeList(const ClusterDagNodeList list) noexcept
{
    switch (list)
    {
    case ClusterDagNodeList::QueueA:
        return m_queueA;
    case ClusterDagNodeList::QueueB:
        return m_queueB;
    default:
        return m_occNodes;
    }
}

void ClusterDagGpuRunner::readBack(rhi::resource::Buffer* const buf, void* const outData, const gp::UInt32 byteSize)
{
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    const void* const mapped = cmdList.lockBuffer(buf, 0u, byteSize, rhi::resource::ResourceLockMode::ReadOnly);
    if (mapped != nullptr)
    {
        gp::memory::copyMemory(outData, mapped, byteSize);
    }
    cmdList.unlockBuffer(buf);
}

void ClusterDagGpuRunner::run(const ClusterDagGpuRunDesc& desc, ClusterDagGpuRunResult& outResult)
{
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    const rhi::sync::ResourceAccess kUav = rhi::sync::ResourceAccess::UAVCompute;
    const rhi::sync::ResourceAccess kSrv = rhi::sync::ResourceAccess::SRVCompute;
    const rhi::sync::ResourceAccess kIndirectSrv = rhi::sync::ResourceAccess::IndirectArgs | kSrv;

    const rendercore::PackedView cameraView = makeClusterDagTestView(desc.eye, desc.cullFlags, desc.pixelThreshold);
    const rendercore::PackedView* const views = (desc.views != nullptr) ? desc.views : &cameraView;
    const gp::UInt32 viewCount =
        (desc.views != nullptr) ? gp::math::min(desc.viewCount, gp::math::max(m_config.viewCapacity, 1u)) : 1u;
    const gp::UInt32 sharedVisible = m_config.visibleCapacity * gp::math::max(m_config.viewCapacity, 1u);
    const rhi::resource::BufferRef viewBuf = createDagBuffer(
        "DagPackedViews",
        viewCount * static_cast<gp::UInt32>(sizeof(rendercore::PackedView)),
        sizeof(rendercore::PackedView),
        views,
        rhi::resource::BufferUsageFlags::StructuredBuffer | rhi::resource::BufferUsageFlags::ShaderResource,
        kSrv
    );
    const rhi::view::ShaderResourceViewRef viewSrv =
        makeStructuredSrv(viewBuf.get(), sizeof(rendercore::PackedView), viewCount);

    const gp::UInt32 maxOccludedClusters =
        (m_config.occludedClusterCapacity != 0u) ? m_config.occludedClusterCapacity : m_config.visibleCapacity;
    ClusterDagTraverseParams params = makeClusterDagTraverseParams(
        m_config.queueCapacity,
        m_config.instanceCount,
        viewCount,
        sharedVisible,
        m_config.visibleCapacity,
        desc.isPass2FromOccluded ? CullPass::Pass2 : CullPass::Pass1,
        maxOccludedClusters
    );

    gp::UInt32 unionCullFlags = 0u;
    for (gp::UInt32 v = 0u; v < viewCount; ++v)
    {
        unionCullFlags |= views[v].cullFlags;
    }

    // Page streaming views: the residency table and fixups are read-only, the feedback ring is a raw UAV.
    const bool isStreaming = (unionCullFlags & static_cast<gp::UInt32>(ClusterCullFlags::PageStreaming)) != 0u &&
                             desc.streaming.pageFixups != nullptr && desc.streaming.residencyTable != nullptr &&
                             desc.streaming.feedbackRing != nullptr;
    rhi::view::ShaderResourceViewRef fixupSrv{};
    rhi::view::ShaderResourceViewRef residencySrv{};
    rhi::view::UnorderedAccessViewRef ringUav{};
    if (isStreaming)
    {
        fixupSrv = makeStructuredSrv(
            desc.streaming.pageFixups,
            sizeof(rendercore::ClusterPageFixupEntry),
            desc.streaming.pageFixups->getSize() / static_cast<gp::UInt32>(sizeof(rendercore::ClusterPageFixupEntry))
        );
        residencySrv = makeStructuredSrv(
            desc.streaming.residencyTable, 16u, desc.streaming.residencyCapacity   // `PageResidencyEntry`.
        );
        ringUav = makeRawUav(desc.streaming.feedbackRing);
    }

    transition(m_visCounts, kUav);
    transition(m_stats, kUav);
    transition(m_swArgs, kUav);
    if (!desc.isPass2FromOccluded)
    {
        transition(m_instArgs, kUav);
        transition(m_occArgs, kUav);
        transition(m_occClusterArgs, kUav);

        cmdList.setComputePipelineState(m_seedPipe.get());
        rhi::shader::BatchedShaderParameters& sp = cmdList.getScratchShaderParameters();
        sp.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(params)), &params);
        sp.setUAVParameter(1u, m_instArgs.uav.get());
        sp.setUAVParameter(2u, m_visCounts.uav.get());
        sp.setUAVParameter(3u, m_occArgs.uav.get());
        sp.setUAVParameter(4u, m_stats.uav.get());
        sp.setUAVParameter(5u, m_swArgs.uav.get());
        sp.setUAVParameter(6u, m_occClusterArgs.uav.get());
        cmdList.setBatchedShaderParameters(m_seedCS.get(), sp);
        cmdList.dispatchComputeShader(1u, 1u, 1u);
    }

    for (RwBuffer& levelArgs: m_levelArgs)
    {
        transition(levelArgs, kUav);
        cmdList.clearUAVUint(levelArgs.uav.get(), rhi::resource::UIntVector4{ 0u, 0u, 0u, 0u });
    }
    // One run is one frame of the message ring.
    transition(m_messages, kUav);
    cmdList.clearUAVUint(m_messages.uav.get(), rhi::resource::UIntVector4{ 0u, 0u, 0u, 0u });

    const CullPass cullPass = desc.isPass2FromOccluded ? CullPass::Pass2 : CullPass::Pass1;
    const ClusterDagTraverseDomain domain = makeClusterDagTraverseDomain(views, viewCount, cullPass);
    rhi::pipeline::ComputePipelineState* const traversePipe =
        getOrCreateSpecializedPipeline(m_traverseCS.get(), domain, m_traversePipes);
    ASSERT_NE(traversePipe, nullptr);

    // Same binding plan as `ClusterDagTraversalPasses.cpp:resolveDispatchBuffers`.
    const ClusterDagNodeList source =
        desc.isPass2FromOccluded ? ClusterDagNodeList::OccludedNodes : ClusterDagNodeList::Instances;
    for (gp::UInt32 dispatchIndex = 0u; dispatchIndex < kClusterDagTraverseDispatchCount; ++dispatchIndex)
    {
        const ClusterDagDispatchStep step =
            planClusterDagDispatch(dispatchIndex, kClusterDagTraverseDispatchCount, source);
        const ClusterDagNodeList spare =
            (step.output == ClusterDagNodeList::QueueA) ? ClusterDagNodeList::QueueB : ClusterDagNodeList::QueueA;
        RwBuffer& outQueue = getNodeList(step.output);
        RwBuffer& outArgs = m_levelArgs[dispatchIndex];
        RwBuffer* inQueue = &getNodeList(spare);
        RwBuffer* inArgs = &m_instArgs;
        RwBuffer* occNodes = &m_occNodes;
        RwBuffer* occArgs = &m_occArgs;
        if (step.input == ClusterDagNodeList::OccludedNodes)
        {
            inQueue = &m_occNodes;
            inArgs = &m_occArgs;
            occNodes = &getNodeList(spare);
            occArgs = &m_instArgs;
        }
        else if (isClusterDagQueue(step.input))
        {
            inQueue = &getNodeList(step.input);
            inArgs = &m_levelArgs[dispatchIndex - 1u];
        }

        transition(*inQueue, kSrv);
        transition(*inArgs, kIndirectSrv);
        transition(outQueue, kUav);
        transition(outArgs, kUav);
        transition(*occNodes, kUav);
        transition(*occArgs, kUav);
        transition(m_occClusters, kUav);
        transition(m_occClusterArgs, kUav);
        transition(m_visClusters, kUav);
        transition(m_visDrawArgs, kUav);
        transition(m_disoccDrawArgs, kUav);
        transition(m_swIdx, kUav);
        transition(m_disoccSwIdx, kUav);

        params.queueLimits[2] = static_cast<gp::UInt32>(step.flags);
        cmdList.setComputePipelineState(traversePipe);
        rhi::shader::BatchedShaderParameters& tp = cmdList.getScratchShaderParameters();
        tp.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(params)), &params);
        tp.setShaderTexture(1u, desc.hzb);
        tp.setShaderSampler(2u, m_pointSampler.get());
        tp.setShaderResourceViewParameter(3u, inQueue->srv.get());
        tp.setShaderResourceViewParameter(4u, inArgs->srv.get());
        tp.setShaderResourceViewParameter(5u, m_xformSrv.get());
        tp.setShaderResourceViewParameter(6u, m_nodeSrv.get());
        tp.setShaderResourceViewParameter(7u, m_groupSrv.get());
        tp.setShaderResourceViewParameter(8u, m_meshletSrv.get());
        tp.setShaderResourceViewParameter(9u, m_boundsSrv.get());
        tp.setShaderResourceViewParameter(10u, m_srcGrpSrv.get());
        tp.setUAVParameter(11u, outQueue.uav.get());
        tp.setUAVParameter(12u, outArgs.uav.get());
        tp.setUAVParameter(13u, occNodes->uav.get());
        tp.setUAVParameter(14u, occArgs->uav.get());
        tp.setUAVParameter(15u, m_visClusters.uav.get());
        tp.setUAVParameter(16u, m_visDrawArgs.uav.get());
        tp.setUAVParameter(17u, m_visCounts.uav.get());
        tp.setUAVParameter(18u, m_stats.uav.get());
        tp.setUAVParameter(19u, m_swIdx.uav.get());
        tp.setUAVParameter(20u, m_swArgs.uav.get());
        tp.setUAVParameter(21u, m_disoccDrawArgs.uav.get());
        if (isStreaming)
        {
            tp.setShaderResourceViewParameter(22u, fixupSrv.get());
            tp.setShaderResourceViewParameter(23u, residencySrv.get());
            tp.setUAVParameter(24u, ringUav.get());
        }
        tp.setUAVParameter(25u, m_disoccSwIdx.uav.get());
        tp.setShaderResourceViewParameter(26u, m_instSrv.get());
        tp.setUAVParameter(27u, m_messages.uav.get());
        tp.setShaderResourceViewParameter(28u, viewSrv.get());
        tp.setUAVParameter(29u, m_occClusters.uav.get());
        tp.setUAVParameter(30u, m_occClusterArgs.uav.get());
        tp.setShaderResourceViewParameter(31u, m_instDataSrv.get());
        tp.setShaderResourceViewParameter(32u, m_payloadSrv.get());
        cmdList.setBatchedShaderParameters(m_traverseCS.get(), tp);
        cmdList.dispatchIndirectComputeShader(inArgs->buffer.get(), 0u);
    }

    if (desc.isPass2FromOccluded)
    {
        rhi::pipeline::ComputePipelineState* const retestPipe =
            getOrCreateSpecializedPipeline(m_retestClustersCS.get(), domain, m_retestClustersPipes);
        ASSERT_NE(retestPipe, nullptr);

        transition(m_occClusters, kSrv);
        transition(m_occClusterArgs, kIndirectSrv);
        transition(m_visClusters, kUav);
        transition(m_visDrawArgs, kUav);
        transition(m_disoccDrawArgs, kUav);
        transition(m_visCounts, kUav);
        transition(m_stats, kUav);
        transition(m_swIdx, kUav);
        transition(m_disoccSwIdx, kUav);
        transition(m_swArgs, kUav);
        transition(m_messages, kUav);

        cmdList.setComputePipelineState(retestPipe);
        rhi::shader::BatchedShaderParameters& rp = cmdList.getScratchShaderParameters();
        rp.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(params)), &params);
        rp.setShaderTexture(1u, desc.hzb);
        rp.setShaderSampler(2u, m_pointSampler.get());
        rp.setShaderResourceViewParameter(3u, m_occClusters.srv.get());
        rp.setShaderResourceViewParameter(4u, m_occClusterArgs.srv.get());
        rp.setShaderResourceViewParameter(5u, m_xformSrv.get());
        rp.setShaderResourceViewParameter(6u, m_meshletSrv.get());
        rp.setShaderResourceViewParameter(7u, m_boundsSrv.get());
        rp.setShaderResourceViewParameter(8u, m_instSrv.get());
        rp.setShaderResourceViewParameter(9u, viewSrv.get());
        rp.setUAVParameter(10u, m_visClusters.uav.get());
        rp.setUAVParameter(11u, m_visDrawArgs.uav.get());
        rp.setUAVParameter(12u, m_visCounts.uav.get());
        rp.setUAVParameter(13u, m_stats.uav.get());
        rp.setUAVParameter(14u, m_swIdx.uav.get());
        rp.setUAVParameter(15u, m_swArgs.uav.get());
        rp.setUAVParameter(16u, m_disoccDrawArgs.uav.get());
        rp.setUAVParameter(17u, m_disoccSwIdx.uav.get());
        rp.setUAVParameter(18u, m_messages.uav.get());
        rp.setShaderResourceViewParameter(19u, m_instDataSrv.get());
        rp.setShaderResourceViewParameter(20u, m_payloadSrv.get());
        cmdList.setBatchedShaderParameters(m_retestClustersCS.get(), rp);
        cmdList.dispatchIndirectComputeShader(m_occClusterArgs.buffer.get(), 0u);
    }

    transition(m_visCounts, rhi::sync::ResourceAccess::CopySrc);
    transition(m_visClusters, rhi::sync::ResourceAccess::CopySrc);
    transition(m_stats, rhi::sync::ResourceAccess::CopySrc);
    transition(m_occArgs, rhi::sync::ResourceAccess::CopySrc);
    transition(m_occClusterArgs, rhi::sync::ResourceAccess::CopySrc);
    transition(m_swArgs, rhi::sync::ResourceAccess::CopySrc);
    transition(m_messages, rhi::sync::ResourceAccess::CopySrc);
    cmdList.blockUntilGPUIdle(true);

    outResult.messages.resize(kGpuMessageBufferWords);
    readBack(m_messages.buffer.get(), outResult.messages.data(), kGpuMessageBufferWords * 4u);

    gp::UInt32 counts[kClusterDagCountSlotCount]{};
    readBack(m_visCounts.buffer.get(), counts, sizeof(counts));
    for (gp::UInt32 v = 0u; v < kClusterDagMaxViews; ++v)
    {
        outResult.hwCounts[v] = counts[getClusterDagViewCountSlot(v)];
    }
    outResult.hwCount = outResult.hwCounts[0];
    readBack(m_stats.buffer.get(), &outResult.stats, sizeof(outResult.stats));

    gp::UInt32 occArgsRead[kClusterDagQueueArgsUintCount]{};
    readBack(m_occArgs.buffer.get(), occArgsRead, sizeof(occArgsRead));
    outResult.occludedNodes = occArgsRead[3u];

    gp::UInt32 occClusterArgsRead[kClusterDagQueueArgsUintCount]{};
    readBack(m_occClusterArgs.buffer.get(), occClusterArgsRead, sizeof(occClusterArgsRead));
    outResult.occludedClusters = occClusterArgsRead[3u];

    gp::UInt32 swArgsRead[kSwClusterIndirectArgsUintCount]{};
    readBack(m_swArgs.buffer.get(), swArgsRead, sizeof(swArgsRead));
    outResult.swCount = swArgsRead[kSwRasterArgsClusterCountIndex];
    const rdg::RDGGroupCount swGroups =
        rdg::computeGroupCountWrapped(gp::math::min(outResult.swCount, m_config.visibleCapacity), 1u);
    EXPECT_EQ(swArgsRead[0u], swGroups.x);
    EXPECT_EQ(swArgsRead[1u], swGroups.y);
    EXPECT_EQ(swArgsRead[2u], 1u);

    // `clustersSelected` counts every emit attempt; only the first `sharedVisible` were stored.
    outResult.visible.resize(gp::math::min(outResult.stats.clustersSelected, sharedVisible));
    if (!outResult.visible.isEmpty())
    {
        readBack(
            m_visClusters.buffer.get(),
            outResult.visible.data(),
            static_cast<gp::UInt32>(outResult.visible.size() * sizeof(rendercore::VisibleCluster))
        );
    }
}

}   // namespace gp::renderer::tests
