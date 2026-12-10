// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// SVGF / ReBLUR-style Variance-Guided Spatiotemporal Denoiser & Progressive Reference Mode (RND-1404):
//   - `mainTemporalReprojectCS`:
//       * In `ReferenceMode` (`r.PathTracing.ReferenceMode`): unbiased `1 / N` progressive accumulation with
//         uncapped history and zero spatial filtering, writing directly to `gOutHistory` and `gOutHdr`.
//       * In real-time SVGF/ReBLUR mode: demodulates noisy radiance by Phase 9 `albedo`, performs 2x2 bilinear
//         motion-vector reprojection with depth + normal disocclusion rejection, updates 1st/2nd luminance moments
//         and variance `max(0, m2 - m1^2)`, and resets history cleanly on disocclusion (zero ghosting).
//   - `mainAtrousWaveletCS`:
//       * Variance-guided 5x5 A-Trous wavelet filter at stride `stepSize` (`1, 2, 4, 8`) with joint bilateral
//         edge-stopping weights over normal, linear depth, roughness, and variance-scaled luminance.
//       * On the final iteration (`finalModulate != 0`), remodulates filtered irradiance by Phase 9 `albedo`
//         into the HDR output buffer `gOutHdr`.

#include "/Engine/Shaders/private/lighting/restir/RestirCommon.hlsli"

static const uint kDenoiserFlagEnableTemporal   = (1u << 0u);
static const uint kDenoiserFlagEnableVariance   = (1u << 1u);
static const uint kDenoiserFlagEnableDemodulate = (1u << 2u);
static const uint kDenoiserFlagReferenceMode    = (1u << 3u);

/// Per-pixel temporal history + luminance moments (32 bytes, mirrors `gp::renderer::DenoiserHistory`).
struct DenoiserHistory
{
    float3 color;
    float  historyLength;
    float  moment1;
    float  moment2;
    float  variance;
    float  pad0;
};

/// Constant buffer mirroring `gp::renderer::DenoiserParams` (64 bytes).
struct DenoiserParams
{
    uint  width;
    uint  height;
    uint  frameIndex;
    uint  stepSize;
    uint  hasPreviousFrame;
    uint  flags;
    float maxHistoryLength;
    float minAlpha;
    float depthThreshold;
    float normalThreshold;
    float phiColor;
    float phiNormal;
    float phiDepth;
    float phiRoughness;
    float albedoFloor;
    uint  finalModulate;
};

// Loose global struct: packed into `$Globals` (binding 0), the engine's parameter convention.
DenoiserParams gParams;
[[vk::binding(1, 0)]] StructuredBuffer<RestirSurface> gCurrSurfaces : register(t0);
[[vk::binding(2, 0)]] StructuredBuffer<RestirSurface> gPrevSurfaces : register(t1);
[[vk::binding(3, 0)]] StructuredBuffer<float4> gNoisyRadiance : register(t2);
[[vk::binding(4, 0)]] StructuredBuffer<DenoiserHistory> gInHistory : register(t3);
[[vk::binding(5, 0)]] RWStructuredBuffer<DenoiserHistory> gOutHistory : register(u0);
[[vk::binding(6, 0)]] RWStructuredBuffer<float4> gOutHdr : register(u1);

DenoiserHistory denoiserHistoryEmpty()
{
    DenoiserHistory h;
    h.color         = float3(0.0f, 0.0f, 0.0f);
    h.historyLength = 0.0f;
    h.moment1       = 0.0f;
    h.moment2       = 0.0f;
    h.variance      = 0.0f;
    h.pad0          = 0.0f;
    return h;
}

float3 denoiserDemodulate(float3 radiance, float3 albedo, float albedoFloor, uint flags)
{
    if ((flags & kDenoiserFlagEnableDemodulate) == 0u)
    {
        return radiance;
    }
    return radiance / max(albedo, float3(albedoFloor, albedoFloor, albedoFloor));
}

