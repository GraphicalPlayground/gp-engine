// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Scalable GPU Light Tree, Vose Alias Table & Emissive Geometry Table (RND-1401):
//   - Mirrors `LightTree.hpp` and `GpuLight.hpp` byte-for-byte (std430).
//   - Provides:
//     * `sampleLightAliasTable(...)`: O(1) unbiased discrete emitter draw with exact PMF.
//     * `sampleLightCdfBinarySearch(...)`: O(log N) unbiased draw from a GPU-built normalized CDF.
//     * `sampleLightTreeHierarchical(...)`: spatially-aware BVH Light Tree traversal with exact path PMF.
//     * `sampleEmissiveTrianglePoint(...)`: uniform area sampling over an `EmissiveTriangle`.

#ifndef GP_LIGHT_TREE_HLSLI
#define GP_LIGHT_TREE_HLSLI

static const uint kLightTypeDirectional = 0u;
static const uint kLightTypePoint       = 1u;
static const uint kLightTypeSpot        = 2u;
static const uint kLightTypeArea        = 3u;

static const uint kLightEmitterEmissiveBit = 0x80000000u;
static const uint kLightEmitterIndexMask   = 0x7FFFFFFFu;

/// Analytic GPU light (64 bytes, mirrors `gp::renderer::GpuLight`).
struct GpuLight
{
    float3 position;
    float  range;
    float3 direction;
    float  spotCosOuter;
    float3 color;
    float  spotCosInner;
    uint   type;
    uint   shadowIndex;
    uint   flags;
    uint   reserved;
};

/// World-space emissive triangle (64 bytes, mirrors `gp::renderer::EmissiveTriangle`).
struct EmissiveTriangle
{
    float3 v0;
    float  area;
    float3 v1;
    uint   instanceId;
    float3 v2;
    uint   primitiveId;
    float3 radiance;
    float  power;
};

/// Vose Alias Table entry (16 bytes, mirrors `gp::renderer::LightAliasEntry`).
struct LightAliasEntry
{
    float threshold;
    uint  aliasIndex;
    float pdf;
    uint  lightKindAndIndex;
};

/// Binary Light Tree BVH node (64 bytes, mirrors `gp::renderer::LightTreeNode`).
struct LightTreeNode
{
    float3 boundsMin;
    float  totalPower;
    float3 boundsMax;
    uint   leftOrFirstEmitter;
    float3 coneAxis;
    float  coneCosThetaO;
    uint   rightOrEmitterCount;
    uint   isLeaf;
    float  coneCosThetaE;
    uint   pad;
};

/// Light table header metadata (32 bytes, mirrors `gp::renderer::LightTableHeader`).
struct LightTableHeader
{
    uint  analyticLightCount;
    uint  emissiveTriangleCount;
    uint  totalEmitterCount;
    uint  lightTreeNodeCount;
    float totalAnalyticPower;
    float totalEmissivePower;
    float totalPower;
    float invTotalPower;
};

/// Sampled emitter handle & exact discrete probability mass `pdf`.
struct LightSample
{
    uint  isEmissive;
    uint  emitterIndex;
    uint  globalIndex;
    float pdf;
};

/// Draws one emitter in O(1) from Vose's Alias Table with exact unbiased discrete `pdf`.
LightSample sampleLightAliasTable(StructuredBuffer<LightAliasEntry> aliasTable, uint emitterCount, float u)
{
    LightSample s;
    s.isEmissive = 0u;
    s.emitterIndex = 0u;
    s.globalIndex = 0u;
    s.pdf = 0.0f;
    if (emitterCount == 0u)
    {
        return s;
    }

    const float clampedU = clamp(u, 0.0f, 0.99999994f);
    const float scaled = clampedU * float(emitterCount);
    const uint bin = min(uint(scaled), emitterCount - 1u);
    const float frac = scaled - float(bin);

    const LightAliasEntry e = aliasTable[bin];
    const uint chosen = (frac < e.threshold) ? bin : e.aliasIndex;
    const LightAliasEntry ce = aliasTable[chosen];

    s.globalIndex = chosen;
    s.isEmissive = ((ce.lightKindAndIndex & kLightEmitterEmissiveBit) != 0u) ? 1u : 0u;
    s.emitterIndex = ce.lightKindAndIndex & kLightEmitterIndexMask;
    s.pdf = ce.pdf;
    return s;
}

