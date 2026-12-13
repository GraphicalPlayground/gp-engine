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
#include "pipeline/SamplerStateDesc.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "resources/TextureCreateDesc.hpp"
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
                    row[x] = depthValue;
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
    if (!m_seedCS.isValid() || !m_traverseCS.isValid() || config.instanceCount == 0u)
    {
        return;
    }
    m_seedPipe = rhi->createComputePipelineState(m_seedCS.get());
    m_traversePipe = rhi->createComputePipelineState(m_traverseCS.get());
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

    m_instSrv = makeStructuredSrv(m_instBuf.get(), sizeof(rendercore::ClusterDagInstanceRecord), instanceCount);
    m_xformSrv = makeStructuredSrv(m_xformBuf.get(), sizeof(rendercore::PackedTransform3x4), instanceCount);
    m_nodeSrv = makeStructuredSrv(m_nodeBuf.get(), sizeof(rendercore::ClusterHierarchyNode), nodeCount);
    m_groupSrv = makeStructuredSrv(m_groupBuf.get(), sizeof(rendercore::ClusterGroup), groupCount);
    m_meshletSrv = makeStructuredSrv(m_meshletBuf.get(), sizeof(rendercore::Meshlet), clusterCount);
    m_boundsSrv = makeStructuredSrv(m_boundsBuf.get(), sizeof(rendercore::MeshletBounds), clusterCount);
    m_srcGrpSrv = makeStructuredSrv(m_srcGrpBuf.get(), sizeof(gp::UInt32), clusterCount);

    const gp::UInt32 itemStride = static_cast<gp::UInt32>(sizeof(rendercore::ClusterDagQueueItem));
    const gp::UInt32 maxVisible = config.visibleCapacity;
    createRwBuffer("DagQueueA", itemStride, config.queueCapacity, m_queueA);
    createRwBuffer("DagQueueB", itemStride, config.queueCapacity, m_queueB);
    createRwBuffer("DagOccNodes", itemStride, config.queueCapacity, m_occNodes);
    createRwBuffer("DagInstArgs", 4u, kClusterDagQueueArgsUintCount, m_instArgs);
    createRwBuffer("DagOccArgs", 4u, kClusterDagQueueArgsUintCount, m_occArgs);
    for (RwBuffer& levelArgs: m_levelArgs)
    {
        createRwBuffer("DagLevelArgs", 4u, kClusterDagQueueArgsUintCount, levelArgs);
    }
    createRwBuffer("DagVisClusters", sizeof(rendercore::VisibleCluster), maxVisible, m_visClusters);
    createRwBuffer("DagVisDrawArgs", sizeof(rhi::command::DrawIndirectParameters), maxVisible, m_visDrawArgs);
    createRwBuffer("DagVisCounts", 4u, kClusterCullCountSlotCount, m_visCounts);
    createRwBuffer("DagStats", 4u, kClusterDagStatsCounterCount, m_stats);
    createRwBuffer("DagSwClusterIndices", 4u, maxVisible, m_swIdx);
    createRwBuffer("DagSwIndirectArgs", 4u, kSwClusterIndirectArgsUintCount, m_swArgs);
    createRwBuffer("DagGpuMessages", 4u, kGpuMessageBufferWords, m_messages);
}