float3 denoiserRemodulate(float3 irradiance, float3 albedo, float albedoFloor, uint flags)
{
    if ((flags & kDenoiserFlagEnableDemodulate) == 0u)
    {
        return irradiance;
    }
    return irradiance * max(albedo, float3(albedoFloor, albedoFloor, albedoFloor));
}

[numthreads(8, 8, 1)]
void mainTemporalReprojectCS(uint3 tid : SV_DispatchThreadID)
{
    if (tid.x >= gParams.width || tid.y >= gParams.height)
    {
        return;
    }

    const uint pixelIdx = tid.y * gParams.width + tid.x;
    const RestirSurface currSurf = gCurrSurfaces[pixelIdx];
    const float3 noisy = max(gNoisyRadiance[pixelIdx].rgb, float3(0.0f, 0.0f, 0.0f));

    // Unbiased Progressive Reference Mode (`r.PathTracing.ReferenceMode`):
    // exact 1 / N running mean, uncapped history, zero spatial blur or clamping bias.
    if ((gParams.flags & kDenoiserFlagReferenceMode) != 0u)
    {
        DenoiserHistory outH = denoiserHistoryEmpty();
        if (gParams.hasPreviousFrame != 0u)
        {
            const DenoiserHistory prevH = gInHistory[pixelIdx];
            const float n = prevH.historyLength + 1.0f;
            const float alpha = rcp(max(n, 1.0f));
            outH.color         = lerp(prevH.color, noisy, alpha);
            outH.historyLength = n;
        }
        else
        {
            outH.color         = noisy;
            outH.historyLength = 1.0f;
        }
        const float lum = restirLuminance(outH.color);
        outH.moment1  = lum;
        outH.moment2  = lum * lum;
        outH.variance = 0.0f;

        gOutHistory[pixelIdx] = outH;
        gOutHdr[pixelIdx]     = float4(outH.color, 1.0f);
        return;
    }

    if (currSurf.valid == 0u)
    {
        DenoiserHistory skyH = denoiserHistoryEmpty();
        skyH.color         = noisy;
        skyH.historyLength = 1.0f;
        gOutHistory[pixelIdx] = skyH;
        gOutHdr[pixelIdx]     = float4(noisy, 1.0f);
        return;
    }

    const float3 demod = denoiserDemodulate(noisy, currSurf.albedo, gParams.albedoFloor, gParams.flags);
    const float currLum = restirLuminance(demod);

    float3 prevColor = demod;
    float prevM1 = currLum;
    float prevM2 = currLum * currLum;
    float prevHistLen = 0.0f;
    bool historyValid = false;

    if ((gParams.flags & kDenoiserFlagEnableTemporal) != 0u && gParams.hasPreviousFrame != 0u)
    {
        // Reproject via Phase 9 motion vector (`prevUv = currUv + motionVector`) with 2x2 bilinear tap validation.
        const float2 currUv = (float2(tid.xy) + 0.5f) / float2(gParams.width, gParams.height);
        const float2 prevUv = currUv + currSurf.motionVector;
        const float2 prevPosF = prevUv * float2(gParams.width, gParams.height) - 0.5f;
        const int2 basePix = int2(floor(prevPosF));
        const float2 frac = saturate(prevPosF - float2(basePix));

        const float bilinearW[4] = {
            (1.0f - frac.x) * (1.0f - frac.y),
            frac.x * (1.0f - frac.y),
            (1.0f - frac.x) * frac.y,
            frac.x * frac.y
        };
        const int2 offsets[4] = { int2(0, 0), int2(1, 0), int2(0, 1), int2(1, 1) };

        float3 accumColor = float3(0.0f, 0.0f, 0.0f);
        float accumM1 = 0.0f;
        float accumM2 = 0.0f;
        float accumHist = 0.0f;
        float weightSum = 0.0f;

        [unroll]
        for (uint t = 0u; t < 4u; ++t)
        {
            const int2 p = basePix + offsets[t];
            if (p.x < 0 || p.y < 0 || p.x >= int(gParams.width) || p.y >= int(gParams.height))
            {
                continue;
            }
            const uint pIdx = uint(p.y) * gParams.width + uint(p.x);
            const RestirSurface prevSurf = gPrevSurfaces[pIdx];
            if (!restirIsSurfaceCompatible(currSurf, prevSurf, gParams.depthThreshold, gParams.normalThreshold))
            {
                continue;
            }
            const DenoiserHistory ph = gInHistory[pIdx];
            if (ph.historyLength <= 0.0f)
            {
                continue;
            }
            const float w = bilinearW[t];
            accumColor += ph.color * w;
            accumM1    += ph.moment1 * w;
            accumM2    += ph.moment2 * w;
            accumHist  += ph.historyLength * w;
            weightSum  += w;
        }

        if (weightSum > 1e-4f)
        {
            const float invW = rcp(weightSum);
            prevColor   = accumColor * invW;
            prevM1      = accumM1 * invW;
            prevM2      = accumM2 * invW;
            prevHistLen = accumHist * invW;
            historyValid = true;
        }
    }

    DenoiserHistory outH = denoiserHistoryEmpty();
    if (historyValid)
    {
        const float newHistLen = min(prevHistLen + 1.0f, max(gParams.maxHistoryLength, 1.0f));
        const float alphaColor = max(gParams.minAlpha, rcp(newHistLen));
        const float alphaMoments = max(0.2f, rcp(newHistLen));

        outH.color         = lerp(prevColor, demod, alphaColor);
        outH.historyLength = newHistLen;
        outH.moment1       = lerp(prevM1, currLum, alphaMoments);
        outH.moment2       = lerp(prevM2, currLum * currLum, alphaMoments);
        const float temporalVar = max(outH.moment2 - outH.moment1 * outH.moment1, 0.0f);
        // Boost variance estimate while history is short (< 4 frames) so newly disoccluded pixels blur cleanly.
        const float shortHistBoost = (newHistLen < 4.0f) ? (4.0f / max(newHistLen, 1.0f)) : 1.0f;
        outH.variance = temporalVar * shortHistBoost;
    }
    else
    {
        // Complete disocclusion: hard history reset (zero ghosting!) and high initial variance for spatial pass.
        outH.color         = demod;
        outH.historyLength = 1.0f;
        outH.moment1       = currLum;
        outH.moment2       = currLum * currLum;
        outH.variance      = max(currLum * currLum, 1.0f);
    }

    gOutHistory[pixelIdx] = outH;
}

