// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Two-level GPU cluster culling (RND-804): expands visible instances from `InstanceCull` into individual meshlet
// clusters, rejects clusters via frustum, normal-cone backface, subpixel coverage, and Two-Pass Reverse-Z Hi-Z
// occlusion tests, and emits a compacted cluster draw list (`DrawIndirectArgs` + `VisibleCluster`) for
// `drawIndirectCount`.
//
// Dispatch modes (`uCullFlags.w`):
//   - Pass 1 (`cullPass == 0`):
//       Dispatched as `(maxInstanceCount, 1, 1)` with `[numthreads(64, 1, 1)]`.
//       Workgroup `groupId.x` expands visible instance `gVisibleInstanceArgs[groupId.x]` (guarded by
//       `gInstanceCounts[0]`) across its meshlet range `[firstMeshlet, firstMeshlet + meshletCount)`.
//       Surviving clusters emit to `gVisibleClusters` / `gClusterIndirectArgs` (count slot 0).
//       Clusters passing frustum + normal-cone + subpixel but occluded by previous-frame `gHZB` append to
//       `gPass1OccludedClusters` (`gPass1OccludedClusterCount[0]`).
//   - Pass 2 (`cullPass == 1`):
//       Dispatched as `(max(maxInstanceCount, ceil(maxOccludedClusters / 64)), 2, 1)`:
//       - `groupId.y == 0`: expands Pass-2-disoccluded instances from `gVisibleInstanceArgs` (bound to
//         `DisoccludedIndirectArgs`, guarded by `gInstanceCounts[kDisoccludedCountSlot]`) and tests all active stages
//         against current-frame `HZBPass1`.
//       - `groupId.y == 1`: re-tests Pass-1-occluded clusters `gPass1OccludedClusters[0 .. count - 1]` against
//         current-frame `HZBPass1` (frustum, normal-cone, and subpixel already passed in Pass 1).
//       Surviving Pass 2 clusters emit to BOTH `gClusterIndirectArgs` (count slot 0) and `gDisoccludedClusterArgs`
//       (count slot 1), guaranteeing zero popping on sudden disocclusion.

#include "/Engine/RenderCore/culling/CullingCommon.hlsli"
#include "/Engine/RenderCore/geometry/ClusterCommon.hlsli"
#include "/Engine/RenderCore/culling/DrawIndirectArgs.hlsli"
#include "/Engine/Shaders/private/deferred/DeferredCommon.hlsli"
#include "/Engine/Shaders/private/scene/GpuScene.hlsli"
#include "/Engine/Shaders/private/virtualgeometry/SwRasterArgs.hlsli"
#include "/Engine/Shaders/private/virtualgeometry/SwRasterClassify.hlsli"

static const uint kDisoccludedInstanceCountSlot = 1u + GP_SHADOW_CASCADE_COUNT;
static const uint kClusterCountSlotVisible = 0u;
static const uint kClusterCountSlotDisoccluded = 3u;

static const uint kCullFlagFrustum = 1u << 0u;
static const uint kCullFlagNormalCone = 1u << 1u;
static const uint kCullFlagHZB = 1u << 2u;
static const uint kCullFlagSubpixel = 1u << 3u;
static const uint kCullFlagSplitSwRaster = 1u << 4u;

static const uint kStatExpanded = 0u;
static const uint kStatFrustumCulled = 1u;
static const uint kStatConeCulled = 2u;
static const uint kStatHzbCulled = 3u;
static const uint kStatSubpixelCulled = 4u;
static const uint kStatVisibleClusters = 5u;
static const uint kStatVisibleTriangles = 6u;
static const uint kStatDisoccludedClusters = 7u;

struct OccludedClusterRecord
{
    uint instanceIndex;
    uint meshletIndex;
};

float4x4 uViewProj;          // Current unjittered view-projection.
float4x4 uHzbViewProj;       // Pass 1: previous unjittered VP; Pass 2: current unjittered VP.
float4 uFrustumPlanes[6];    // Inward-pointing unit Reverse-Z frustum planes.
float4 uCameraPosition;      // xyz: world-space camera position.
float4 uViewportSize;        // xy: render width/height in pixels, zw: HZB mip-0 width/height.
uint4 uCullFlags;            // x: enableMask, y: hzbMaxMip, z: maxVisibleClusters, w: cullPass (0/1).

