// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#ifndef GP_GI_SURFACE_CACHE_COMMON_HLSLI
#define GP_GI_SURFACE_CACHE_COMMON_HLSLI

/// @brief GPU-visible world-space surface card record (64 bytes, mirrors `SurfaceCacheCardGpu`).
struct SurfaceCacheCardGpu
{
    float4 worldCenterAndHalfDepth;    ///< xyz = card world center, w = half-depth along outward normal.
    float4 worldAxisXAndHalfWidth;     ///< xyz = unit world right, w = half-width.
    float4 worldAxisYAndHalfHeight;    ///< xyz = unit world up, w = half-height.
    float4 atlasUvMinAndScale;         ///< xy = atlas UV min, zw = atlas UV extent (0 when evicted).
};

/// @brief GPU-to-CPU surface-cache feedback request (8 bytes, mirrors `SurfaceCacheFeedbackEntry`).
struct SurfaceCacheFeedbackEntry
{
    uint cardId;
    uint desiredResAndPriority;
};

/// @brief Sampled surface attributes from the four physical card atlases.
struct SurfaceCacheSample
{
    float3 albedo;
    float3 worldNormal;
    float3 emissive;
    float linearDepth;
    bool valid;
};

/// @brief Projects `worldPos` onto `card`'s local `[0, 1]^2` UV and normalized `[0, 1]` linear depth along the card
///        projection axis (`0` = front face `center + normal * halfDepth`, `1` = back face `center - normal * halfDepth`).
bool projectWorldToSurfaceCard(
    SurfaceCacheCardGpu card,
    float3 worldPos,
    out float2 outCardUv,
    out float outLinearDepth
)
{
    float3 delta = worldPos - card.worldCenterAndHalfDepth.xyz;
    float3 axisX = card.worldAxisXAndHalfWidth.xyz;
    float3 axisY = card.worldAxisYAndHalfHeight.xyz;
    float3 axisN = normalize(cross(axisX, axisY));

    float halfW = max(card.worldAxisXAndHalfWidth.w, 1e-4f);
    float halfH = max(card.worldAxisYAndHalfHeight.w, 1e-4f);
    float halfD = max(card.worldCenterAndHalfDepth.w, 1e-4f);

    float localX = dot(delta, axisX) / halfW;
    float localY = dot(delta, axisY) / halfH;
    float distN = dot(delta, axisN);
    float localN = distN / halfD;

    outCardUv = float2(localX * 0.5f + 0.5f, 0.5f - localY * 0.5f);
    outLinearDepth = saturate(0.5f - localN * 0.5f);
    float depthMargin = halfD + max(halfD * 0.15f, 0.15f);
    return all(abs(float2(localX, localY)) <= 1.05f) && (abs(distN) <= depthMargin);
}

/// @brief Samples a resident surface card from the four physical card atlases (`Albedo`, `Normal`, `Emissive`, `Depth`).
SurfaceCacheSample sampleSurfaceCacheCard(
    SurfaceCacheCardGpu card,
    float2 cardUv,
    Texture2D<float4> albedoAtlas,
    Texture2D<float4> normalAtlas,
    Texture2D<float4> emissiveAtlas,
    Texture2D<float> depthAtlas,
    SamplerState linearClampSampler
)
{
    SurfaceCacheSample result;
    result.albedo = 0.0f;
    result.worldNormal = float3(0.0f, 1.0f, 0.0f);
    result.emissive = 0.0f;
    result.linearDepth = 1.0f;
    result.valid = false;

    if (card.atlasUvMinAndScale.z <= 0.0f || card.atlasUvMinAndScale.w <= 0.0f)
    {
        return result;
    }

    float2 atlasUv = card.atlasUvMinAndScale.xy + saturate(cardUv) * card.atlasUvMinAndScale.zw;
    float4 albedoSample = albedoAtlas.SampleLevel(linearClampSampler, atlasUv, 0.0f);
    float4 normalSample = normalAtlas.SampleLevel(linearClampSampler, atlasUv, 0.0f);
    float4 emissiveSample = emissiveAtlas.SampleLevel(linearClampSampler, atlasUv, 0.0f);
    float depthSample = depthAtlas.SampleLevel(linearClampSampler, atlasUv, 0.0f);

    result.albedo = albedoSample.rgb;
    result.worldNormal = normalize(normalSample.xyz * 2.0f - 1.0f);
    result.emissive = emissiveSample.rgb;
    result.linearDepth = depthSample;
    result.valid = (albedoSample.a > 0.0f);
    return result;
}

