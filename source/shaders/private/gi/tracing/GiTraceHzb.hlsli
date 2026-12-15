// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#ifndef GP_GI_TRACE_HZB_HLSLI
#define GP_GI_TRACE_HZB_HLSLI

#include "/Engine/RenderCore/scene/ScreenSpace.hlsli"
#include "/Engine/Shaders/private/gi/tracing/GiTraceInterface.hlsli"

/// @brief Screen-space HZB trace parameters (160 bytes, mirrors `GiHzbTraceParamsGpu`).
struct GiHzbTraceParams
{
    float4x4 viewProj;
    float4x4 invViewProj;
    uint4 hzbSizeAndSteps;    ///< xy = HZB mip-0 width/height, z = max mip index, w = max march steps.
    float4 thicknessAndBias;  ///< x = world hit thickness, y = start pixel bias, z = near-plane w epsilon, w = unused.
};

/// @brief Unprojects screen UV `[0, 1]^2` and Reverse-Z device depth into world space via `invViewProj`.
float3 unprojectHzbWorldPos(float4x4 invViewProj, float2 uv, float deviceDepth)
{
    float4 clipPos = float4(uvToNDC(uv), deviceDepth, 1.0f);
    float4 worldPos = mul(invViewProj, clipPos);
    return worldPos.xyz / max(abs(worldPos.w), 1e-6f);
}

