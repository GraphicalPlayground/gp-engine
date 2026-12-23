// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Light from point lights, spot lights and emissive meshes at the hit point of a GI ray.
//
// Every emitter reaches the camera along separate paths, so nothing is counted twice:
//   - emitter -> ray start: the ray hits the emitter and returns its emission (the trace shaders add it);
//   - emitter -> hit point -> ray start: sampled here, never read from the surface cache at that hit.
//
// One weighted reservoir picks one candidate among a few local lights and a few points on emissive triangles, then the
// caller traces one shadow ray toward it.

#ifndef GP_GI_RAY_LOCAL_LIGHTS_HLSLI
#define GP_GI_RAY_LOCAL_LIGHTS_HLSLI

#include "/Engine/RenderCore/lighting/LightEvaluation.hlsli"

/// Local lights compared per hit. With no more lights than this, every light is compared.
static const uint kGiRayLightCandidates = 8u;

/// Points on emissive triangles compared per hit.
static const uint kGiRayEmissiveCandidates = 2u;

/// Solid angle in steradians from which on an emissive triangle is left to the rays that hit it. Sampling a point on it
/// gives rare, huge values close by, and rays find it easily there. Both sides test the same number, so each point of an
/// emitter counts exactly once.
static const float kGiRayLargeEmitter = 1.0f;

/// Solid angle a triangle of `area` would cover if all of it were at the given point of it, seen `offset` away.
float getGiEmitterSolidAngle(float3 geometricNormal, float area, float3 offset)
{
    const float distanceSquared = max(dot(offset, offset), 1e-4f);
    return abs(dot(geometricNormal, offset)) * area / (distanceSquared * sqrt(distanceSquared));
}

/// One draw whose material emits light (16 bytes, mirrors `gp::renderer::GiEmissiveDraw`).
struct GiEmissiveDraw
{
    uint  drawSlot;         // Slot in the GPU Scene buffers.
    float cumulative;       // Probability of this draw or an earlier one: 1 for the last.
    float probability;      // Probability of picking this draw.
    uint  reserved;
};

/// Weighted reservoir of one light sample.
struct GiLightReservoir
{
    float3 irradiance;      // Irradiance of the kept candidate on the surface, `N.L` included, over its density.
    float  weight;          // Luminance of `irradiance`.
    float3 L;               // Unit direction toward the kept candidate.
    float  distance;        // Distance to it.
    float  weightSum;       // Sum of the weights of every candidate.
};

/// Next random number in `[0, 1)` (PCG).
float nextGiRayRandom(inout uint state)
{
    state = state * 747796405u + 2891336453u;
    const uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return float(((word >> 22u) ^ word) >> 8u) / 16777216.0f;
}

GiLightReservoir makeGiLightReservoir()
{
    GiLightReservoir reservoir;
    reservoir.irradiance = float3(0.0f, 0.0f, 0.0f);
    reservoir.weight = 0.0f;
    reservoir.L = float3(0.0f, 1.0f, 0.0f);
    reservoir.distance = 0.0f;
    reservoir.weightSum = 0.0f;
    return reservoir;
}

void addGiLightCandidate(inout GiLightReservoir reservoir, float3 irradiance, float3 L, float distance, inout uint rng)
{
    const float weight = dot(irradiance, float3(0.2126f, 0.7152f, 0.0722f));
    const float u = nextGiRayRandom(rng);
    if (weight <= 0.0f)
    {
        return;
    }
    reservoir.weightSum += weight;
    if (u * reservoir.weightSum < weight)
    {
        reservoir.irradiance = irradiance;
        reservoir.weight = weight;
        reservoir.L = L;
        reservoir.distance = distance;
    }
}

/// Unshadowed irradiance the reservoir stands for: its average is the sum over every emitter.
float3 resolveGiLightReservoir(GiLightReservoir reservoir)
{
    return (reservoir.weight > 0.0f) ? reservoir.irradiance * (reservoir.weightSum / reservoir.weight)
                                     : float3(0.0f, 0.0f, 0.0f);
}

