// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "lighting/LightTree.hpp"
#include "commands/CommandListImmediate.hpp"
#include "maths/base/Arithmetic.hpp"
#include "memory/Memory.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "scene/RenderScene.hpp"
#include <algorithm>
#include <cmath>

namespace gp::renderer
{

namespace
{

constexpr Float32 kPi = 3.14159265358979323846f;

[[nodiscard]] Float32 evaluateNodeImportance(const LightTreeNode& node, const Float32 pos[3]) noexcept
{
    if (node.totalPower <= 0.0f)
    {
        return 0.0f;
    }
    const Float32 cx = 0.5f * (node.boundsMin[0] + node.boundsMax[0]);
    const Float32 cy = 0.5f * (node.boundsMin[1] + node.boundsMax[1]);
    const Float32 cz = 0.5f * (node.boundsMin[2] + node.boundsMax[2]);
    const Float32 dx = cx - pos[0];
    const Float32 dy = cy - pos[1];
    const Float32 dz = cz - pos[2];
    const Float32 ex = 0.5f * (node.boundsMax[0] - node.boundsMin[0]);
    const Float32 ey = 0.5f * (node.boundsMax[1] - node.boundsMin[1]);
    const Float32 ez = 0.5f * (node.boundsMax[2] - node.boundsMin[2]);
    const Float32 radiusSq = ex * ex + ey * ey + ez * ez;
    const Float32 distSq = gp::math::max(dx * dx + dy * dy + dz * dz, gp::math::max(radiusSq, 1.0f));
    return node.totalPower / distSq;
}

template <typename InType>
[[nodiscard]] bool uploadStructuredBufferInPlace(
    rhi::resource::BufferRef& ioBuf,
    const char* const name,
    const gp::Vector<InType>& data,
    rhi::command::CommandListImmediate& cmdList,
    const rhi::resource::BufferUsageFlags extraFlags = rhi::resource::BufferUsageFlags::None
) noexcept
{
    const UInt32 count = data.isEmpty() ? 1u : static_cast<UInt32>(data.size());
    const UInt32 byteSize = count * static_cast<UInt32>(sizeof(InType));

    // Reuse existing GPU buffer in-place when capacity is sufficient (avoids 6 Vulkan allocations/frame on moving
    // lights).
    if (!ioBuf.isValid() || ioBuf->getSize() < byteSize)
    {
        rhi::resource::BufferCreateDesc desc =
            rhi::resource::BufferCreateDesc::createStructured(name, byteSize, static_cast<UInt32>(sizeof(InType)));
        desc.usage |= rhi::resource::BufferUsageFlags::KeepCPUAccessible | extraFlags;
        desc.initialState = rhi::sync::ResourceAccess::SRVCompute;
        ioBuf = cmdList.createBuffer(desc);
        if (!ioBuf.isValid())
        {
            return false;
        }
    }

    void* const dst = cmdList.lockBuffer(ioBuf.get(), 0u, byteSize, rhi::resource::ResourceLockMode::WriteOnly);
    if (dst != nullptr)
    {
        if (!data.isEmpty())
        {
            gp::memory::copyMemory(dst, data.data(), data.size() * sizeof(InType));
        }
        else
        {
            gp::memory::setMemory(dst, 0, byteSize);
        }
        cmdList.unlockBuffer(ioBuf.get());
    }
    return true;
}

}   // namespace

Float32 computeLightLuminance(const Float32 rgb[3]) noexcept
{
    const Float32 lum = 0.2126f * rgb[0] + 0.7152f * rgb[1] + 0.0722f * rgb[2];
    return (lum > 0.0f) ? lum : 0.0f;
}

Float32 computeAnalyticLightPower(const GpuLight& light) noexcept
{
    const Float32 lum = computeLightLuminance(light.color);
    if (lum <= 0.0f)
    {
        return 0.0f;
    }
    switch (light.type)
    {
    case GpuLightType::Directional:
        return kPi * lum;
    case GpuLightType::Point:
        return 4.0f * kPi * lum;
    case GpuLightType::Spot:
    {
        const Float32 solidAngle = 2.0f * kPi * gp::math::max(1.0f - light.spotCosOuter, 1e-4f);
        return solidAngle * lum;
    }
    case GpuLightType::Area:
    {
        const Float32 area = gp::math::max(light.range, 1e-3f) * gp::math::max(light.spotCosOuter, 1e-3f);
        return kPi * area * lum;
    }
    default:
        return lum;
    }
}

EmissiveTriangle makeEmissiveTriangle(
    const Float32 v0[3],
    const Float32 v1[3],
    const Float32 v2[3],
    const Float32 radiance[3],
    const UInt32 instanceId,
    const UInt32 primitiveId
) noexcept
{
    EmissiveTriangle tri{};
    gp::memory::copyMemory(tri.v0, v0, sizeof(tri.v0));
    gp::memory::copyMemory(tri.v1, v1, sizeof(tri.v1));
    gp::memory::copyMemory(tri.v2, v2, sizeof(tri.v2));
    gp::memory::copyMemory(tri.radiance, radiance, sizeof(tri.radiance));
    tri.instanceId = instanceId;
    tri.primitiveId = primitiveId;

    const Float32 e1[3] = { v1[0] - v0[0], v1[1] - v0[1], v1[2] - v0[2] };
    const Float32 e2[3] = { v2[0] - v0[0], v2[1] - v0[1], v2[2] - v0[2] };
    const Float32 cx = e1[1] * e2[2] - e1[2] * e2[1];
    const Float32 cy = e1[2] * e2[0] - e1[0] * e2[2];
    const Float32 cz = e1[0] * e2[1] - e1[1] * e2[0];
    tri.area = 0.5f * gp::math::sqrt(cx * cx + cy * cy + cz * cz);
    tri.power = kPi * tri.area * computeLightLuminance(radiance);
    return tri;
}

LightTreeManager::~LightTreeManager() noexcept
{
    releaseGpuBuffers();
}

void LightTreeManager::clear() noexcept
{
    m_header = {};
    m_analyticLights.clear();
    m_emissiveTriangles.clear();
    m_weights.clear();
    m_aliasTable.clear();
    m_cdf.clear();
    m_treeNodes.clear();
}

void LightTreeManager::releaseGpuBuffers() noexcept
{
    m_analyticLightsBuf.reset();
    m_emissiveTrianglesBuf.reset();
    m_weightsBuf.reset();
    m_aliasTableBuf.reset();
    m_cdfBuf.reset();
    m_treeNodesBuf.reset();
}

void LightTreeManager::addAnalyticLightsFromScene(const RenderScene& scene) noexcept
{
    const gp::ConstVectorView<GpuLight> lights = scene.getLights();
    m_analyticLights.reserve(m_analyticLights.size() + lights.size());
    for (const GpuLight& light: lights)
    {
        m_analyticLights.pushBack(light);
    }
}

void LightTreeManager::addAnalyticLight(const GpuLight& light) noexcept
{
    m_analyticLights.pushBack(light);
}

void LightTreeManager::addEmissiveTriangle(const EmissiveTriangle& tri) noexcept
{
    if (tri.power > 0.0f)
    {
        m_emissiveTriangles.pushBack(tri);
    }
}

bool LightTreeManager::build() noexcept
{
    m_header = {};
    m_header.analyticLightCount = static_cast<UInt32>(m_analyticLights.size());
    m_header.emissiveTriangleCount = static_cast<UInt32>(m_emissiveTriangles.size());
    m_header.totalEmitterCount = m_header.analyticLightCount + m_header.emissiveTriangleCount;

    m_weights.clear();
    m_aliasTable.clear();
    m_cdf.clear();
    m_treeNodes.clear();

    if (m_header.totalEmitterCount == 0u)
    {
        return true;
    }

    m_weights.reserve(m_header.totalEmitterCount);
    gp::Vector<BuildEmitter> buildEmitters;
    buildEmitters.reserve(m_header.totalEmitterCount);

    Float64 totalAnalytic = 0.0;
    for (UInt32 i = 0u; i < m_header.analyticLightCount; ++i)
    {
        const GpuLight& l = m_analyticLights[i];
        const Float32 w = computeAnalyticLightPower(l);
        m_weights.pushBack(w);
        totalAnalytic += static_cast<Float64>(w);

        BuildEmitter be{};
        be.power = w;
        be.globalIndex = i;
        const Float32 r = (l.type == GpuLightType::Directional) ? 1.0f : gp::math::max(l.range, 0.25f);
        for (UInt32 a = 0u; a < 3u; ++a)
        {
            be.centroid[a] = l.position[a];
            be.boundsMin[a] = l.position[a] - r;
            be.boundsMax[a] = l.position[a] + r;
        }
        buildEmitters.pushBack(be);
    }

    Float64 totalEmissive = 0.0;
    for (UInt32 i = 0u; i < m_header.emissiveTriangleCount; ++i)
    {
        const EmissiveTriangle& t = m_emissiveTriangles[i];
        const Float32 w = (t.power > 0.0f) ? t.power : 0.0f;
        m_weights.pushBack(w);
        totalEmissive += static_cast<Float64>(w);

        BuildEmitter be{};
        be.power = w;
        be.globalIndex = m_header.analyticLightCount + i;
        for (UInt32 a = 0u; a < 3u; ++a)
        {
            be.boundsMin[a] = gp::math::min(t.v0[a], gp::math::min(t.v1[a], t.v2[a]));
            be.boundsMax[a] = gp::math::max(t.v0[a], gp::math::max(t.v1[a], t.v2[a]));
            be.centroid[a] = (t.v0[a] + t.v1[a] + t.v2[a]) * (1.0f / 3.0f);
        }
        buildEmitters.pushBack(be);
    }

    m_header.totalAnalyticPower = static_cast<Float32>(totalAnalytic);
    m_header.totalEmissivePower = static_cast<Float32>(totalEmissive);
    m_header.totalPower = static_cast<Float32>(totalAnalytic + totalEmissive);
    m_header.invTotalPower = (m_header.totalPower > 0.0f) ? (1.0f / m_header.totalPower) : 0.0f;

    buildAliasTableAndCdf();

    // Build binary BVH Light Tree over all emitters.
    m_treeNodes.reserve(static_cast<USize>(m_header.totalEmitterCount) * 2u);
    m_treeNodes.pushBack(LightTreeNode{});
    buildTreeRecursive(buildEmitters, 0u, m_header.totalEmitterCount, 0u);
    m_header.lightTreeNodeCount = static_cast<UInt32>(m_treeNodes.size());
    return true;
}

void LightTreeManager::buildAliasTableAndCdf() noexcept
{
    const UInt32 n = m_header.totalEmitterCount;
    m_aliasTable.resize(n);
    m_cdf.resize(n);

    const Float64 invTotal = (m_header.totalPower > 0.0f) ? (1.0 / static_cast<Float64>(m_header.totalPower)) : 0.0;
    const Float64 uniformFallback = 1.0 / static_cast<Float64>(n);

    gp::Vector<Float64> scaled(n);
    gp::Vector<UInt32> smallStack;
    gp::Vector<UInt32> largeStack;
    smallStack.reserve(n);
    largeStack.reserve(n);

    Float64 runningCdf = 0.0;
    for (UInt32 i = 0u; i < n; ++i)
    {
        const Float64 pdf = (invTotal > 0.0) ? (static_cast<Float64>(m_weights[i]) * invTotal) : uniformFallback;
        runningCdf += pdf;
        m_cdf[i] = static_cast<Float32>(runningCdf);

        LightAliasEntry& entry = m_aliasTable[i];
        entry.pdf = static_cast<Float32>(pdf);
        entry.threshold = 1.0f;
        entry.aliasIndex = i;
        if (i < m_header.analyticLightCount)
        {
            entry.lightKindAndIndex = i;
        }
        else
        {
            entry.lightKindAndIndex = kLightEmitterEmissiveBit | (i - m_header.analyticLightCount);
        }

        const Float64 p = pdf * static_cast<Float64>(n);
        scaled[i] = p;
        if (p < 1.0)
        {
            smallStack.pushBack(i);
        }
        else
        {
            largeStack.pushBack(i);
        }
    }
    m_cdf[n - 1u] = 1.0f;

    while (!smallStack.isEmpty() && !largeStack.isEmpty())
    {
        const UInt32 s = smallStack.back();
        smallStack.popBack();
        const UInt32 l = largeStack.back();
        largeStack.popBack();

        m_aliasTable[s].threshold = static_cast<Float32>(scaled[s]);
        m_aliasTable[s].aliasIndex = l;

        scaled[l] = (scaled[l] + scaled[s]) - 1.0;
        if (scaled[l] < 1.0)
        {
            smallStack.pushBack(l);
        }
        else
        {
            largeStack.pushBack(l);
        }
    }
    for (const UInt32 l: largeStack)
    {
        m_aliasTable[l].threshold = 1.0f;
        m_aliasTable[l].aliasIndex = l;
    }
    for (const UInt32 s: smallStack)
    {
        m_aliasTable[s].threshold = 1.0f;
        m_aliasTable[s].aliasIndex = s;
    }
}

void LightTreeManager::buildTreeRecursive(
    gp::Vector<BuildEmitter>& emitters, const UInt32 start, const UInt32 end, const UInt32 nodeIdx
) noexcept
{
    LightTreeNode node{};
    node.boundsMin[0] = node.boundsMin[1] = node.boundsMin[2] = 1e30f;
    node.boundsMax[0] = node.boundsMax[1] = node.boundsMax[2] = -1e30f;

    Float32 centroidMin[3] = { 1e30f, 1e30f, 1e30f };
    Float32 centroidMax[3] = { -1e30f, -1e30f, -1e30f };
    Float64 powerSum = 0.0;

    for (UInt32 i = start; i < end; ++i)
    {
        const BuildEmitter& e = emitters[i];
        powerSum += static_cast<Float64>(e.power);
        for (UInt32 a = 0u; a < 3u; ++a)
        {
            node.boundsMin[a] = gp::math::min(node.boundsMin[a], e.boundsMin[a]);
            node.boundsMax[a] = gp::math::max(node.boundsMax[a], e.boundsMax[a]);
            centroidMin[a] = gp::math::min(centroidMin[a], e.centroid[a]);
            centroidMax[a] = gp::math::max(centroidMax[a], e.centroid[a]);
        }
    }
    node.totalPower = static_cast<Float32>(powerSum);

    const UInt32 count = end - start;
    if (count == 1u)
    {
        node.isLeaf = 1u;
        node.leftOrFirstEmitter = emitters[start].globalIndex;
        node.rightOrEmitterCount = 1u;
        m_treeNodes[nodeIdx] = node;
        return;
    }

    // Partition along the longest centroid AABB axis.
    UInt32 splitAxis = 0u;
    Float32 maxSpan = centroidMax[0] - centroidMin[0];
    for (UInt32 a = 1u; a < 3u; ++a)
    {
        const Float32 span = centroidMax[a] - centroidMin[a];
        if (span > maxSpan)
        {
            maxSpan = span;
            splitAxis = a;
        }
    }

    const UInt32 mid = start + count / 2u;
    std::nth_element(
        emitters.data() + start,
        emitters.data() + mid,
        emitters.data() + end,
        [splitAxis](const BuildEmitter& a, const BuildEmitter& b) noexcept -> bool
    {
        return a.centroid[splitAxis] < b.centroid[splitAxis];
    }
    );

    const UInt32 leftIdx = static_cast<UInt32>(m_treeNodes.size());
    m_treeNodes.pushBack(LightTreeNode{});
    const UInt32 rightIdx = static_cast<UInt32>(m_treeNodes.size());
    m_treeNodes.pushBack(LightTreeNode{});

    node.isLeaf = 0u;
    node.leftOrFirstEmitter = leftIdx;
    node.rightOrEmitterCount = rightIdx;
    m_treeNodes[nodeIdx] = node;

    buildTreeRecursive(emitters, start, mid, leftIdx);
    buildTreeRecursive(emitters, mid, end, rightIdx);
}

bool LightTreeManager::syncToGpu(rhi::command::CommandListImmediate& cmdList) noexcept
{
    const bool ok0 =
        uploadStructuredBufferInPlace(m_analyticLightsBuf, "LightTree.AnalyticLights", m_analyticLights, cmdList);
    const bool ok1 = uploadStructuredBufferInPlace(
        m_emissiveTrianglesBuf, "LightTree.EmissiveTriangles", m_emissiveTriangles, cmdList
    );
    const bool ok2 = uploadStructuredBufferInPlace(m_weightsBuf, "LightTree.Weights", m_weights, cmdList);
    const bool ok3 = uploadStructuredBufferInPlace(m_aliasTableBuf, "LightTree.AliasTable", m_aliasTable, cmdList);
    const bool ok4 = uploadStructuredBufferInPlace(
        m_cdfBuf, "LightTree.Cdf", m_cdf, cmdList, rhi::resource::BufferUsageFlags::UnorderedAccess
    );
    const bool ok5 = uploadStructuredBufferInPlace(m_treeNodesBuf, "LightTree.Nodes", m_treeNodes, cmdList);

    return ok0 && ok1 && ok2 && ok3 && ok4 && ok5;
}

LightSampleResult LightTreeManager::sampleAliasTable(const Float32 u) const noexcept
{
    LightSampleResult out{};
    const UInt32 n = m_header.totalEmitterCount;
    if (n == 0u || m_aliasTable.isEmpty())
    {
        return out;
    }

    const Float32 clampedU = gp::math::clamp(u, 0.0f, 0.99999994f);
    const Float32 scaled = clampedU * static_cast<Float32>(n);
    const UInt32 bin = gp::math::min(static_cast<UInt32>(scaled), n - 1u);
    const Float32 frac = scaled - static_cast<Float32>(bin);

    const LightAliasEntry& entry = m_aliasTable[bin];
    const UInt32 chosen = (frac < entry.threshold) ? bin : entry.aliasIndex;
    const LightAliasEntry& chosenEntry = m_aliasTable[chosen];

    out.globalIndex = chosen;
    out.isEmissive = (chosenEntry.lightKindAndIndex & kLightEmitterEmissiveBit) != 0u;
    out.emitterIndex = chosenEntry.lightKindAndIndex & kLightEmitterIndexMask;
    out.pdf = chosenEntry.pdf;
    return out;
}

LightSampleResult LightTreeManager::sampleLightTree(const Float32 shadingPos[3], Float32 u) const noexcept
{
    LightSampleResult out{};
    if (m_treeNodes.isEmpty())
    {
        return out;
    }

    UInt32 nodeIdx = 0u;
    Float32 pmf = 1.0f;
    Float32 xi = gp::math::clamp(u, 0.0f, 0.99999994f);

    while (m_treeNodes[nodeIdx].isLeaf == 0u)
    {
        const LightTreeNode& node = m_treeNodes[nodeIdx];
        const UInt32 leftIdx = node.leftOrFirstEmitter;
        const UInt32 rightIdx = node.rightOrEmitterCount;

        const Float32 impL = evaluateNodeImportance(m_treeNodes[leftIdx], shadingPos);
        const Float32 impR = evaluateNodeImportance(m_treeNodes[rightIdx], shadingPos);
        const Float32 sum = impL + impR;
        const Float32 pLeft = (sum > 0.0f) ? (impL / sum) : 0.5f;

        if (xi < pLeft)
        {
            pmf *= pLeft;
            xi = (pLeft > 0.0f) ? (xi / pLeft) : 0.0f;
            nodeIdx = leftIdx;
        }
        else
        {
            const Float32 pRight = 1.0f - pLeft;
            pmf *= pRight;
            xi = (pRight > 0.0f) ? ((xi - pLeft) / pRight) : 0.0f;
            nodeIdx = rightIdx;
        }
    }

    const UInt32 globalIdx = m_treeNodes[nodeIdx].leftOrFirstEmitter;
    out.globalIndex = globalIdx;
    out.isEmissive = (globalIdx >= m_header.analyticLightCount);
    out.emitterIndex = out.isEmissive ? (globalIdx - m_header.analyticLightCount) : globalIdx;
    out.pdf = pmf;
    return out;
}

}   // namespace gp::renderer
