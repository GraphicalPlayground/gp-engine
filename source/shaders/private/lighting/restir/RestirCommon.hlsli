// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// ReSTIR DI & ReSTIR GI shared GPU ABI, Weighted Reservoir Sampling (WRS),
// Phase 9 disocclusion rejection, pairwise MIS, and GI shift-mapping Jacobian (RND-1403).

#ifndef GP_RESTIR_COMMON_HLSLI
#define GP_RESTIR_COMMON_HLSLI

#include "/Engine/Shaders/private/lighting/LightTree.hlsli"
#include "/Engine/Shaders/private/pathtracing/PathTracerCommon.hlsli"
#include "/Engine/Shaders/private/pathtracing/RayHitFetch.hlsli"

static const uint kRestirInvalidLight          = 0xFFFFFFFFu;
static const uint kRestirFlagEnableTemporal    = (1u << 0u);
static const uint kRestirFlagEnableSpatial     = (1u << 1u);
static const uint kRestirFlagEnableVisibility  = (1u << 2u);
static const uint kRestirFlagEnableUnbiasedMis = (1u << 3u);
static const uint kRestirFlagEnableJacobian    = (1u << 4u);

/// ReSTIR DI reservoir (32 bytes, mirrors `gp::renderer::DiReservoir`).
struct DiReservoir
{
    uint   lightIndex;
    uint   flags;       // Bit 0: 1 = emissive triangle, 0 = analytic light.
    float  weightSum;
    float  W;
    float  M;
    float  targetPdf;
    float2 uv;
};

/// ReSTIR GI reservoir (64 bytes, mirrors `gp::renderer::GiReservoir`).
struct GiReservoir
{
    float3 visiblePos;
    float  targetPdf;
    float3 samplePos;
    float  weightSum;
    float3 sampleNormal;
    float  W;
    float3 radiance;
    float  M;
};

/// Per-pixel G-Buffer / AOV surface + Phase 9 motion vector (64 bytes, mirrors `gp::renderer::RestirSurface`).
struct RestirSurface
{
    float3 worldPosition;
    float  linearDepth;
    float3 worldNormal;
    float  roughness;
    float3 albedo;
    float  metallic;
    float2 motionVector;
    uint   valid;
    uint   pad0;
};

/// Constant buffer mirroring `gp::renderer::RestirParams` (160 bytes).
struct RestirParams
{
    GeometryPoolBda poolBda;   // 96 B
    float3 cameraPosition;
    uint   width;
    uint   height;
    uint   frameIndex;
    uint   tlasIndex;
    uint   emitterCount;
    uint   initialCandidateCount;
    uint   spatialNeighborCount;
    float  spatialRadius;
    float  maxTemporalM;
    float  depthThreshold;
    float  normalThreshold;
    uint   flags;
    uint   hasPreviousFrame;
};

float restirLuminance(float3 c)
{
    return max(dot(c, float3(0.2126f, 0.7152f, 0.0722f)), 0.0f);
}

DiReservoir diReservoirEmpty()
{
    DiReservoir r;
    r.lightIndex = kRestirInvalidLight;
    r.flags      = 0u;
    r.weightSum  = 0.0f;
    r.W          = 0.0f;
    r.M          = 0.0f;
    r.targetPdf  = 0.0f;
    r.uv         = float2(0.5f, 0.5f);
    return r;
}

/// Streams a DI candidate into `r` using Weighted Reservoir Sampling (WRS).
bool diReservoirUpdate(
    inout DiReservoir r,
    uint lightIndex,
    uint flags,
    float2 uv,
    float weight,
    float targetPdf,
    float rand01
)
{
    r.weightSum += max(weight, 0.0f);
    r.M += 1.0f;
    if (weight > 0.0f && rand01 * r.weightSum < weight)
    {
        r.lightIndex = lightIndex;
        r.flags      = flags;
        r.uv         = uv;
        r.targetPdf  = targetPdf;
        return true;
    }
    return false;
}