/// Adds local lights `[firstLight, firstLight + lightCount)`, one candidate per equal slice of the list.
void addGiLocalLightCandidates(
    inout GiLightReservoir reservoir,
    StructuredBuffer<GpuLight> lights,
    uint firstLight,
    uint lightCount,
    float3 position,
    float3 normal,
    inout uint rng
)
{
    const uint candidateCount = min(lightCount, kGiRayLightCandidates);
    const float lightsPerCandidate = float(lightCount) / float(max(candidateCount, 1u));
    for (uint c = 0u; c < candidateCount; ++c)
    {
        const float offset = (float(c) + nextGiRayRandom(rng)) * lightsPerCandidate;
        const uint lightIndex = firstLight + min(uint(offset), lightCount - 1u);
        const float2 u = float2(nextGiRayRandom(rng), nextGiRayRandom(rng));
        float distance;
        const LightRadiance light = sampleLightRadiance(lights[lightIndex], position, u, distance);
        const float3 irradiance = light.irradiance * (saturate(dot(normal, light.L)) * lightsPerCandidate);
        addGiLightCandidate(reservoir, irradiance, light.L, distance, rng);
    }
}

#if defined(GP_GI_ENABLE_HWRT)

#include "/Engine/Shaders/private/pathtracing/RayHitFetch.hlsli"

/// Adds points on emissive triangles: a draw by its power, then a uniform triangle, then a uniform point.
void addGiEmissiveCandidates(
    inout GiLightReservoir reservoir,
    StructuredBuffer<GiEmissiveDraw> emissiveDraws,
    uint emissiveDrawCount,
    GeometryPoolBda geometryPool,
    StructuredBuffer<SceneInstanceData> instances,
    StructuredBuffer<PackedTransform3x4> transforms,
    StructuredBuffer<GpuMaterial> materials,
    Texture2D bindlessTextures[],
    SamplerState wrapSampler,
    float3 position,
    float3 normal,
    inout uint rng
)
{
    for (uint c = 0u; c < kGiRayEmissiveCandidates && emissiveDrawCount > 0u; ++c)
    {
        const float pick = nextGiRayRandom(rng);
        uint low = 0u;
        uint high = emissiveDrawCount - 1u;
        while (low < high)
        {
            const uint middle = (low + high) >> 1u;
            if (emissiveDraws[middle].cumulative <= pick)
            {
                low = middle + 1u;
            }
            else
            {
                high = middle;
            }
        }
        const GiEmissiveDraw draw = emissiveDraws[low];
        const SceneInstanceData instance = instances[draw.drawSlot];
        const uint triangleCount = instance.indexCount / 3u;
        const float triangleU = nextGiRayRandom(rng);
        const float rootU = sqrt(nextGiRayRandom(rng));
        const float edgeU = nextGiRayRandom(rng);
        if (triangleCount == 0u || draw.probability <= 0.0f)
        {
            continue;
        }

        const uint triangleIndex = min(uint(triangleU * float(triangleCount)), triangleCount - 1u);
        const RayHitSurface emitter = reconstructRayHitSurfaceBda(
            geometryPool,
            instance,
            transforms[draw.drawSlot],
            triangleIndex,
            float2(rootU * (1.0f - edgeU), rootU * edgeU),
            false
        );
        const GpuMaterial material = materials[instance.materialIndex];
        float3 radiance = material.emissiveOcclusion.xyz;
        if (material.textures1.x != 0xFFFFFFFFu)
        {
            const float3 texel = bindlessTextures[NonUniformResourceIndex(material.textures1.x)]
                                     .SampleLevel(wrapSampler, emitter.uv, 2.0f)
                                     .rgb;
            radiance *= pow(max(texel, 0.0f), 2.2f);
        }

        const float3 toEmitter = emitter.worldPosition - position;
        const float distanceSquared = max(dot(toEmitter, toEmitter), 1e-4f);
        const float distance = sqrt(distanceSquared);
        const float3 L = toEmitter / distance;
        // Both faces emit, as they do when a ray hits them.
        const float solidAngle = getGiEmitterSolidAngle(emitter.geometricNormal, emitter.worldArea, toEmitter);
        if (solidAngle >= kGiRayLargeEmitter)
        {
            continue;
        }
        const float scale = solidAngle * float(triangleCount) / (draw.probability * float(kGiRayEmissiveCandidates));
        addGiLightCandidate(reservoir, radiance * (saturate(dot(normal, L)) * scale), L, distance, rng);
    }
}

#endif   // GP_GI_ENABLE_HWRT

#endif   // GP_GI_RAY_LOCAL_LIGHTS_HLSLI