/// @brief Hierarchical screen-space HZB ray trace returning radiance from the surface cache.
/// @details Expects a Reverse-Z (`1` = near, `0` = far) closest-depth (`max`-reduced) HZB pyramid in `closestHzb`.
///          When `hzbSizeAndSteps.z == 0`, marches mip 0 directly.
GiTraceHit traceGiRayHzb(
    GiTraceRay ray,
    GiHzbTraceParams params,
    Texture2D<float> closestHzb,
    StructuredBuffer<SurfaceCacheCardGpu> cards,
    uint cardCount,
    Texture2D<float4> finalLightingAtlas,
    SamplerState linearClampSampler,
    float3 skyRadiance
)
{
    float nearEps = max(params.thicknessAndBias.z, 1e-4f);
    float3 p0 = ray.origin + ray.direction * ray.tMin;
    float3 p1 = ray.origin + ray.direction * ray.tMax;

    float4 c0 = mul(params.viewProj, float4(p0, 1.0f));
    float4 c1 = mul(params.viewProj, float4(p1, 1.0f));

    if (c0.w <= nearEps && c1.w <= nearEps)
    {
        return makeGiTraceMiss(ray, skyRadiance, 0u);
    }

    // Clip ray segment against the near plane `w = nearEps`.
    if (c0.w < nearEps)
    {
        float tClip = (nearEps - c0.w) / max(c1.w - c0.w, 1e-6f);
        c0 = lerp(c0, c1, saturate(tClip));
    }
    else if (c1.w < nearEps)
    {
        float tClip = (nearEps - c0.w) / min(c1.w - c0.w, -1e-6f);
        c1 = lerp(c0, c1, saturate(tClip));
    }

    float3 s0 = float3(ndcToUV(c0.xy / c0.w), c0.z / c0.w);
    float3 s1 = float3(ndcToUV(c1.xy / c1.w), c1.z / c1.w);
    float3 delta = s1 - s0;

    // Clip screen-space segment to `[0, 1]^2` UV bounds.
    float alphaMin = 0.0f;
    float alphaMax = 1.0f;
    [unroll]
    for (uint axis = 0u; axis < 2u; ++axis)
    {
        float o = (axis == 0u) ? s0.x : s0.y;
        float d = (axis == 0u) ? delta.x : delta.y;
        if (abs(d) < 1e-7f)
        {
            if (o < 0.0f || o > 1.0f)
            {
                return makeGiTraceMiss(ray, skyRadiance, 0u);
            }
        }
        else
        {
            float t0 = (0.0f - o) / d;
            float t1 = (1.0f - o) / d;
            alphaMin = max(alphaMin, min(t0, t1));
            alphaMax = min(alphaMax, max(t0, t1));
        }
    }

    if (alphaMin > alphaMax)
    {
        return makeGiTraceMiss(ray, skyRadiance, 0u);
    }

    uint2 baseSize = max(params.hzbSizeAndSteps.xy, uint2(1u, 1u));
    uint maxMip = params.hzbSizeAndSteps.z;
    uint maxSteps = max(params.hzbSizeAndSteps.w, 16u);
    float thickness = max(params.thicknessAndBias.x, 1e-3f);

    float2 screenPixels = delta.xy * float2(baseSize);
    float totalPixels = max(length(screenPixels), 1e-4f);
    float alpha = alphaMin + (params.thicknessAndBias.y / totalPixels);
    uint mip = 0u;
    uint steps = 0u;

    for (uint step = 0u; step < maxSteps && alpha <= alphaMax; ++step)
    {
        steps = step + 1u;
        float3 cur = s0 + delta * alpha;
        uint2 mipDim = max(baseSize >> mip, uint2(1u, 1u));
        int2 cell = clamp(int2(floor(cur.xy * float2(mipDim))), int2(0, 0), int2(mipDim) - 1);
        float hzbDepth = closestHzb.Load(int3(cell, mip));

        // Compute `alphaNext` where the ray exits the current HZB cell at `mip`.
        float2 cellMinUv = float2(cell) / float2(mipDim);
        float2 cellMaxUv = float2(cell + 1) / float2(mipDim);
        float tx = (abs(delta.x) > 1e-7f) ? (((delta.x > 0.0f) ? cellMaxUv.x : cellMinUv.x) - s0.x) / delta.x : alphaMax;
        float ty = (abs(delta.y) > 1e-7f) ? (((delta.y > 0.0f) ? cellMaxUv.y : cellMinUv.y) - s0.y) / delta.y : alphaMax;
        float alphaNext = min(min(tx, ty), alphaMax);
        alphaNext = max(alphaNext, alpha + (0.5f / totalPixels));

        float rayDepthCur = cur.z;
        float rayDepthNext = s0.z + delta.z * alphaNext;
        float rayFarthestInCell = min(rayDepthCur, rayDepthNext);   // Reverse-Z: smaller = farther.

        // Reverse-Z: ray is strictly in front of the closest surface in this cell when rayFarthestInCell > hzbDepth.
        if (hzbDepth <= 1e-6f || rayFarthestInCell > hzbDepth)
        {
            alpha = alphaNext + 1e-5f;
            if (mip < maxMip)
            {
                ++mip;
            }
            continue;
        }

        if (mip > 0u)
        {
            --mip;
            continue;
        }

        // Mip 0 intersection candidate: validate world-space hit proximity to the ray.
        float2 hitUv = clamp(lerp(cur.xy, (s0 + delta * alphaNext).xy, 0.5f), 0.0f, 1.0f);
        float3 hitPos = unprojectHzbWorldPos(params.invViewProj, hitUv, hzbDepth);
        float tHit = dot(hitPos - ray.origin, ray.direction);
        float3 rayPoint = ray.origin + ray.direction * tHit;
        float distToRay = length(hitPos - rayPoint);

        if (tHit >= ray.tMin && tHit <= ray.tMax && distToRay <= thickness)
        {
            float3 cardNormal = -ray.direction;
            float3 radiance = evaluateSurfaceCacheHitAtWorldPos(
                hitPos,
                -ray.direction,
                cards,
                cardCount,
                finalLightingAtlas,
                linearClampSampler,
                cardNormal
            );

            GiTraceHit hit;
            hit.hit = true;
            hit.hitT = tHit;
            hit.hitPos = hitPos;
            hit.hitNormal = cardNormal;
            hit.radiance = radiance;
            hit.steps = steps;
            return hit;
        }

        alpha = alphaNext + 1e-5f;
    }

    return makeGiTraceMiss(ray, skyRadiance, steps);
}

#endif   // GP_GI_TRACE_HZB_HLSLI