/// Computes unbiased contribution weight `W = weightSum / (M * targetPdf)` after initial RIS.
void diReservoirFinalizeInitial(inout DiReservoir r)
{
    if (r.lightIndex != kRestirInvalidLight && r.M > 0.0f && r.targetPdf > 1e-12f)
    {
        r.W = r.weightSum / (r.M * r.targetPdf);
    }
    else
    {
        r.W = 0.0f;
    }
}

/// Computes unbiased contribution weight `W = weightSum / targetPdf` after MIS-weighted combine.
void diReservoirFinalizeMis(inout DiReservoir r)
{
    if (r.lightIndex != kRestirInvalidLight && r.targetPdf > 1e-12f)
    {
        r.W = r.weightSum / r.targetPdf;
    }
    else
    {
        r.W = 0.0f;
    }
}

GiReservoir giReservoirEmpty()
{
    GiReservoir r;
    r.visiblePos   = float3(0.0f, 0.0f, 0.0f);
    r.targetPdf    = 0.0f;
    r.samplePos    = float3(0.0f, 0.0f, 0.0f);
    r.weightSum    = 0.0f;
    r.sampleNormal = float3(0.0f, 1.0f, 0.0f);
    r.W            = 0.0f;
    r.radiance     = float3(0.0f, 0.0f, 0.0f);
    r.M            = 0.0f;
    return r;
}

bool giReservoirUpdate(
    inout GiReservoir r,
    float3 visiblePos,
    float3 samplePos,
    float3 sampleNormal,
    float3 radiance,
    float weight,
    float targetPdf,
    float rand01
)
{
    r.weightSum += max(weight, 0.0f);
    r.M += 1.0f;
    if (weight > 0.0f && rand01 * r.weightSum < weight)
    {
        r.visiblePos   = visiblePos;
        r.samplePos    = samplePos;
        r.sampleNormal = sampleNormal;
        r.radiance     = radiance;
        r.targetPdf    = targetPdf;
        return true;
    }
    return false;
}

void giReservoirFinalizeMis(inout GiReservoir r)
{
    if (r.targetPdf > 1e-12f)
    {
        r.W = r.weightSum / r.targetPdf;
    }
    else
    {
        r.W = 0.0f;
    }
}

/// Phase 9 depth + normal disocclusion rejection test between two surfaces (temporal or spatial).
bool restirIsSurfaceCompatible(RestirSurface a, RestirSurface b, float depthThreshold, float normalThreshold)
{
    if (a.valid == 0u || b.valid == 0u)
    {
        return false;
    }
    const float relDepth = abs(a.linearDepth - b.linearDepth) / max(abs(a.linearDepth), 1e-4f);
    if (relDepth > depthThreshold)
    {
        return false;
    }
    const float nDot = dot(normalize(a.worldNormal), normalize(b.worldNormal));
    return (nDot >= normalThreshold);
}

/// Evaluates ReSTIR GI geometric shift-mapping Jacobian `|J|` moving a secondary hit `samplePos`
/// from neighbor's visible point `fromVisiblePos` to current visible point `toVisiblePos`.
float restirComputeGiJacobian(
    float3 toVisiblePos,
    float3 fromVisiblePos,
    float3 samplePos,
    float3 sampleNormal
)
{
    const float3 vFrom = fromVisiblePos - samplePos;
    const float3 vTo   = toVisiblePos - samplePos;
    const float distSqFrom = dot(vFrom, vFrom);
    const float distSqTo   = dot(vTo, vTo);
    if (distSqFrom <= 1e-6f || distSqTo <= 1e-6f)
    {
        return 0.0f;
    }
    const float cosFrom = abs(dot(sampleNormal, vFrom * rsqrt(distSqFrom)));
    const float cosTo   = abs(dot(sampleNormal, vTo * rsqrt(distSqTo)));
    if (cosFrom <= 1e-4f || cosTo <= 1e-4f)
    {
        return 0.0f;
    }
    const float jacobian = (cosTo * distSqFrom) / (cosFrom * distSqTo);
    // Reject extreme grazing / singularity shifts to avoid firefly spikes.
    return (jacobian > 10.0f || jacobian < 0.05f) ? 0.0f : jacobian;
}

