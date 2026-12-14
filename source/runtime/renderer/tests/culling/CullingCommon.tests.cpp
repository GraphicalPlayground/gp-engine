// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "../support/RendererTestRHI.hpp"
#include "../support/ShaderProbe.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "maths/base/Arithmetic.hpp"
#include <cmath>
#include <gtest/gtest.h>

// Tests of `/Engine/RenderCore/culling/CullingCommon.hlsli`, the sphere tests shared by instance culling, cluster
// culling and cluster DAG traversal. The shipped HLSL runs through `CullingCommonProbe.hlsl`.
//
// View: camera at the origin looking down -Z, 90 degree FOV, square 64 x 64 viewport, infinite Reverse-Z projection
// with near 0.1 (`ndc = (x, y, 0.1) / -z`). The 16 x 16 HZB stores occluder depth 0.5 (an occluder at z = -0.2) over
// its left half (`x < 0`) and nothing (depth 0) over its right half, in every mip; its 1 x 1 mip is the minimum, 0.

namespace gp::renderer::tests
{

namespace
{

constexpr gp::UInt32 kInputsPerCase = 22u;
constexpr gp::Float32 kNear = 0.1f;
constexpr gp::Float32 kViewportSize = 64.0f;
constexpr gp::UInt32 kHzbSize = 16u;
constexpr gp::UInt32 kHzbMipCount = 5u;
constexpr gp::Float32 kInvSqrt2 = 0.70710678f;

/// @brief Row-major view-projection of the test view (`clip = M * float4(p, 1)`).
constexpr gp::Float32 kViewProj[4][4] = {
    { 1.0f, 0.0f,  0.0f,  0.0f },
    { 0.0f, 1.0f,  0.0f,  0.0f },
    { 0.0f, 0.0f,  0.0f, kNear },
    { 0.0f, 0.0f, -1.0f,  0.0f },
};

/// @brief Inward frustum planes of the test view (left, right, bottom, top, near, far).
constexpr gp::Float32 kFrustumPlanes[6][4] = {
    {  kInvSqrt2,       0.0f, -kInvSqrt2,   0.0f },
    { -kInvSqrt2,       0.0f, -kInvSqrt2,   0.0f },
    {       0.0f,  kInvSqrt2, -kInvSqrt2,   0.0f },
    {       0.0f, -kInvSqrt2, -kInvSqrt2,   0.0f },
    {       0.0f,       0.0f,      -1.0f, -kNear },
    {       0.0f,       0.0f,       1.0f, 100.0f },
};

/// @brief One culling probe case. Expectations are hand-computed; `-1` leaves the result to the CPU oracle only.
struct CullingCase
{
    gp::Float32 center[3];
    gp::Float32 radius;
    gp::Float32 coneAxis[3];
    gp::Float32 coneCutoff;
    gp::Float32 transformRows[3][4];
    gp::Float32 hzbMaxMip;
    gp::Int32 expectInFrustum;
    gp::Int32 expectBackfacing;
    gp::Int32 expectSubpixel;
    gp::Int32 expectOccluded;
};

/// @brief Returns a case with an identity transform, no usable cone, the full HZB chain, and no expectations.
/// @param[in] x Center X.
/// @param[in] y Center Y.
/// @param[in] z Center Z.
/// @param[in] radius Sphere radius.
/// @return Case.
[[nodiscard]] CullingCase
    makeCase(const gp::Float32 x, const gp::Float32 y, const gp::Float32 z, const gp::Float32 radius) noexcept
{
    CullingCase c{};
    c.center[0] = x;
    c.center[1] = y;
    c.center[2] = z;
    c.radius = radius;
    c.coneAxis[2] = 1.0f;
    c.coneCutoff = 1.0f;
    c.transformRows[0][0] = 1.0f;
    c.transformRows[1][1] = 1.0f;
    c.transformRows[2][2] = 1.0f;
    c.hzbMaxMip = static_cast<gp::Float32>(kHzbMipCount - 1u);
    c.expectInFrustum = -1;
    c.expectBackfacing = -1;
    c.expectSubpixel = -1;
    c.expectOccluded = -1;
    return c;
}

/// @brief Sets the four expectations of a case.
/// @param[in,out] c Case.
/// @param[in] inFrustum Expected `isSphereInFrustum`.
/// @param[in] backfacing Expected `isConeBackfacing`.
/// @param[in] subpixel Expected `isSphereSubpixel`.
/// @param[in] occluded Expected `isSphereOccludedByHZB`.
void expect(
    CullingCase& c,
    const gp::Int32 inFrustum,
    const gp::Int32 backfacing,
    const gp::Int32 subpixel,
    const gp::Int32 occluded
) noexcept
{
    c.expectInFrustum = inFrustum;
    c.expectBackfacing = backfacing;
    c.expectSubpixel = subpixel;
    c.expectOccluded = occluded;
}

/// @brief CPU oracle of `isSphereInFrustum`.
/// @param[in] c Case.
/// @return True when the sphere touches the inside of every plane.
[[nodiscard]] bool referenceInFrustum(const CullingCase& c) noexcept
{
    for (const gp::Float32(&plane)[4]: kFrustumPlanes)
    {
        const gp::Float32 distance =
            c.center[0] * plane[0] + c.center[1] * plane[1] + c.center[2] * plane[2] + plane[3];
        if (distance < -c.radius)
        {
            return false;
        }
    }
    return true;
}

/// @brief Cross product.
/// @param[in] a First vector.
/// @param[in] b Second vector.
/// @param[out] out Receives `a x b`.
void cross3(const gp::Float32 (&a)[3], const gp::Float32 (&b)[3], gp::Float32 (&out)[3]) noexcept
{
    out[0] = a[1] * b[2] - a[2] * b[1];
    out[1] = a[2] * b[0] - a[0] * b[2];
    out[2] = a[0] * b[1] - a[1] * b[0];
}

/// @brief CPU oracle of `isConeBackfacing` (camera at the origin).
/// @param[in] c Case.
/// @return True when the whole normal cone faces away from the camera.
[[nodiscard]] bool referenceBackfacing(const CullingCase& c) noexcept
{
    if (c.coneCutoff >= 0.9999f)
    {
        return false;
    }
    gp::Float32 cols[3][3] = {};
    for (gp::UInt32 col = 0u; col < 3u; ++col)
    {
        for (gp::UInt32 row = 0u; row < 3u; ++row)
        {
            cols[col][row] = c.transformRows[row][col];
        }
    }
    gp::Float32 c12[3] = {};
    gp::Float32 c20[3] = {};
    gp::Float32 c01[3] = {};
    cross3(cols[1], cols[2], c12);
    cross3(cols[2], cols[0], c20);
    cross3(cols[0], cols[1], c01);
    const gp::Float32 det = cols[0][0] * c12[0] + cols[0][1] * c12[1] + cols[0][2] * c12[2];
    if (det <= 1.0e-6f)
    {
        return false;
    }
    gp::Float32 axis[3] = {};
    for (gp::UInt32 k = 0u; k < 3u; ++k)
    {
        axis[k] = c12[k] * c.coneAxis[0] + c20[k] * c.coneAxis[1] + c01[k] * c.coneAxis[2];
    }
    const gp::Float32 axisLength = std::sqrt(axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2]);
    if (axisLength <= 1.0e-6f)
    {
        return false;
    }
    const gp::Float32 viewDistance =
        std::sqrt(c.center[0] * c.center[0] + c.center[1] * c.center[1] + c.center[2] * c.center[2]);
    if (viewDistance <= c.radius)
    {
        return false;
    }
    const gp::Float32 along = (c.center[0] * axis[0] + c.center[1] * axis[1] + c.center[2] * axis[2]) / axisLength;
    return along >= c.coneCutoff * viewDistance + c.radius;
}

/// @brief CPU oracle of `isSphereSubpixel`.
/// @param[in] c Case.
/// @return True when the projected box covers no pixel center.
[[nodiscard]] bool referenceSubpixel(const CullingCase& c) noexcept
{
    gp::Float32 minNdc[2] = { 1.0e9f, 1.0e9f };
    gp::Float32 maxNdc[2] = { -1.0e9f, -1.0e9f };
    for (gp::UInt32 corner = 0u; corner < 8u; ++corner)
    {
        const gp::Float32 p[3] = {
            c.center[0] + ((corner & 1u) != 0u ? c.radius : -c.radius),
            c.center[1] + ((corner & 2u) != 0u ? c.radius : -c.radius),
            c.center[2] + ((corner & 4u) != 0u ? c.radius : -c.radius),
        };
        const gp::Float32 w = -p[2];
        if (w <= 0.001f)
        {
            return false;
        }
        for (gp::UInt32 axis = 0u; axis < 2u; ++axis)
        {
            minNdc[axis] = gp::math::min(minNdc[axis], p[axis] / w);
            maxNdc[axis] = gp::math::max(maxNdc[axis], p[axis] / w);
        }
    }
    // ndc -> uv flips Y, so the Y extent swaps ends; the covered pixel range is the same either way.
    const gp::Float32 minPx[2] = { (minNdc[0] * 0.5f + 0.5f) * kViewportSize,
                                   (0.5f - maxNdc[1] * 0.5f) * kViewportSize };
    const gp::Float32 maxPx[2] = { (maxNdc[0] * 0.5f + 0.5f) * kViewportSize,
                                   (0.5f - minNdc[1] * 0.5f) * kViewportSize };
    return std::floor(maxPx[0] - 0.5f) < std::ceil(minPx[0] - 0.5f) ||
           std::floor(maxPx[1] - 0.5f) < std::ceil(minPx[1] - 0.5f);
}

/// @brief Builds the case table.
/// @return Cases with their hand-computed expectations.
[[nodiscard]] gp::Vector<CullingCase> makeCases()
{
    gp::Vector<CullingCase> cases{};

    // 0: small sphere behind the left-half occluder, normals pointing away from the camera.
    CullingCase c = makeCase(-3.0f, 0.0f, -10.0f, 0.2f);
    c.coneAxis[2] = -1.0f;
    c.coneCutoff = 0.5f;
    expect(c, 1, 1, -1, 1);
    cases.pushBack(c);

    // 1: same sphere mirrored to the empty right half, normals facing the camera.
    c = makeCase(3.0f, 0.0f, -10.0f, 0.2f);
    c.coneCutoff = 0.5f;
    expect(c, 1, 0, -1, 0);
    cases.pushBack(c);

    // 2: in front of the occluder (nearest depth 0.71 > 0.5): visible; cutoff 0.9999 means "no cone".
    c = makeCase(-0.03f, 0.0f, -0.15f, 0.01f);
    c.coneAxis[2] = -1.0f;
    c.coneCutoff = 0.9999f;
    expect(c, 1, 0, -1, 0);
    cases.pushBack(c);

    // 3: crosses the near plane: never subpixel, never occluded.
    c = makeCase(0.0f, 0.0f, -0.1f, 0.2f);
    expect(c, 1, 0, 0, 0);
    cases.pushBack(c);

    // 4: spans both halves: the mip-2 taps see the empty right half.
    c = makeCase(0.0f, 0.0f, -10.0f, 2.0f);
    expect(c, 1, 0, 0, 0);
    cases.pushBack(c);

    // 5: 3.4-texel footprint inside the left half: tested at mip 2, occluded.
    c = makeCase(-4.0f, 0.0f, -10.0f, 1.5f);
    expect(c, 1, 0, 0, 1);
    cases.pushBack(c);

    // 6: 8-texel footprint with only mips 0..1: 4 taps cannot cover it, so it is kept.
    c = makeCase(-4.0f, 0.0f, -6.0f, 2.0f);
    c.hzbMaxMip = 1.0f;
    expect(c, 1, 0, 0, 0);
    cases.pushBack(c);

    // 7: same sphere with the full chain: tested at mip 3, occluded.
    c = makeCase(-4.0f, 0.0f, -6.0f, 2.0f);
    expect(c, 1, 0, 0, 1);
    cases.pushBack(c);

    // 8: right of the frustum.
    c = makeCase(20.0f, 0.0f, -10.0f, 1.0f);
    expect(c, 0, 0, -1, 0);
    cases.pushBack(c);

    // 9: past the far plane (its taps straddle both halves, so the HZB keeps it).
    c = makeCase(0.0f, 0.0f, -200.0f, 1.0f);
    expect(c, 0, 0, -1, 0);
    cases.pushBack(c);

    // 10: behind the camera.
    c = makeCase(0.0f, 0.0f, 10.0f, 1.0f);
    expect(c, 0, 0, 0, 0);
    cases.pushBack(c);

    // 11: far and tiny: covers no pixel center.
    c = makeCase(0.0f, 0.0f, -50.0f, 0.001f);
    expect(c, 1, 0, 1, -1);
    cases.pushBack(c);

    // 12: far and tiny, centered on pixel (32, 31)'s center: covers it.
    c = makeCase(0.78125f, -0.78125f, -50.0f, 0.01f);
    expect(c, 1, 0, 0, 0);
    cases.pushBack(c);

    // 13: case 0 under a mirroring transform: the cone test refuses to decide.
    c = cases[0];
    c.transformRows[0][0] = -1.0f;
    expect(c, 1, 0, -1, 1);
    cases.pushBack(c);

    // 14: non-uniform scale: only the cofactor-transformed axis points away from the camera.
    c = makeCase(0.0f, 0.0f, -10.0f, 0.5f);
    c.transformRows[0][0] = 4.0f;
    c.transformRows[2][2] = 0.25f;
    c.coneAxis[0] = kInvSqrt2;
    c.coneAxis[2] = -kInvSqrt2;
    c.coneCutoff = 0.5f;
    expect(c, 1, 1, 0, 0);
    cases.pushBack(c);

    // 15: camera inside the sphere.
    c = makeCase(0.0f, 0.0f, -0.5f, 1.0f);
    c.coneAxis[2] = -1.0f;
    c.coneCutoff = 0.5f;
    expect(c, 1, 0, 0, 0);
    cases.pushBack(c);

    return cases;
}

}   // namespace