bool ClusterDagGpuRunner::isValid() const noexcept
{
    return m_seedPipe.isValid() && m_traversePipe.isValid() && m_pointSampler.isValid() && m_srcGrpBuf.isValid() &&
           m_swArgs.buffer.isValid() && m_swArgs.uav.isValid();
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

    ClusterDagTraverseParams params{};
    buildReverseZCamera(desc.eye, gp::math::Vector3<gp::Float32>{ 0.0f }, params.viewProj, params.frustumPlanes);
    gp::memory::copyMemory(params.hzbViewProj, params.viewProj, sizeof(params.hzbViewProj));
    params.cameraPosition[0] = desc.eye.x;
    params.cameraPosition[1] = desc.eye.y;
    params.cameraPosition[2] = desc.eye.z;
    params.viewportSize[0] = 1080.0f;
    params.viewportSize[1] = 1080.0f;
    params.viewportSize[2] = 8.0f;
    params.viewportSize[3] = 8.0f;
    params.lodParams[0] = 540.0f * 1.7320508f;   // 0.5 * 1080 * P[1][1]
    params.lodParams[1] = desc.pixelThreshold;
    params.queueLimits[0] = m_config.queueCapacity;
    params.queueLimits[1] = m_config.instanceCount;
    params.cullFlags[0] = desc.cullFlags;
    params.cullFlags[1] = 0u;   // Single-mip HZB.
    params.cullFlags[2] = m_config.visibleCapacity;
    params.cullFlags[3] = desc.isPass2FromOccluded ? 1u : 0u;

    // Page streaming views: the residency table and fixups are read-only, the feedback ring is a raw UAV.
    const bool isStreaming = (desc.cullFlags & static_cast<gp::UInt32>(ClusterCullFlags::PageStreaming)) != 0u &&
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

        cmdList.setComputePipelineState(m_seedPipe.get());
        rhi::shader::BatchedShaderParameters& sp = cmdList.getScratchShaderParameters();
        sp.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(params)), &params);
        sp.setUAVParameter(1u, m_instArgs.uav.get());
        sp.setUAVParameter(2u, m_visCounts.uav.get());
        sp.setUAVParameter(3u, m_occArgs.uav.get());
        sp.setUAVParameter(4u, m_stats.uav.get());
        sp.setUAVParameter(5u, m_swArgs.uav.get());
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
        transition(m_visClusters, kUav);
        transition(m_swIdx, kUav);

        params.queueLimits[2] = static_cast<gp::UInt32>(step.flags);
        cmdList.setComputePipelineState(m_traversePipe.get());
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
        if (isStreaming)
        {
            tp.setShaderResourceViewParameter(22u, fixupSrv.get());
            tp.setShaderResourceViewParameter(23u, residencySrv.get());
            tp.setUAVParameter(24u, ringUav.get());
        }
        tp.setShaderResourceViewParameter(26u, m_instSrv.get());
        tp.setUAVParameter(27u, m_messages.uav.get());
        cmdList.setBatchedShaderParameters(m_traverseCS.get(), tp);
        cmdList.dispatchIndirectComputeShader(inArgs->buffer.get(), 0u);
    }

    transition(m_visCounts, rhi::sync::ResourceAccess::CopySrc);
    transition(m_visClusters, rhi::sync::ResourceAccess::CopySrc);
    transition(m_stats, rhi::sync::ResourceAccess::CopySrc);
    transition(m_occArgs, rhi::sync::ResourceAccess::CopySrc);
    transition(m_swArgs, rhi::sync::ResourceAccess::CopySrc);
    transition(m_messages, rhi::sync::ResourceAccess::CopySrc);
    cmdList.blockUntilGPUIdle(true);

    outResult.messages.resize(kGpuMessageBufferWords);
    readBack(m_messages.buffer.get(), outResult.messages.data(), kGpuMessageBufferWords * 4u);

    gp::UInt32 counts[kClusterCullCountSlotCount]{};
    readBack(m_visCounts.buffer.get(), counts, sizeof(counts));
    outResult.hwCount = counts[kClusterCullCountSlotVisible];
    readBack(m_stats.buffer.get(), &outResult.stats, sizeof(outResult.stats));

    gp::UInt32 occArgsRead[kClusterDagQueueArgsUintCount]{};
    readBack(m_occArgs.buffer.get(), occArgsRead, sizeof(occArgsRead));
    outResult.occludedNodes = occArgsRead[3u];

    gp::UInt32 swArgsRead[kSwClusterIndirectArgsUintCount]{};
    readBack(m_swArgs.buffer.get(), swArgsRead, sizeof(swArgsRead));
    outResult.swCount = swArgsRead[kSwRasterArgsClusterCountIndex];
    const rdg::RDGGroupCount swGroups =
        rdg::computeGroupCountWrapped(gp::math::min(outResult.swCount, m_config.visibleCapacity), 1u);
    EXPECT_EQ(swArgsRead[0u], swGroups.x);
    EXPECT_EQ(swArgsRead[1u], swGroups.y);
    EXPECT_EQ(swArgsRead[2u], 1u);

    // `clustersSelected` counts every emit attempt; only the first `visibleCapacity` were stored.
    outResult.visible.resize(gp::math::min(outResult.stats.clustersSelected, m_config.visibleCapacity));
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
