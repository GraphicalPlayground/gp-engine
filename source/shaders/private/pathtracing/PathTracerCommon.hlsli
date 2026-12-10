// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Path Tracer math, Owen-scrambled Sobol / blue-noise RNG, GGX VNDF / Diffuse / Transmission BSDFs, MIS & RR (RND-1402).

#ifndef GP_PATH_TRACER_COMMON_HLSLI
#define GP_PATH_TRACER_COMMON_HLSLI

static const float kPtPi    = 3.14159265358979323846f;
static const float kPtTwoPi = 6.28318530717958647692f;
static const float kPtInvPi = 0.31830988618379067154f;

// Feature flags mirroring `gp::renderer::PathTracerFlags`.
static const uint kPtFlagEnableMis             = (1u << 0u);
static const uint kPtFlagEnableRussianRoulette = (1u << 1u);
static const uint kPtFlagEnableTransmission    = (1u << 2u);
static const uint kPtFlagEnableNee             = (1u << 3u);

/// PCG 32-bit hash for decorrelated Owen scrambling & Cranley-Patterson blue-noise shifts.
uint ptPcgHash(uint v)
{
    uint state = v * 747796405u + 2891336453u;
    uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}

/// Laine-Karras permutation (bijection on `[0, 2^k)` for every `k` — propagates coarse low bits upward).
uint ptLaineKarrasPermutation(uint x, uint seed)
{
    x += seed;
    x ^= x * 0x6C50B47Cu;
    x ^= x * 0xB82F1E52u;
    x ^= x * 0xC7AFE638u;
    x ^= x * 0x8D22F6E6u;
    return x;
}

/// Owen-scrambled Van der Corput / Sobol 1D radical inverse in `[0, 1)`.
/// Note: `sampleIdx` has coarse strata in its low bits; Laine-Karras mixes low bits upward,
/// then `reversebits` places the stratified coarse bits into the MSBs of the output mantissa.
float ptSobol1D(uint sampleIdx, uint scrambleSeed)
{
    const uint scrambled = reversebits(ptLaineKarrasPermutation(sampleIdx, scrambleSeed));
    return float(scrambled >> 8u) * (1.0f / 16777216.0f);
}

/// Low-discrepancy Sobol + R2 Cranley-Patterson RNG state per pixel/sample.
struct PtRngState
{
    uint sampleIndex;
    uint pixelHash;
    uint dim;
};

PtRngState ptInitRng(uint pixelIdx, uint frameIndex, uint sppIdx, uint sppCount)
{
    PtRngState rng;
    rng.sampleIndex = frameIndex * max(sppCount, 1u) + sppIdx;
    rng.pixelHash = ptPcgHash(pixelIdx ^ ptPcgHash(frameIndex * 1664525u + 1013904223u));
    rng.dim = 0u;
    return rng;
}

float ptNextRand(inout PtRngState rng)
{
    const uint dimSeed = ptPcgHash(rng.pixelHash ^ (rng.dim * 0x9E3779B9u));
    rng.dim += 1u;
    return ptSobol1D(rng.sampleIndex, dimSeed);
}

/// Standard 2nd-dimension Sobol direction generator (MSB-first radical inverse).
uint ptSobolDim1Msb(uint index)
{
    uint r = 0u;
    uint v = 0x80000000u;
    while (index != 0u)
    {
        if ((index & 1u) != 0u)
        {
            r ^= v;
        }
        index >>= 1u;
        v ^= (v >> 1u);
    }
    return r;
}

float2 ptNextRand2D(inout PtRngState rng)
{
    const uint pairSeed = ptPcgHash(rng.pixelHash ^ (rng.dim * 0x9E3779B9u));
    const uint seed0 = ptPcgHash(pairSeed ^ 0xA511E9B3u);
    const uint seed1 = ptPcgHash(pairSeed ^ 0x63D83595u);
    rng.dim += 2u;

    // Shuffle sample index bijectively per 2D pair (padded Sobol), then evaluate Owen-scrambled (dim0, dim1).
    const uint shuffled = ptLaineKarrasPermutation(rng.sampleIndex, pairSeed);
    const uint x0 = reversebits(ptLaineKarrasPermutation(shuffled, seed0));
    const uint x1 = reversebits(ptLaineKarrasPermutation(reversebits(ptSobolDim1Msb(shuffled)), seed1));
    return float2(float(x0 >> 8u), float(x1 >> 8u)) * (1.0f / 16777216.0f);
}

/// Branchless Pixar orthonormal basis (Duff et al. 2017) from unit normal `N`.
void ptBuildOnb(float3 N, out float3 T, out float3 B)
{
    const float s = (N.z >= 0.0f) ? 1.0f : -1.0f;
    const float a = -rcp(s + N.z);
    const float b = N.x * N.y * a;
    T = float3(1.0f + s * N.x * N.x * a, s * b, -s * N.x);
    B = float3(b, s + N.y * N.y * a, -N.y);
}

float3 ptLocalToWorld(float3 localDir, float3 T, float3 B, float3 N)
{
    return normalize(localDir.x * T + localDir.y * B + localDir.z * N);
}

float3 ptWorldToLocal(float3 worldDir, float3 T, float3 B, float3 N)
{
    return float3(dot(worldDir, T), dot(worldDir, B), dot(worldDir, N));
}