[[vk::binding(1)]] Texture2D<float> gHZB;
[[vk::binding(2)]] SamplerState gPointClampSampler;
[[vk::binding(3)]] StructuredBuffer<DrawIndexedIndirectArgs> gVisibleInstanceArgs;
[[vk::binding(4)]] StructuredBuffer<uint> gInstanceCounts;
[[vk::binding(5)]] StructuredBuffer<SceneInstanceData> gInstanceData;
[[vk::binding(6)]] StructuredBuffer<PackedTransform3x4> gWorldFromLocal;
[[vk::binding(7)]] StructuredBuffer<Meshlet> gMeshlets;
[[vk::binding(8)]] StructuredBuffer<MeshletBounds> gMeshletBounds;
[[vk::binding(9)]] RWStructuredBuffer<VisibleCluster> gVisibleClusters;
[[vk::binding(10)]] RWStructuredBuffer<DrawIndirectArgs> gClusterIndirectArgs;
[[vk::binding(11)]] RWStructuredBuffer<DrawIndirectArgs> gDisoccludedClusterArgs;
[[vk::binding(12)]] RWStructuredBuffer<uint> gClusterIndirectCounts;
[[vk::binding(13)]] RWStructuredBuffer<OccludedClusterRecord> gPass1OccludedClusters;
[[vk::binding(14)]] RWStructuredBuffer<uint> gPass1OccludedClusterCount;
[[vk::binding(15)]] RWStructuredBuffer<uint> gClusterStats;
[[vk::binding(16)]] RWStructuredBuffer<uint> gSwClusterIndices;
[[vk::binding(17)]] RWStructuredBuffer<uint> gSwIndirectArgs;

/// Culling inputs of this dispatch, read from `$Globals` (`CullingCommon.hlsli`).
CullingViewParams getCullingView()
{
    CullingViewParams view = (CullingViewParams)0;
    view.viewProj = uViewProj;
    view.hzbViewProj = uHzbViewProj;
    view.frustumPlanes = uFrustumPlanes;
    view.cameraPosition = uCameraPosition.xyz;
    view.viewportSize = uViewportSize.xy;
    view.hzbSize = uViewportSize.zw;
    view.hzbMaxMip = float(uCullFlags.y);
    return view;
}

void computeWorldSphere(
    PackedTransform3x4 worldFromLocal,
    MeshletBounds bounds,
    out float3 outWorldCenter,
    out float outWorldRadius
)
{
    outWorldCenter = transformPoint(worldFromLocal, bounds.center);
    const float3 col0 = float3(worldFromLocal.rows[0].x, worldFromLocal.rows[1].x, worldFromLocal.rows[2].x);
    const float3 col1 = float3(worldFromLocal.rows[0].y, worldFromLocal.rows[1].y, worldFromLocal.rows[2].y);
    const float3 col2 = float3(worldFromLocal.rows[0].z, worldFromLocal.rows[1].z, worldFromLocal.rows[2].z);
    const float maxScale = max(length(col0), max(length(col1), length(col2)));
    outWorldRadius = bounds.radius * maxScale;
}