/// 3x3 Gaussian pre-filter of variance to stabilize A-Trous luminance edge-stopping weights.
float denoiserFilterVariance3x3(int2 center, uint width, uint height)
{
    static const float kGauss[3] = { 0.25f, 0.5f, 0.25f };
    float sum = 0.0f;
    float wSum = 0.0f;

    [unroll]
    for (int dy = -1; dy <= 1; ++dy)
    {
        [unroll]
        for (int dx = -1; dx <= 1; ++dx)
        {
            const int2 p = center + int2(dx, dy);
            if (p.x < 0 || p.y < 0 || p.x >= int(width) || p.y >= int(height))
            {
                continue;
            }
            const float w = kGauss[dx + 1] * kGauss[dy + 1];
            const uint idx = uint(p.y) * width + uint(p.x);
            sum  += gInHistory[idx].variance * w;
            wSum += w;
        }
    }
    return (wSum > 0.0f) ? (sum / wSum) : 0.0f;
}

[numthreads(8, 8, 1)]
void mainAtrousWaveletCS(uint3 tid : SV_DispatchThreadID)
{
    if (tid.x >= gParams.width || tid.y >= gParams.height)
    {
        return;
    }

    const uint pixelIdx = tid.y * gParams.width + tid.x;
    const RestirSurface centerSurf = gCurrSurfaces[pixelIdx];
    const DenoiserHistory centerH = gInHistory[pixelIdx];

    if (centerSurf.valid == 0u || (gParams.flags & kDenoiserFlagReferenceMode) != 0u)
    {
        gOutHistory[pixelIdx] = centerH;
        if (gParams.finalModulate != 0u)
        {
            gOutHdr[pixelIdx] = float4(centerH.color, 1.0f);
        }
        return;
    }

    // 5x5 B3-spline A-Trous wavelet kernel (`[1/16, 1/4, 3/8, 1/4, 1/16]`).
    static const float kKernel[5] = { 0.0625f, 0.25f, 0.375f, 0.25f, 0.0625f };
    const int step = max(int(gParams.stepSize), 1);

    const float3 centerN = normalize(centerSurf.worldNormal);
    const float centerZ  = max(abs(centerSurf.linearDepth), 1e-4f);
    const float centerR  = centerSurf.roughness;
    const float centerL  = restirLuminance(centerH.color);
    const float filteredVar = denoiserFilterVariance3x3(int2(tid.xy), gParams.width, gParams.height);
    const float sigmaL = max(gParams.phiColor * sqrt(max(filteredVar, 0.0f)), 1e-4f);

    float3 sumColor = centerH.color * (kKernel[2] * kKernel[2]);
    float sumVar    = centerH.variance * ((kKernel[2] * kKernel[2]) * (kKernel[2] * kKernel[2]));
    float sumWeight = kKernel[2] * kKernel[2];

    [unroll]
    for (int dy = -2; dy <= 2; ++dy)
    {
        [unroll]
        for (int dx = -2; dx <= 2; ++dx)
        {
            if (dx == 0 && dy == 0)
            {
                continue;
            }
            const int2 q = int2(tid.xy) + int2(dx, dy) * step;
            if (q.x < 0 || q.y < 0 || q.x >= int(gParams.width) || q.y >= int(gParams.height))
            {
                continue;
            }
            const uint qIdx = uint(q.y) * gParams.width + uint(q.x);
            const RestirSurface qSurf = gCurrSurfaces[qIdx];
            if (qSurf.valid == 0u)
            {
                continue;
            }

            const DenoiserHistory qH = gInHistory[qIdx];
            const float3 qN = normalize(qSurf.worldNormal);
            const float qZ  = max(abs(qSurf.linearDepth), 1e-4f);
            const float qR  = qSurf.roughness;
            const float qL  = restirLuminance(qH.color);

            // Joint bilateral edge-stopping weights: normal, depth, roughness, and variance-guided luminance.
            const float nDot = max(dot(centerN, qN), 0.0f);
            const float wNormal = pow(nDot, max(gParams.phiNormal, 1.0f));
            const float relDepth = abs(centerZ - qZ) / centerZ;
            const float wDepth = (relDepth <= gParams.depthThreshold * 2.0f)
                                     ? exp(-relDepth / max(gParams.phiDepth * 0.1f, 1e-4f))
                                     : 0.0f;
            const float wRough = exp(-abs(centerR - qR) * gParams.phiRoughness);
            const float wLum = ((gParams.flags & kDenoiserFlagEnableVariance) != 0u)
                                   ? exp(-abs(centerL - qL) / sigmaL)
                                   : 1.0f;

            const float w = kKernel[dx + 2] * kKernel[dy + 2] * wNormal * wDepth * wRough * wLum;
            if (w > 1e-7f)
            {
                sumColor  += qH.color * w;
                sumVar    += qH.variance * (w * w);
                sumWeight += w;
            }
        }
    }

    const float invW = rcp(max(sumWeight, 1e-7f));
    DenoiserHistory outH = centerH;
    outH.color    = sumColor * invW;
    outH.variance = sumVar * (invW * invW);

    gOutHistory[pixelIdx] = outH;

    if (gParams.finalModulate != 0u)
    {
        const float3 hdr = denoiserRemodulate(outH.color, centerSurf.albedo, gParams.albedoFloor, gParams.flags);
        gOutHdr[pixelIdx] = float4(hdr, 1.0f);
    }
}