/// Cosine-weighted hemisphere sampling in local space (`+Z` = normal).
float3 ptSampleCosineHemisphere(float2 u, out float outPdf)
{
    const float r = sqrt(saturate(u.x));
    const float phi = kPtTwoPi * u.y;
    const float x = r * cos(phi);
    const float y = r * sin(phi);
    const float z = sqrt(max(0.0f, 1.0f - u.x));
    outPdf = z * kPtInvPi;
    return float3(x, y, z);
}

/// Schlick Fresnel approximation.
float3 ptFresnelSchlick(float cosTheta, float3 F0)
{
    const float m = saturate(1.0f - cosTheta);
    const float m2 = m * m;
    return F0 + (1.0f - F0) * (m2 * m2 * m);
}

/// GGX normal distribution function `D(N, H)`.
float ptGgxD(float NoH, float alpha)
{
    const float a2 = alpha * alpha;
    const float d = (NoH * NoH) * (a2 - 1.0f) + 1.0f;
    return a2 / max(kPtPi * d * d, 1e-12f);
}

/// Smith-GGX height-correlated masking-shadowing function `G2`.
float ptGgxG2(float NoV, float NoL, float alpha)
{
    const float a2 = alpha * alpha;
    const float gv = NoL * sqrt(max(NoV * NoV * (1.0f - a2) + a2, 1e-12f));
    const float gl = NoV * sqrt(max(NoL * NoL * (1.0f - a2) + a2, 1e-12f));
    return (2.0f * NoL * NoV) / max(gv + gl, 1e-12f);
}

/// Smith-GGX G1 masking term for VNDF PDF.
float ptGgxG1(float NoV, float alpha)
{
    const float a2 = alpha * alpha;
    return (2.0f * NoV) / max(NoV + sqrt(max(a2 + (1.0f - a2) * NoV * NoV, 1e-12f)), 1e-12f);
}

/// Heitz GGX Visible Normal Distribution Function (VNDF) sampling in local space (`+Z` = normal).
float3 ptSampleGgxVndf(float3 Ve, float alpha, float2 u)
{
    const float3 Vh = normalize(float3(alpha * Ve.x, alpha * Ve.y, max(Ve.z, 1e-4f)));
    const float lensq = Vh.x * Vh.x + Vh.y * Vh.y;
    const float3 T1 = (lensq > 0.0f) ? (float3(-Vh.y, Vh.x, 0.0f) * rsqrt(lensq)) : float3(1.0f, 0.0f, 0.0f);
    const float3 T2 = cross(Vh, T1);

    const float r = sqrt(saturate(u.x));
    const float phi = kPtTwoPi * u.y;
    float t1 = r * cos(phi);
    float t2 = r * sin(phi);
    const float s = 0.5f * (1.0f + Vh.z);
    t2 = (1.0f - s) * sqrt(max(0.0f, 1.0f - t1 * t1)) + s * t2;

    const float3 Nh = t1 * T1 + t2 * T2 + sqrt(max(0.0f, 1.0f - t1 * t1 - t2 * t2)) * Vh;
    return normalize(float3(alpha * Nh.x, alpha * Nh.y, max(0.0f, Nh.z)));
}

/// Evaluates combined Lambertian diffuse + GGX specular BRDF and its sampling PDF.
void ptEvalStandardBsdf(
    float3 N,
    float3 V,
    float3 L,
    float3 albedo,
    float metallic,
    float roughness,
    out float3 outBrdf,
    out float outPdf
)
{
    const float NoV = max(dot(N, V), 1e-4f);
    const float NoL = max(dot(N, L), 0.0f);
    if (NoL <= 0.0f)
    {
        outBrdf = float3(0.0f, 0.0f, 0.0f);
        outPdf = 0.0f;
        return;
    }

    const float alpha = max(roughness * roughness, 0.002f);
    const float3 H = normalize(V + L);
    const float NoH = max(dot(N, H), 0.0f);
    const float VoH = max(dot(V, H), 0.0f);

    const float3 F0 = lerp(float3(0.04f, 0.04f, 0.04f), albedo, metallic);
    const float3 F = ptFresnelSchlick(VoH, F0);
    const float D = ptGgxD(NoH, alpha);
    const float G2 = ptGgxG2(NoV, NoL, alpha);

    const float3 spec = (D * G2 * F) / max(4.0f * NoV * NoL, 1e-7f);
    const float3 diff = (1.0f - F) * (1.0f - metallic) * albedo * kPtInvPi;
    outBrdf = diff + spec;

    const float specProb = clamp(lerp(0.15f, 0.95f, metallic), 0.05f, 0.95f);
    const float diffPdf = NoL * kPtInvPi;
    const float specPdf = (ptGgxG1(NoV, alpha) * D) / max(4.0f * NoV, 1e-7f);
    outPdf = lerp(diffPdf, specPdf, specProb);
}

/// Power-heuristic Multiple Importance Sampling weight (`beta = 2`).
float ptPowerHeuristic(float pdfA, float pdfB)
{
    const float a2 = pdfA * pdfA;
    const float b2 = pdfB * pdfB;
    return (a2 + b2 > 1e-16f) ? (a2 / (a2 + b2)) : 0.0f;
}

#endif // GP_PATH_TRACER_COMMON_HLSLI