/// Evaluates unshadowed DI contribution (`Li * brdf * NoL * areaFactor`) for an emitter candidate at `surf`.
/// Returns `targetPdf = luminance(outContrib)` and outputs shadow-ray direction `outL` and distance `outDist`.
float restirEvalDiCandidate(
    RestirSurface surf,
    float3 cameraPos,
    uint lightIndex,
    uint flags,
    float2 uv,
    StructuredBuffer<GpuLight> analyticLights,
    StructuredBuffer<EmissiveTriangle> emissiveTriangles,
    out float3 outContrib,
    out float3 outL,
    out float outDist
)
{
    outContrib = float3(0.0f, 0.0f, 0.0f);
    outL       = float3(0.0f, 1.0f, 0.0f);
    outDist    = 0.0f;

    if (surf.valid == 0u || lightIndex == kRestirInvalidLight)
    {
        return 0.0f;
    }

    const float3 pos = surf.worldPosition;
    float3 N = normalize(surf.worldNormal);
    const float3 V = normalize(cameraPos - pos);
    if (dot(N, V) < 0.0f)
    {
        N = -N;
    }

    float3 Li = float3(0.0f, 0.0f, 0.0f);
    if ((flags & 1u) != 0u)
    {
        const EmissiveTriangle tri = emissiveTriangles[lightIndex];
        float3 lightPos;
        float3 lightN;
        float areaPdf;
        sampleEmissiveTrianglePoint(tri, uv, lightPos, lightN, areaPdf);
        const float3 toLight = lightPos - pos;
        const float distSq = max(dot(toLight, toLight), 1e-4f);
        outDist = sqrt(distSq);
        outL = toLight / outDist;
        const float cosLight = abs(dot(lightN, -outL));
        if (cosLight <= 1e-5f || areaPdf <= 0.0f)
        {
            return 0.0f;
        }
        Li = tri.radiance * (cosLight / (distSq * areaPdf));
    }
    else
    {
        const GpuLight light = analyticLights[lightIndex];
        if (light.type == kLightTypeDirectional)
        {
            outL = normalize(-light.direction);
            outDist = 1e4f;
            Li = light.color;
        }
        else if (light.type == kLightTypeArea)
        {
            float3 lT;
            float3 lB;
            const float3 lN = normalize(light.direction);
            ptBuildOnb(lN, lT, lB);
            const float w = max(light.range, 1e-3f);
            const float h = max(light.spotCosOuter, 1e-3f);
            const float2 centered = uv - 0.5f;
            const float3 lightPos = light.position + lT * (centered.x * w) + lB * (centered.y * h);
            const float3 toLight = lightPos - pos;
            const float distSq = max(dot(toLight, toLight), 1e-4f);
            outDist = sqrt(distSq);
            outL = toLight / outDist;
            const float cosLight = abs(dot(lN, -outL));
            if (cosLight <= 1e-5f)
            {
                return 0.0f;
            }
            Li = light.color * ((cosLight * w * h) / distSq);
        }
        else
        {
            const float3 toLight = light.position - pos;
            const float rawDistSq = max(dot(toLight, toLight), 1e-4f);
            outDist = sqrt(rawDistSq);
            outL = toLight / outDist;
            Li = light.color / max(rawDistSq, 0.16f);
            if (light.type == kLightTypeSpot)
            {
                const float cosTheta = dot(-outL, normalize(light.direction));
                const float spotAtten =
                    saturate((cosTheta - light.spotCosOuter) / max(light.spotCosInner - light.spotCosOuter, 1e-4f));
                Li *= spotAtten * spotAtten;
            }
        }
    }

    const float NoL = dot(N, outL);
    if (NoL <= 0.0f)
    {
        return 0.0f;
    }

    float3 brdf;
    float bsdfPdf;
    ptEvalStandardBsdf(N, V, outL, surf.albedo, surf.metallic, clamp(surf.roughness, 0.04f, 1.0f), brdf, bsdfPdf);
    outContrib = Li * brdf * NoL;
    return restirLuminance(outContrib);
}

#endif // GP_RESTIR_COMMON_HLSLI