void emitVisibleCluster(
    uint instanceIndex,
    uint globalMeshletIndex,
    uint materialIndex,
    uint meshletFlags,
    uint triangleCount,
    bool isSwRaster,
    bool emitDisoccluded
)
{
    const uint maxClusters = uCullFlags.z;
    const bool splitSwOnly = ((uCullFlags.x & kCullFlagSplitSwRaster) != 0u) && isSwRaster;
    const uint packedFlags = meshletFlags | (isSwRaster ? GP_VISIBLE_CLUSTER_FLAG_SW_RASTER : 0u);

    uint outSlot = 0u;
    InterlockedAdd(gClusterStats[kStatVisibleClusters], 1u, outSlot);
    if (outSlot >= maxClusters)
    {
        return;
    }

    VisibleCluster vc;
    vc.instanceIndex = instanceIndex;
    vc.meshletIndex = globalMeshletIndex;
    vc.materialIndex = materialIndex;
    vc.flags = packedFlags;
    gVisibleClusters[outSlot] = vc;

    InterlockedAdd(gClusterStats[kStatVisibleTriangles], triangleCount);

    if (isSwRaster)
    {
        const uint swSlot = appendSwRasterCluster(gSwIndirectArgs, 0u, maxClusters);
        if (swSlot < maxClusters)
        {
            gSwClusterIndices[swSlot] = outSlot;
        }
    }

    if (!splitSwOnly)
    {
        uint hwSlot = 0u;
        InterlockedAdd(gClusterIndirectCounts[kClusterCountSlotVisible], 1u, hwSlot);
        if (hwSlot < maxClusters)
        {
            DrawIndirectArgs drawArgs;
            drawArgs.vertexCountPerInstance = triangleCount * 3u;
            drawArgs.instanceCount = 1u;
            drawArgs.startVertexLocation = 0u;
            drawArgs.startInstanceLocation = outSlot;
            gClusterIndirectArgs[hwSlot] = drawArgs;

            if (emitDisoccluded)
            {
                uint disoccSlot = 0u;
                InterlockedAdd(gClusterIndirectCounts[kClusterCountSlotDisoccluded], 1u, disoccSlot);
                if (disoccSlot < maxClusters)
                {
                    gDisoccludedClusterArgs[disoccSlot] = drawArgs;
                }
                InterlockedAdd(gClusterStats[kStatDisoccludedClusters], 1u);
            }
        }
    }
}

void testAndEmitCluster(
    uint instanceIndex,
    uint globalMeshletIndex,
    SceneInstanceData instance,
    PackedTransform3x4 worldFromLocal,
    bool isPass2
)
{
    const Meshlet m = gMeshlets[globalMeshletIndex];
    const uint triangleCount = getMeshletTriangleCount(m);
    if (triangleCount == 0u)
    {
        return;
    }

    const uint meshletFlags = getMeshletFlags(m);
    const MeshletBounds bounds = gMeshletBounds[globalMeshletIndex];

    InterlockedAdd(gClusterStats[kStatExpanded], 1u);

    float3 worldCenter;
    float worldRadius;
    computeWorldSphere(worldFromLocal, bounds, worldCenter, worldRadius);

    const uint enableMask = uCullFlags.x;
    // A deforming instance (payload local bounds) leaves its bind-pose cluster spheres: its instance bounds cull it.
    const bool isDeforming = (instance.payloadHeader.y & GP_INSTANCE_PAYLOAD_FLAG_LOCAL_BOUNDS) != 0u;
    const bool hasValidSphere = (worldRadius > 0.0f) && !isDeforming;

    if (hasValidSphere && (enableMask & kCullFlagFrustum) != 0u)
    {
        if (!isSphereInFrustum(getCullingView(), worldCenter, worldRadius))
        {
            InterlockedAdd(gClusterStats[kStatFrustumCulled], 1u);
            return;
        }
    }

    if (hasValidSphere && (enableMask & kCullFlagNormalCone) != 0u &&
        (meshletFlags & GP_MESHLET_FLAG_DOUBLE_SIDED) == 0u)
    {
        if (isConeBackfacing(getCullingView(), worldFromLocal, worldCenter, worldRadius, bounds.coneAxis, bounds.coneCutoff))
        {
            InterlockedAdd(gClusterStats[kStatConeCulled], 1u);
            return;
        }
    }

    if (hasValidSphere && (enableMask & kCullFlagSubpixel) != 0u)
    {
        if (isSphereSubpixel(getCullingView(), worldCenter, worldRadius))
        {
            InterlockedAdd(gClusterStats[kStatSubpixelCulled], 1u);
            return;
        }
    }

    if (hasValidSphere && (enableMask & kCullFlagHZB) != 0u)
    {
        const float radiusScale = isPass2 ? 1.01f : 1.05f;
        if (isSphereOccludedByHZB(getCullingView(), gHZB, gPointClampSampler, worldCenter, worldRadius * radiusScale))
        {
            InterlockedAdd(gClusterStats[kStatHzbCulled], 1u);
            if (!isPass2)
            {
                uint occludedSlot = 0u;
                InterlockedAdd(gPass1OccludedClusterCount[0u], 1u, occludedSlot);
                if (occludedSlot < uCullFlags.z)
                {
                    OccludedClusterRecord rec;
                    rec.instanceIndex = instanceIndex;
                    rec.meshletIndex = globalMeshletIndex;
                    gPass1OccludedClusters[occludedSlot] = rec;
                }
            }
            return;
        }
    }

    const uint lodBits = ((instance.flags >> 8u) & 0xFu) << 20u;
    const bool isSwRaster =
        hasValidSphere &&
        isClusterSwRasterCandidate(uViewProj, uViewportSize.xy, worldCenter, worldRadius, triangleCount, meshletFlags);
    emitVisibleCluster(
        instanceIndex, globalMeshletIndex, instance.materialIndex, meshletFlags | lodBits, triangleCount, isSwRaster, isPass2
    );
}