/// @brief Each of the four shared tests matches its hand-computed result on every case, and the frustum, cone and
///        subpixel tests match their CPU oracles.
TEST(CullingCommonTest, SphereTestsMatchExpectationsOnVulkan)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(rhi::kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }

    gp::Vector<gp::Float32> hzbTexels{};
    for (gp::UInt32 mip = 0u; mip < kHzbMipCount; ++mip)
    {
        const gp::UInt32 size = kHzbSize >> mip;
        for (gp::UInt32 y = 0u; y < size; ++y)
        {
            for (gp::UInt32 x = 0u; x < size; ++x)
            {
                hzbTexels.pushBack((size > 1u && x < size / 2u) ? 0.5f : 0.0f);
            }
        }
    }
    const rhi::resource::TextureRef hzb =
        createShaderProbeTexture("ProbeHZB", kHzbSize, kHzbSize, rhi::PixelFormat::R32_Float, hzbTexels, kHzbMipCount);
    ASSERT_TRUE(hzb.isValid());
    const rhi::pipeline::SamplerStateRef pointClamp = rhi::getDynamicRHI()->createSamplerState(
        rhi::pipeline::SamplerStateDesc(
            rhi::pipeline::SamplerFilter::Point,
            rhi::pipeline::SamplerAddressMode::Clamp,
            rhi::pipeline::SamplerAddressMode::Clamp,
            rhi::pipeline::SamplerAddressMode::Clamp
        )
    );
    ASSERT_TRUE(pointClamp.isValid());

    const gp::Vector<CullingCase> cases = makeCases();
    gp::Vector<gp::Float32> inputs{};
    for (const CullingCase& c: cases)
    {
        appendFloat4(inputs, c.center[0], c.center[1], c.center[2], c.radius);
        appendFloat4(inputs, c.coneAxis[0], c.coneAxis[1], c.coneAxis[2], c.coneCutoff);
        for (const gp::Float32(&row)[4]: c.transformRows)
        {
            appendFloat4(inputs, row[0], row[1], row[2], row[3]);
        }
        for (gp::UInt32 matrix = 0u; matrix < 2u; ++matrix)
        {
            for (const gp::Float32(&row)[4]: kViewProj)
            {
                appendFloat4(inputs, row[0], row[1], row[2], row[3]);
            }
        }
        for (const gp::Float32(&plane)[4]: kFrustumPlanes)
        {
            appendFloat4(inputs, plane[0], plane[1], plane[2], plane[3]);
        }
        appendFloat4(inputs, 0.0f, 0.0f, 0.0f);
        appendFloat4(inputs, kViewportSize, kViewportSize, static_cast<gp::Float32>(kHzbSize), kHzbSize);
        appendFloat4(inputs, c.hzbMaxMip);
    }
    rhi::resource::Texture* const textures[1] = { hzb.get() };
    ShaderProbeDesc desc{};
    desc.path = "/Engine/RendererTests/culling/CullingCommonProbe.hlsl";
    desc.caseCount = static_cast<gp::UInt32>(cases.size());
    desc.inputsPerCase = kInputsPerCase;
    desc.resultsPerCase = 1u;
    desc.textures = gp::ConstVectorView<rhi::resource::Texture*>(textures, 1u);
    desc.sampler = pointClamp.get();
    gp::Vector<gp::Float32> results{};
    ASSERT_TRUE(runShaderProbe(desc, inputs, results));

    for (gp::UInt32 i = 0u; i < desc.caseCount; ++i)
    {
        const CullingCase& c = cases[i];
        const bool inFrustum = results[i * 4u] != 0.0f;
        const bool backfacing = results[i * 4u + 1u] != 0.0f;
        const bool subpixel = results[i * 4u + 2u] != 0.0f;
        const bool occluded = results[i * 4u + 3u] != 0.0f;

        EXPECT_EQ(inFrustum, referenceInFrustum(c)) << "isSphereInFrustum oracle, case " << i;
        EXPECT_EQ(backfacing, referenceBackfacing(c)) << "isConeBackfacing oracle, case " << i;
        EXPECT_EQ(subpixel, referenceSubpixel(c)) << "isSphereSubpixel oracle, case " << i;
        if (c.expectInFrustum >= 0)
        {
            EXPECT_EQ(inFrustum, c.expectInFrustum != 0) << "isSphereInFrustum, case " << i;
        }
        if (c.expectBackfacing >= 0)
        {
            EXPECT_EQ(backfacing, c.expectBackfacing != 0) << "isConeBackfacing, case " << i;
        }
        if (c.expectSubpixel >= 0)
        {
            EXPECT_EQ(subpixel, c.expectSubpixel != 0) << "isSphereSubpixel, case " << i;
        }
        if (c.expectOccluded >= 0)
        {
            EXPECT_EQ(occluded, c.expectOccluded != 0) << "isSphereOccludedByHZB, case " << i;
        }
    }
}

}   // namespace gp::renderer::tests
