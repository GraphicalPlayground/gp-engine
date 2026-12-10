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

ClusterDagGpuRunner::ClusterDagGpuRunner(const ProceduralCubeSphereDag& dag)
{
    rhi::DynamicRHI* const rhi = rhi::getDynamicRHI();
    const rhi::shader::ShaderHash hash{};
    const gp::StringView kDagShader = "virtualgeometry/ClusterDagTraverse.hlsl";
    m_clearCS = rhi->createComputeShader(
        compileTestShader(
            kDagShader,
            "clearQueueCS",
            rhi::shader::ShaderFrequency::Compute,
            shaderc::ShaderModel::SM_6_0,
            "GP_DAG_ENTRY_CLEAR"
        ),
        hash
    );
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
    if (!m_clearCS.isValid() || !m_seedCS.isValid() || !m_traverseCS.isValid())
    {
        return;
    }
    m_clearPipe = rhi->createComputePipelineState(m_clearCS.get());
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

    const ClusterDagInstanceRecord dagInstance{ 0u, 0u, 0u, 0u };
    rendercore::PackedTransform3x4 identityTransform{};
    identityTransform.rows[0][0] = 1.0f;
    identityTransform.rows[1][1] = 1.0f;
    identityTransform.rows[2][2] = 1.0f;

    const rhi::resource::BufferUsageFlags kSrvUsage = rhi::resource::BufferUsageFlags::Static |
                                                      rhi::resource::BufferUsageFlags::StructuredBuffer |
                                                      rhi::resource::BufferUsageFlags::ShaderResource;
    const rhi::resource::BufferUsageFlags kRwUsage =
        rhi::resource::BufferUsageFlags::StructuredBuffer | rhi::resource::BufferUsageFlags::UnorderedAccess |
        rhi::resource::BufferUsageFlags::ShaderResource | rhi::resource::BufferUsageFlags::DrawIndirect;
    const rhi::sync::ResourceAccess kSrv = rhi::sync::ResourceAccess::SRVCompute;
    const rhi::sync::ResourceAccess kUav = rhi::sync::ResourceAccess::UAVCompute;

    const gp::UInt32 nodeCount = static_cast<gp::UInt32>(dag.nodes.size());
    const gp::UInt32 groupCount = static_cast<gp::UInt32>(dag.groups.size());
    const gp::UInt32 clusterCount = static_cast<gp::UInt32>(dag.clusters.size());
    m_instBuf = createDagBuffer(
        "DagInst", sizeof(dagInstance), sizeof(ClusterDagInstanceRecord), &dagInstance, kSrvUsage, kSrv
    );
    m_xformBuf = createDagBuffer(
        "DagXform",
        sizeof(identityTransform),
        sizeof(rendercore::PackedTransform3x4),
        &identityTransform,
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

    const gp::UInt32 queueBytes = kMaxQueue * static_cast<gp::UInt32>(sizeof(ClusterDagQueueItem));
    const gp::UInt32 argsBytes = kClusterDagQueueArgsUintCount * 4u;
    m_queueA = createDagBuffer("DagQueueA", queueBytes, sizeof(ClusterDagQueueItem), nullptr, kRwUsage, kUav);
    m_queueB = createDagBuffer("DagQueueB", queueBytes, sizeof(ClusterDagQueueItem), nullptr, kRwUsage, kUav);
    m_argsA = createDagBuffer("DagArgsA", argsBytes, 4u, nullptr, kRwUsage, kUav);
    m_argsB = createDagBuffer("DagArgsB", argsBytes, 4u, nullptr, kRwUsage, kUav);
    m_occNodes = createDagBuffer("DagOccNodes", queueBytes, sizeof(ClusterDagQueueItem), nullptr, kRwUsage, kUav);
    m_occArgs = createDagBuffer("DagOccArgs", argsBytes, 4u, nullptr, kRwUsage, kUav);
    m_visClusters = createDagBuffer(
        "DagVisClusters",
        kMaxVisible * static_cast<gp::UInt32>(sizeof(VisibleCluster)),
        sizeof(VisibleCluster),
        nullptr,
        kRwUsage,
        kUav
    );
    m_visDrawArgs = createDagBuffer(
        "DagVisDrawArgs",
        kMaxVisible * static_cast<gp::UInt32>(sizeof(rhi::command::DrawIndirectParameters)),
        sizeof(rhi::command::DrawIndirectParameters),
        nullptr,
        kRwUsage,
        kUav
    );
    m_visCounts = createDagBuffer("DagVisCounts", kClusterCullCountSlotCount * 4u, 4u, nullptr, kRwUsage, kUav);
    m_stats = createDagBuffer("DagStats", kClusterDagStatsCounterCount * 4u, 4u, nullptr, kRwUsage, kUav);
    m_swIdx = createDagBuffer("DagSwClusterIndices", kMaxVisible * 4u, 4u, nullptr, kRwUsage, kUav);
    m_swArgs = createDagBuffer("DagSwIndirectArgs", kSwClusterIndirectArgsUintCount * 4u, 4u, nullptr, kRwUsage, kUav);

    m_instSrv = makeStructuredSrv(m_instBuf.get(), sizeof(ClusterDagInstanceRecord), 1u);
    m_xformSrv = makeStructuredSrv(m_xformBuf.get(), sizeof(rendercore::PackedTransform3x4), 1u);
    m_nodeSrv = makeStructuredSrv(m_nodeBuf.get(), sizeof(rendercore::ClusterHierarchyNode), nodeCount);
    m_groupSrv = makeStructuredSrv(m_groupBuf.get(), sizeof(rendercore::ClusterGroup), groupCount);
    m_meshletSrv = makeStructuredSrv(m_meshletBuf.get(), sizeof(rendercore::Meshlet), clusterCount);
    m_boundsSrv = makeStructuredSrv(m_boundsBuf.get(), sizeof(rendercore::MeshletBounds), clusterCount);
    m_srcGrpSrv = makeStructuredSrv(m_srcGrpBuf.get(), sizeof(gp::UInt32), clusterCount);
    m_queueASrv = makeStructuredSrv(m_queueA.get(), sizeof(ClusterDagQueueItem), kMaxQueue);
    m_queueBSrv = makeStructuredSrv(m_queueB.get(), sizeof(ClusterDagQueueItem), kMaxQueue);
    m_argsASrv = makeStructuredSrv(m_argsA.get(), 4u, kClusterDagQueueArgsUintCount);
    m_argsBSrv = makeStructuredSrv(m_argsB.get(), 4u, kClusterDagQueueArgsUintCount);
    m_occNodesSrv = makeStructuredSrv(m_occNodes.get(), sizeof(ClusterDagQueueItem), kMaxQueue);
    m_occArgsSrv = makeStructuredSrv(m_occArgs.get(), 4u, kClusterDagQueueArgsUintCount);

    m_queueAUav = makeStructuredUav(m_queueA.get(), sizeof(ClusterDagQueueItem), kMaxQueue);
    m_queueBUav = makeStructuredUav(m_queueB.get(), sizeof(ClusterDagQueueItem), kMaxQueue);
    m_argsAUav = makeStructuredUav(m_argsA.get(), 4u, kClusterDagQueueArgsUintCount);
    m_argsBUav = makeStructuredUav(m_argsB.get(), 4u, kClusterDagQueueArgsUintCount);
    m_occNodesUav = makeStructuredUav(m_occNodes.get(), sizeof(ClusterDagQueueItem), kMaxQueue);
    m_occArgsUav = makeStructuredUav(m_occArgs.get(), 4u, kClusterDagQueueArgsUintCount);
    m_visClustersUav = makeStructuredUav(m_visClusters.get(), sizeof(VisibleCluster), kMaxVisible);
    m_visDrawArgsUav =
        makeStructuredUav(m_visDrawArgs.get(), sizeof(rhi::command::DrawIndirectParameters), kMaxVisible);
    m_visCountsUav = makeStructuredUav(m_visCounts.get(), 4u, kClusterCullCountSlotCount);
    m_statsUav = makeStructuredUav(m_stats.get(), 4u, kClusterDagStatsCounterCount);
    m_swIdxUav = makeStructuredUav(m_swIdx.get(), 4u, kMaxVisible);
    m_swArgsUav = makeStructuredUav(m_swArgs.get(), 4u, kSwClusterIndirectArgsUintCount);
}

bool ClusterDagGpuRunner::isValid() const noexcept
{
    return m_clearPipe.isValid() && m_seedPipe.isValid() && m_traversePipe.isValid() && m_pointSampler.isValid() &&
           m_srcGrpBuf.isValid() && m_swArgs.isValid() && m_swArgsUav.isValid();
}

void ClusterDagGpuRunner::transition(
    rhi::resource::Buffer* const buf, rhi::sync::ResourceAccess& curState, const rhi::sync::ResourceAccess dstState
)
{
    const rhi::sync::TransitionInfo tr(buf, curState, dstState);
    rhi::command::getImmediateCommandList().transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&tr, 1u));
    curState = dstState;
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
    params.queueLimits[0] = kMaxQueue;
    params.queueLimits[1] = 1u;
    params.cullFlags[0] = desc.cullFlags;
    params.cullFlags[1] = 0u;   // Single-mip HZB.
    params.cullFlags[2] = kMaxVisible;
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

    if (!desc.isPass2FromOccluded)
    {
        transition(m_queueA.get(), m_stateQueueA, kUav);
        transition(m_argsA.get(), m_stateArgsA, kUav);
        transition(m_argsB.get(), m_stateArgsB, kUav);
        transition(m_visCounts.get(), m_stateVisCounts, kUav);
        transition(m_occArgs.get(), m_stateOccArgs, kUav);
        transition(m_stats.get(), m_stateStats, kUav);
        transition(m_swArgs.get(), m_stateSwArgs, kUav);

        cmdList.setComputePipelineState(m_seedPipe.get());
        rhi::shader::BatchedShaderParameters& sp = cmdList.getScratchShaderParameters();
        sp.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(params)), &params);
        sp.setShaderResourceViewParameter(1u, m_instSrv.get());
        sp.setUAVParameter(2u, m_queueAUav.get());
        sp.setUAVParameter(3u, m_argsAUav.get());
        sp.setUAVParameter(4u, m_argsBUav.get());
        sp.setUAVParameter(5u, m_visCountsUav.get());
        sp.setUAVParameter(6u, m_occArgsUav.get());
        sp.setUAVParameter(7u, m_statsUav.get());
        sp.setUAVParameter(8u, m_swArgsUav.get());
        cmdList.setBatchedShaderParameters(m_seedCS.get(), sp);
        cmdList.dispatchComputeShader(1u, 1u, 1u);
    }
    else
    {
        transition(m_visCounts.get(), m_stateVisCounts, kUav);
        transition(m_stats.get(), m_stateStats, kUav);
        transition(m_swArgs.get(), m_stateSwArgs, kUav);
    }

    // Ping-pong 4 BFS levels (the 32-group 4-wide BVH has depth 3: root -> 2 internal -> 8 leaves).
    for (gp::UInt32 step = 0u; step < 4u; ++step)
    {
        const bool fromOcc = desc.isPass2FromOccluded && (step == 0u);
        const bool aToB = (step % 2u) == 0u;

        rhi::resource::Buffer* const inQBuf = fromOcc ? m_occNodes.get() : (aToB ? m_queueA.get() : m_queueB.get());
        rhi::resource::Buffer* const inABuf = fromOcc ? m_occArgs.get() : (aToB ? m_argsA.get() : m_argsB.get());
        rhi::resource::Buffer* const outQBuf = aToB ? m_queueB.get() : m_queueA.get();
        rhi::resource::Buffer* const outABuf = aToB ? m_argsB.get() : m_argsA.get();

        rhi::sync::ResourceAccess& inQState = fromOcc ? m_stateOccNodes : (aToB ? m_stateQueueA : m_stateQueueB);
        rhi::sync::ResourceAccess& inAState = fromOcc ? m_stateOccArgs : (aToB ? m_stateArgsA : m_stateArgsB);
        rhi::sync::ResourceAccess& outQState = aToB ? m_stateQueueB : m_stateQueueA;
        rhi::sync::ResourceAccess& outAState = aToB ? m_stateArgsB : m_stateArgsA;

        rhi::view::ShaderResourceView* const inQSrv =
            fromOcc ? m_occNodesSrv.get() : (aToB ? m_queueASrv.get() : m_queueBSrv.get());
        rhi::view::ShaderResourceView* const inASrv =
            fromOcc ? m_occArgsSrv.get() : (aToB ? m_argsASrv.get() : m_argsBSrv.get());
        rhi::view::UnorderedAccessView* const outQUav = aToB ? m_queueBUav.get() : m_queueAUav.get();
        rhi::view::UnorderedAccessView* const outAUav = aToB ? m_argsBUav.get() : m_argsAUav.get();

        transition(outABuf, outAState, kUav);

        cmdList.setComputePipelineState(m_clearPipe.get());
        rhi::shader::BatchedShaderParameters& clp = cmdList.getScratchShaderParameters();
        clp.setUAVParameter(0u, outAUav);
        cmdList.setBatchedShaderParameters(m_clearCS.get(), clp);
        cmdList.dispatchComputeShader(1u, 1u, 1u);

        transition(inQBuf, inQState, kSrv);
        transition(inABuf, inAState, rhi::sync::ResourceAccess::IndirectArgs | kSrv);
        transition(outQBuf, outQState, kUav);
        transition(outABuf, outAState, kUav);
        transition(m_visClusters.get(), m_stateVisClusters, kUav);
        transition(m_swIdx.get(), m_stateSwIdx, kUav);
        transition(m_swArgs.get(), m_stateSwArgs, kUav);
        if (fromOcc)
        {
            transition(m_queueA.get(), m_stateQueueA, kUav);
            transition(m_argsA.get(), m_stateArgsA, kUav);
        }
        else
        {
            transition(m_occNodes.get(), m_stateOccNodes, kUav);
            transition(m_occArgs.get(), m_stateOccArgs, kUav);
        }

        cmdList.setComputePipelineState(m_traversePipe.get());
        rhi::shader::BatchedShaderParameters& tp = cmdList.getScratchShaderParameters();
        tp.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(params)), &params);
        tp.setShaderTexture(1u, desc.hzb);
        tp.setShaderSampler(2u, m_pointSampler.get());
        tp.setShaderResourceViewParameter(3u, inQSrv);
        tp.setShaderResourceViewParameter(4u, inASrv);
        tp.setShaderResourceViewParameter(5u, m_xformSrv.get());
        tp.setShaderResourceViewParameter(6u, m_nodeSrv.get());
        tp.setShaderResourceViewParameter(7u, m_groupSrv.get());
        tp.setShaderResourceViewParameter(8u, m_meshletSrv.get());
        tp.setShaderResourceViewParameter(9u, m_boundsSrv.get());
        tp.setShaderResourceViewParameter(10u, m_srcGrpSrv.get());
        tp.setUAVParameter(11u, outQUav);
        tp.setUAVParameter(12u, outAUav);
        tp.setUAVParameter(13u, fromOcc ? m_queueAUav.get() : m_occNodesUav.get());
        tp.setUAVParameter(14u, fromOcc ? m_argsAUav.get() : m_occArgsUav.get());
        tp.setUAVParameter(15u, m_visClustersUav.get());
        tp.setUAVParameter(16u, m_visDrawArgsUav.get());
        tp.setUAVParameter(17u, m_visCountsUav.get());
        tp.setUAVParameter(18u, m_statsUav.get());
        tp.setUAVParameter(19u, m_swIdxUav.get());
        tp.setUAVParameter(20u, m_swArgsUav.get());
        if (isStreaming)
        {
            tp.setShaderResourceViewParameter(22u, fixupSrv.get());
            tp.setShaderResourceViewParameter(23u, residencySrv.get());
            tp.setUAVParameter(24u, ringUav.get());
        }
        cmdList.setBatchedShaderParameters(m_traverseCS.get(), tp);
        cmdList.dispatchIndirectComputeShader(inABuf, 0u);
    }

    transition(m_visCounts.get(), m_stateVisCounts, rhi::sync::ResourceAccess::CopySrc);
    transition(m_visClusters.get(), m_stateVisClusters, rhi::sync::ResourceAccess::CopySrc);
    transition(m_stats.get(), m_stateStats, rhi::sync::ResourceAccess::CopySrc);
    transition(m_occArgs.get(), m_stateOccArgs, rhi::sync::ResourceAccess::CopySrc);
    transition(m_swArgs.get(), m_stateSwArgs, rhi::sync::ResourceAccess::CopySrc);
    cmdList.blockUntilGPUIdle(true);

    gp::UInt32 counts[kClusterCullCountSlotCount]{};
    readBack(m_visCounts.get(), counts, sizeof(counts));
    outResult.hwCount = counts[kClusterCullCountSlotVisible];
    readBack(m_stats.get(), &outResult.stats, sizeof(outResult.stats));

    gp::UInt32 occArgsRead[kClusterDagQueueArgsUintCount]{};
    readBack(m_occArgs.get(), occArgsRead, sizeof(occArgsRead));
    outResult.occludedNodes = occArgsRead[3u];

    gp::UInt32 swArgsRead[kSwClusterIndirectArgsUintCount]{};
    readBack(m_swArgs.get(), swArgsRead, sizeof(swArgsRead));
    outResult.swCount = swArgsRead[0u];
    EXPECT_EQ(swArgsRead[1u], 1u);
    EXPECT_EQ(swArgsRead[2u], 1u);

    outResult.visible.resize(outResult.stats.clustersSelected);
    if (!outResult.visible.isEmpty())
    {
        readBack(
            m_visClusters.get(),
            outResult.visible.data(),
            static_cast<gp::UInt32>(outResult.visible.size() * sizeof(VisibleCluster))
        );
    }
}

}   // namespace gp::renderer::tests