/// @brief Appends a surface-cache feedback request into the GPU feedback buffer if capacity remains.
void emitSurfaceCacheFeedback(
    RWStructuredBuffer<SurfaceCacheFeedbackEntry> feedbackBuffer,
    RWStructuredBuffer<uint> feedbackCounter,
    uint maxFeedbackEntries,
    uint cardId,
    uint desiredResolution,
    uint priorityWeight
)
{
    uint slot = 0u;
    InterlockedAdd(feedbackCounter[0], 1u, slot);
    if (slot < maxFeedbackEntries)
    {
        SurfaceCacheFeedbackEntry entry;
        entry.cardId = cardId;
        entry.desiredResAndPriority = (desiredResolution & 0xFFFFu) | ((priorityWeight & 0xFFFFu) << 16u);
        feedbackBuffer[slot] = entry;
    }
}

/// @brief Reconstructs world-space position from `card`, local card UV `[0, 1]^2`, and linear depth `[0, 1]`.
/// @details Exact inverse of `projectWorldToSurfaceCard()`.
float3 reconstructSurfaceCardWorldPosition(SurfaceCacheCardGpu card, float2 cardUv, float linearDepth)
{
    float3 axisX = card.worldAxisXAndHalfWidth.xyz;
    float3 axisY = card.worldAxisYAndHalfHeight.xyz;
    float3 axisN = normalize(cross(axisX, axisY));

    float localX = cardUv.x * 2.0f - 1.0f;
    float localY = 1.0f - cardUv.y * 2.0f;
    float localN = 1.0f - saturate(linearDepth) * 2.0f;

    return card.worldCenterAndHalfDepth.xyz
        + axisX * (localX * card.worldAxisXAndHalfWidth.w)
        + axisY * (localY * card.worldAxisYAndHalfHeight.w)
        + axisN * (localN * card.worldCenterAndHalfDepth.w);
}

/// @brief Samples the best-aligned resident surface card's `FinalLighting` radiance at `(worldPos, worldNormal)`.
/// @details Projects `worldPos` onto every resident card, ranks candidates by outward normal alignment and depth
///          proximity, and returns the sampled radiance from `finalLightingAtlas` (`0` if no resident card covers it).
float3 evaluateSurfaceCacheRadianceAtWorldPos(
    float3 worldPos,
    float3 worldNormal,
    StructuredBuffer<SurfaceCacheCardGpu> cards,
    uint cardCount,
    Texture2D<float4> finalLightingAtlas,
    SamplerState linearClampSampler
)
{
    float bestScore = -1.0e9f;
    float3 bestRadiance = 0.0f;

    for (uint i = 0u; i < cardCount; ++i)
    {
        SurfaceCacheCardGpu card = cards[i];
        if (card.atlasUvMinAndScale.z <= 0.0f || card.atlasUvMinAndScale.w <= 0.0f)
        {
            continue;
        }

        float2 cardUv = 0.0f;
        float linearDepth = 0.0f;
        if (!projectWorldToSurfaceCard(card, worldPos, cardUv, linearDepth))
        {
            continue;
        }

        float3 cardNormal = normalize(cross(card.worldAxisXAndHalfWidth.xyz, card.worldAxisYAndHalfHeight.xyz));
        float alignment = dot(cardNormal, worldNormal);
        if (alignment <= 0.1f)
        {
            continue;
        }

        float2 atlasUv = card.atlasUvMinAndScale.xy + saturate(cardUv) * card.atlasUvMinAndScale.zw;
        float4 lightingSample = finalLightingAtlas.SampleLevel(linearClampSampler, atlasUv, 0.0f);
        if (lightingSample.a <= 0.0f)
        {
            continue;
        }

        float score = alignment;
        if (score > bestScore)
        {
            bestScore = score;
            bestRadiance = lightingSample.rgb / lightingSample.a;   // Empty neighbor texels (a = 0) must not darken it.
        }
    }

    return bestRadiance;
}