[numthreads(64, 1, 1)]
void mainCS(uint3 groupId : SV_GroupID, uint3 gtid : SV_GroupThreadID, uint3 dtid : SV_DispatchThreadID)
{
    const bool isPass2 = (uCullFlags.w != 0u);

    if (isPass2 && groupId.y == 1u)
    {
        // Pass 2B: re-test Pass-1-occluded clusters against current-frame HZBPass1.
        const uint occludedCount = gPass1OccludedClusterCount[0u];
        const uint idx = dtid.x;
        if (idx >= occludedCount)
        {
            return;
        }

        const OccludedClusterRecord rec = gPass1OccludedClusters[idx];
        const SceneInstanceData instance = gInstanceData[rec.instanceIndex];
        const PackedTransform3x4 worldFromLocal = gWorldFromLocal[rec.instanceIndex];
        const Meshlet m = gMeshlets[rec.meshletIndex];
        const uint triangleCount = getMeshletTriangleCount(m);
        if (triangleCount == 0u)
        {
            return;
        }

        const MeshletBounds bounds = gMeshletBounds[rec.meshletIndex];
        float3 worldCenter;
        float worldRadius;
        computeWorldSphere(worldFromLocal, bounds, worldCenter, worldRadius);

        const bool hzbEnabled = ((uCullFlags.x & kCullFlagHZB) != 0u) && (worldRadius > 0.0f);
        if (hzbEnabled && isSphereOccludedByHZB(getCullingView(), gHZB, gPointClampSampler, worldCenter, worldRadius * 1.01f))
        {
            InterlockedAdd(gClusterStats[kStatHzbCulled], 1u);
            return;
        }

        const uint meshletFlags = getMeshletFlags(m);
        const uint lodBits = ((instance.flags >> 8u) & 0xFu) << 20u;
        const bool isSwRaster =
            (worldRadius > 0.0f) &&
            isClusterSwRasterCandidate(uViewProj, uViewportSize.xy, worldCenter, worldRadius, triangleCount, meshletFlags);
        emitVisibleCluster(
            rec.instanceIndex,
            rec.meshletIndex,
            instance.materialIndex,
            meshletFlags | lodBits,
            triangleCount,
            isSwRaster,
            true
        );
        return;
    }

    // Pass 1 (groupId.y == 0) or Pass 2A (disoccluded instances, groupId.y == 0):
    // 1 workgroup per visible instance, striding across its meshlet range.
    const uint instanceCountSlot = isPass2 ? kDisoccludedInstanceCountSlot : 0u;
    const uint visibleInstanceCount = gInstanceCounts[instanceCountSlot];
    const uint visibleSlot = groupId.x;
    if (visibleSlot >= visibleInstanceCount)
    {
        return;
    }

    const uint instanceIndex = gVisibleInstanceArgs[visibleSlot].startInstanceLocation;
    const SceneInstanceData instance = gInstanceData[instanceIndex];
    const uint firstMeshlet = instance.meshletRange.x;
    const uint meshletCount = instance.meshletRange.y;
    if (meshletCount == 0u)
    {
        return;
    }

    const PackedTransform3x4 worldFromLocal = gWorldFromLocal[instanceIndex];
    for (uint localM = gtid.x; localM < meshletCount; localM += 64u)
    {
        testAndEmitCluster(instanceIndex, firstMeshlet + localM, instance, worldFromLocal, isPass2);
    }
}