/// Draws one emitter in O(log N) via binary search on a normalized GPU-built CDF `[0, 1]`.
void sampleLightCdfBinarySearch(
    StructuredBuffer<float> cdf,
    uint emitterCount,
    float u,
    out uint outGlobalIndex,
    out float outPdf
)
{
    outGlobalIndex = 0u;
    outPdf = 0.0f;
    if (emitterCount == 0u)
    {
        return;
    }

    const float target = clamp(u, 0.0f, 0.99999994f);
    uint lo = 0u;
    uint hi = emitterCount - 1u;
    while (lo < hi)
    {
        const uint mid = (lo + hi) >> 1u;
        if (cdf[mid] <= target)
        {
            lo = mid + 1u;
        }
        else
        {
            hi = mid;
        }
    }

    outGlobalIndex = lo;
    const float prev = (lo > 0u) ? cdf[lo - 1u] : 0.0f;
    outPdf = max(cdf[lo] - prev, 0.0f);
}

/// Evaluates spatial importance of a Light Tree BVH node for a shading point `shadingPos`.
float evaluateLightTreeNodeImportance(LightTreeNode node, float3 shadingPos)
{
    if (node.totalPower <= 0.0f)
    {
        return 0.0f;
    }
    const float3 center = 0.5f * (node.boundsMin + node.boundsMax);
    const float3 extent = 0.5f * (node.boundsMax - node.boundsMin);
    const float3 d = center - shadingPos;
    const float radiusSq = dot(extent, extent);
    const float distSq = max(dot(d, d), max(radiusSq, 1.0f));
    return node.totalPower / distSq;
}

/// Traverses the binary Light Tree BVH from root (0) to a leaf emitter with exact accumulated `pdf`.
LightSample sampleLightTreeHierarchical(
    StructuredBuffer<LightTreeNode> nodes,
    uint analyticLightCount,
    float3 shadingPos,
    float u
)
{
    LightSample s;
    s.isEmissive = 0u;
    s.emitterIndex = 0u;
    s.globalIndex = 0u;
    s.pdf = 0.0f;

    uint nodeIdx = 0u;
    float pmf = 1.0f;
    float xi = clamp(u, 0.0f, 0.99999994f);

    [loop]
    while (nodes[nodeIdx].isLeaf == 0u)
    {
        const LightTreeNode n = nodes[nodeIdx];
        const uint leftIdx = n.leftOrFirstEmitter;
        const uint rightIdx = n.rightOrEmitterCount;

        const float impL = evaluateLightTreeNodeImportance(nodes[leftIdx], shadingPos);
        const float impR = evaluateLightTreeNodeImportance(nodes[rightIdx], shadingPos);
        const float sum = impL + impR;
        const float pLeft = (sum > 0.0f) ? (impL / sum) : 0.5f;

        if (xi < pLeft)
        {
            pmf *= pLeft;
            xi = (pLeft > 0.0f) ? (xi / pLeft) : 0.0f;
            nodeIdx = leftIdx;
        }
        else
        {
            const float pRight = 1.0f - pLeft;
            pmf *= pRight;
            xi = (pRight > 0.0f) ? ((xi - pLeft) / pRight) : 0.0f;
            nodeIdx = rightIdx;
        }
    }

    const uint globalIdx = nodes[nodeIdx].leftOrFirstEmitter;
    s.globalIndex = globalIdx;
    s.isEmissive = (globalIdx >= analyticLightCount) ? 1u : 0u;
    s.emitterIndex = (s.isEmissive != 0u) ? (globalIdx - analyticLightCount) : globalIdx;
    s.pdf = pmf;
    return s;
}

/// Uniformly samples a point on an `EmissiveTriangle`, returning world position, geometric normal, and `areaPdf = 1/area`.
void sampleEmissiveTrianglePoint(
    EmissiveTriangle tri,
    float2 u,
    out float3 outPosition,
    out float3 outNormal,
    out float outAreaPdf
)
{
    const float su0 = sqrt(saturate(u.x));
    const float b0 = 1.0f - su0;
    const float b1 = saturate(u.y) * su0;
    const float b2 = max(0.0f, 1.0f - b0 - b1);

    outPosition = b0 * tri.v0 + b1 * tri.v1 + b2 * tri.v2;
    const float3 n = cross(tri.v1 - tri.v0, tri.v2 - tri.v0);
    const float lenSq = dot(n, n);
    outNormal = (lenSq > 1e-12f) ? (n * rsqrt(lenSq)) : float3(0.0f, 1.0f, 0.0f);
    outAreaPdf = (tri.area > 1e-12f) ? rcp(tri.area) : 0.0f;
}

#endif // GP_LIGHT_TREE_HLSLI