/// @brief Samples the best-aligned resident surface card's `FinalLighting` radiance and outward normal at `worldPos`.
/// @details Identical selection to `evaluateSurfaceCacheRadianceAtWorldPos()`, additionally returning the chosen card's
///          unit outward world normal (useful for HZB and inline RayQuery hits that do not fetch vertex normals).
float3 evaluateSurfaceCacheHitAtWorldPos(
    float3 worldPos,
    float3 facingDir,
    StructuredBuffer<SurfaceCacheCardGpu> cards,
    uint cardCount,
    Texture2D<float4> finalLightingAtlas,
    SamplerState linearClampSampler,
    out float3 outCardNormal
)
{
    float bestScore = -1.0e9f;
    float3 bestRadiance = 0.0f;
    outCardNormal = facingDir;

    for (uint i = 0u; i < cardCount; ++i)
    {
        SurfaceCacheCardGpu card = cards[i];
        if (card.atlasUvMinAndScale.z <= 0.0f || card.atlasUvMinAndScale.w <= 0.0f)
        {
            continue;
        }

        float2 cardUv = 0.0f;
        float linearDepth = 0.0f;
        if (!projectWorldToSurfaceCard(card, worldPos, cardUv, linearDepth))
        {
            continue;
        }

        float3 cardNormal = normalize(cross(card.worldAxisXAndHalfWidth.xyz, card.worldAxisYAndHalfHeight.xyz));
        float alignment = dot(cardNormal, facingDir);
        if (alignment <= 0.1f)
        {
            continue;
        }

        float2 atlasUv = card.atlasUvMinAndScale.xy + saturate(cardUv) * card.atlasUvMinAndScale.zw;
        float4 lightingSample = finalLightingAtlas.SampleLevel(linearClampSampler, atlasUv, 0.0f);
        if (lightingSample.a <= 0.0f)
        {
            continue;
        }

        if (alignment > bestScore)
        {
            bestScore = alignment;
            bestRadiance = lightingSample.rgb / lightingSample.a;   // Empty neighbor texels (a = 0) must not darken it.
            outCardNormal = cardNormal;
        }
    }

    return bestRadiance;
}

/// @brief Builds a branchless right-handed orthonormal basis `(t, b, n)` from unit normal `n`.
void buildSurfaceCacheOrthonormalBasis(float3 n, out float3 t, out float3 b)
{
    float s = (n.z >= 0.0f) ? 1.0f : -1.0f;
    float a = -1.0f / (s + n.z);
    float c = n.x * n.y * a;
    t = float3(1.0f + s * n.x * n.x * a, s * c, -s * n.x);
    b = float3(c, s + n.y * n.y * a, -n.y);
}

/// @brief Maps uniform `u` in `[0, 1)^2` to a cosine-weighted hemisphere direction around unit `normal`.
float3 sampleCosineWeightedHemisphere(float2 u, float3 normal)
{
    float r = sqrt(saturate(u.x));
    float phi = 6.28318530718f * u.y;
    float x = r * cos(phi);
    float y = r * sin(phi);
    float z = sqrt(max(0.0f, 1.0f - u.x));

    float3 tangent;
    float3 bitangent;
    buildSurfaceCacheOrthonormalBasis(normal, tangent, bitangent);
    return normalize(tangent * x + bitangent * y + normal * z);
}

/// @brief Low-discrepancy R2 quasi-random sequence shifted by per-texel Cranley-Patterson seed.
float2 surfaceCacheR2Sequence(uint index, float2 seed)
{
    const float2 alpha = float2(0.7548776662466927f, 0.5698402909980532f);
    return frac(seed + alpha * (float)(index + 1u));
}

#endif   // GP_GI_SURFACE_CACHE_COMMON_HLSLI
