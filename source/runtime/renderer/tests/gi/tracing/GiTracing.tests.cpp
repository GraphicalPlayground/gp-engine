// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "../../support/EnergyLutTestBuilder.hpp"
#include "../../support/RendererTestRHI.hpp"
#include "../../support/TestShaderCompiler.hpp"
#include "commands/CommandListImmediate.hpp"
#include "containers/arrays/Vector.hpp"
#include "CoreMinimal.hpp"
#include "device/DynamicRHI.hpp"
#include "device/RHIGlobals.hpp"
#include "geometry/MeshCardsLayout.hpp"
#include "geometry/MeshLayout.hpp"
#include "geometry/MeshSdfLayout.hpp"
#include "geometry/VertexPacking.hpp"
#include "geometry/VertexStreams.hpp"
#include "gi/sdf/GlobalSdfClipmap.hpp"
#include "gi/sdf/MeshSdfAtlas.hpp"
#include "gi/sdf/MeshSdfTypes.hpp"
#include "gi/surfacecache/SurfaceCacheAtlas.hpp"
#include "gi/surfacecache/SurfaceCacheTypes.hpp"
#include "gi/tracing/GiTracingTypes.hpp"
#include "maths/base/Arithmetic.hpp"
#include "maths/matrix/Matrix3x4.hpp"
#include "maths/matrix/Matrix4x4.hpp"
#include "maths/vector/Vector3.hpp"
#include "maths/vector/Vector4.hpp"
#include "memory/Memory.hpp"
#include "pipeline/ComputePipelineState.hpp"   // IWYU pragma: keep
#include "pipeline/SamplerStateDesc.hpp"
#include "resources/Buffer.hpp"                // IWYU pragma: keep
#include "resources/BufferCreateDesc.hpp"
#include "resources/GpuResourceManager.hpp"
#include "resources/MeshUploadDesc.hpp"
#include "resources/Texture.hpp"   // IWYU pragma: keep
#include "resources/TextureCreateDesc.hpp"
#include "scene/GpuMatrixPacking.hpp"
#include "scene/GpuScene.hpp"
#include "scene/PackedTransform.hpp"
#include "scene/RayTracingSceneManager.hpp"
#include "scene/RenderScene.hpp"
#include "shaders/ComputeShader.hpp"   // IWYU pragma: keep
#include "shaders/ShaderParameters.hpp"
#include "sync/TransitionDesc.hpp"
#include "views/ShaderResourceView.hpp"    // IWYU pragma: keep
#include "views/UnorderedAccessView.hpp"   // IWYU pragma: keep
#include "views/ViewDesc.hpp"
#include <cmath>
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

/// @brief `$Globals` matching `GlobalSdfCompose.hlsl`.
struct GlobalSdfComposeGlobals
{
    Clipmap3DLevelGpuData level{};
    gp::UInt32 slabMin[4]{};
    gp::UInt32 slabMax[4]{};
    gp::UInt32 atlasParams[4]{};
};

static_assert(sizeof(GlobalSdfComposeGlobals) == 112u, "Must match GlobalSdfCompose.hlsl $Globals.");

/// @brief `$Globals` matching `SurfaceCacheCapture.hlsl`.
struct SurfaceCacheCaptureGlobals
{
    gp::UInt32 tileRect[4]{};
    gp::Float32 surfaceAlbedo[4]{};
    gp::Float32 surfaceNormalAndDepth[4]{};
    gp::Float32 surfaceEmissive[4]{};
};

static_assert(sizeof(SurfaceCacheCaptureGlobals) == 64u, "Must match SurfaceCacheCapture.hlsl $Globals.");

/// @brief `$Globals` matching `SurfaceCacheDirectLighting.hlsl`.
struct SurfaceCacheDirectLightingGlobals
{
    gp::UInt32 atlasAndCardParams[4]{};
    gp::UInt32 sdfParams[4]{};
    SurfaceCacheDirectionalLightGpu light{};
    Clipmap3DLevelGpuData levels[kClipmap3DMaxLevels]{};
};

static_assert(sizeof(SurfaceCacheDirectLightingGlobals) == 592u);

/// @brief `$Globals` matching `GiTraceDispatch.hlsl` (`GP_GI_TRACE_ENTRY_HZB`).
struct GiTraceHzbDispatchGlobals
{
    gp::UInt32 traceCounts[4]{};
    gp::Float32 skyRadiance[4]{};
    GiHzbTraceParamsGpu hzbParams{};
};

static_assert(sizeof(GiTraceHzbDispatchGlobals) == 192u, "Must match GiTraceDispatch.hlsl HZB $Globals.");

/// @brief `$Globals` matching `GiTraceDispatch.hlsl` (`GP_GI_TRACE_ENTRY_GLOBAL_SDF`).
struct GiTraceGlobalSdfDispatchGlobals
{
    gp::UInt32 traceCounts[4]{};
    gp::Float32 skyRadiance[4]{};
    Clipmap3DLevelGpuData levels[kClipmap3DMaxLevels]{};
};

static_assert(sizeof(GiTraceGlobalSdfDispatchGlobals) == 544u, "Must match GiTraceDispatch.hlsl GlobalSDF $Globals.");

/// @brief `$Globals` matching `GiTraceDispatch.hlsl` (`GP_GI_TRACE_ENTRY_HWRT`).
struct GiTraceHwrtDispatchGlobals
{
    gp::UInt32 traceCounts[4]{};
    gp::Float32 skyRadiance[4]{};
};

static_assert(sizeof(GiTraceHwrtDispatchGlobals) == 32u, "Must match GiTraceDispatch.hlsl HWRT $Globals.");

[[nodiscard]] gp::Float32
    evalBoxSdf(const math::Vector3F& p, const gp::Float32 hx, const gp::Float32 hy, const gp::Float32 hz) noexcept
{
    const gp::Float32 qx = std::fabs(p.x) - hx;
    const gp::Float32 qy = std::fabs(p.y) - hy;
    const gp::Float32 qz = std::fabs(p.z) - hz;
    const gp::Float32 ox = gp::math::max(qx, 0.0f);
    const gp::Float32 oy = gp::math::max(qy, 0.0f);
    const gp::Float32 oz = gp::math::max(qz, 0.0f);
    const gp::Float32 outside = std::sqrt(ox * ox + oy * oy + oz * oz);
    const gp::Float32 inside = gp::math::min(gp::math::max(qx, gp::math::max(qy, qz)), 0.0f);
    return outside + inside;
}

[[nodiscard]] gp::Vector<gp::UInt8> buildBoxSdfChunk(
    const gp::UInt32 brickEdge,
    const gp::Float32 halfExtent,
    const gp::Float32 narrowBandVoxels,
    const gp::Float32 hx,
    const gp::Float32 hy,
    const gp::Float32 hz
) noexcept
{
    using rendercore::kMeshSdfBrickDim;
    using rendercore::kMeshSdfBrickVoxelCount;
    using rendercore::kMeshSdfInvalidBrick;
    using rendercore::kMeshSdfSolidInsideBrick;

    const gp::UInt32 dim = brickEdge * kMeshSdfBrickDim;
    const gp::Float32 voxelSize = (2.0f * halfExtent) / static_cast<gp::Float32>(dim);
    const gp::Float32 band = narrowBandVoxels * voxelSize;

    gp::Vector<gp::UInt32> indirection{};
    gp::Vector<gp::UInt8> bricks{};
    gp::UInt8 tempBrick[kMeshSdfBrickVoxelCount]{};
    gp::UInt32 residentCount = 0u;

    for (gp::UInt32 bz = 0u; bz < brickEdge; ++bz)
    {
        for (gp::UInt32 by = 0u; by < brickEdge; ++by)
        {
            for (gp::UInt32 bx = 0u; bx < brickEdge; ++bx)
            {
                bool allOutside = true;
                bool allInside = true;

                for (gp::UInt32 lz = 0u; lz < kMeshSdfBrickDim; ++lz)
                {
                    const gp::Float32 wz =
                        -halfExtent + (static_cast<gp::Float32>(bz * kMeshSdfBrickDim + lz) + 0.5f) * voxelSize;
                    for (gp::UInt32 ly = 0u; ly < kMeshSdfBrickDim; ++ly)
                    {
                        const gp::Float32 wy =
                            -halfExtent + (static_cast<gp::Float32>(by * kMeshSdfBrickDim + ly) + 0.5f) * voxelSize;
                        for (gp::UInt32 lx = 0u; lx < kMeshSdfBrickDim; ++lx)
                        {
                            const gp::Float32 wx =
                                -halfExtent + (static_cast<gp::Float32>(bx * kMeshSdfBrickDim + lx) + 0.5f) * voxelSize;
                            const gp::Float32 d = evalBoxSdf(math::Vector3F{ wx, wy, wz }, hx, hy, hz);
                            const gp::UInt8 q = rendercore::encodeMeshSdfDistance(d, band);
                            tempBrick[(lz * kMeshSdfBrickDim + ly) * kMeshSdfBrickDim + lx] = q;
                            if (q < 255u)
                            {
                                allOutside = false;
                            }
                            if (q > 0u)
                            {
                                allInside = false;
                            }
                        }
                    }
                }

                if (allOutside)
                {
                    indirection.pushBack(kMeshSdfInvalidBrick);
                }
                else if (allInside)
                {
                    indirection.pushBack(kMeshSdfSolidInsideBrick);
                }
                else
                {
                    indirection.pushBack(residentCount);
                    bricks.append(tempBrick, kMeshSdfBrickVoxelCount);
                    ++residentCount;
                }
            }
        }
    }

    rendercore::MeshSdfHeader header{};
    header.localBoundsMin[0] = -halfExtent;
    header.localBoundsMin[1] = -halfExtent;
    header.localBoundsMin[2] = -halfExtent;
    header.narrowBandHalfWidth = band;
    header.localBoundsMax[0] = halfExtent;
    header.localBoundsMax[1] = halfExtent;
    header.localBoundsMax[2] = halfExtent;
    header.mipCount = 1u;
    header.totalIndirectionCount = static_cast<gp::UInt32>(indirection.size());
    header.totalBrickCount = residentCount;

    rendercore::MeshSdfMipHeader mip0{};
    mip0.brickCount[0] = brickEdge;
    mip0.brickCount[1] = brickEdge;
    mip0.brickCount[2] = brickEdge;
    mip0.firstIndirectionOffset = 0u;
    mip0.firstBrickIndex = 0u;
    mip0.residentBrickCount = residentCount;
    mip0.voxelSize = voxelSize;

    gp::Vector<gp::UInt8> outBytes{};
    const gp::USize totalBytes =
        sizeof(header) + sizeof(mip0) + indirection.size() * sizeof(gp::UInt32) + bricks.size();
    outBytes.resize(totalBytes, 0u);
    gp::UInt8* dst = outBytes.data();
    gp::memory::copyMemory(dst, &header, sizeof(header));
    dst += sizeof(header);
    gp::memory::copyMemory(dst, &mip0, sizeof(mip0));
    dst += sizeof(mip0);
    gp::memory::copyMemory(dst, indirection.data(), indirection.size() * sizeof(gp::UInt32));
    dst += indirection.size() * sizeof(gp::UInt32);
    if (!bricks.isEmpty())
    {
        gp::memory::copyMemory(dst, bricks.data(), bricks.size());
    }
    return outBytes;
}

[[nodiscard]] gp::Vector<gp::UInt8> makeSingleAxisCardChunk(
    const rendercore::MeshCardAxis axis, const gp::Float32 halfW, const gp::Float32 halfH, const gp::Float32 halfD
) noexcept
{
    rendercore::MeshCardsHeader header{};
    header.localBoundsMin[0] = -halfW;
    header.localBoundsMin[1] = -halfH;
    header.localBoundsMin[2] = -halfD;
    header.localBoundsMax[0] = halfW;
    header.localBoundsMax[1] = halfH;
    header.localBoundsMax[2] = halfD;
    header.cardCount = 1u;
    header.cardAxisMask = 1u << static_cast<gp::UInt32>(axis);

    rendercore::MeshCardDesc card{};
    card.localExtent[0] = halfW;
    card.localExtent[1] = halfH;
    card.localExtent[2] = halfD;
    card.axisDirection = static_cast<gp::UInt32>(axis);
    card.surfaceAreaWeight = 4.0f * halfW * halfH;

    gp::Vector<gp::UInt8> bytes{};
    bytes.resize(sizeof(header) + sizeof(card), 0u);
    gp::memory::copyMemory(bytes.data(), &header, sizeof(header));
    gp::memory::copyMemory(bytes.data() + sizeof(header), &card, sizeof(card));
    return bytes;
}

[[nodiscard]] GlobalSdfInstanceGpu makeTranslatedSdfInstance(
    const gp::UInt32 meshSdfIndex, const math::Vector3F& center, const gp::Float32 halfExtent
) noexcept
{
    GlobalSdfInstanceGpu inst{};
    inst.localFromWorld = rendercore::toPackedTransform(math::Matrix3x4F::translation(-center.x, -center.y, -center.z));
    inst.worldBoundsMin[0] = center.x - halfExtent;
    inst.worldBoundsMin[1] = center.y - halfExtent;
    inst.worldBoundsMin[2] = center.z - halfExtent;
    inst.localToWorldScale = 1.0f;
    inst.worldBoundsMax[0] = center.x + halfExtent;
    inst.worldBoundsMax[1] = center.y + halfExtent;
    inst.worldBoundsMax[2] = center.z + halfExtent;
    inst.meshSdfIndex = meshSdfIndex;
    return inst;
}

/// @brief Uploads a 2-triangle quad mesh into `GpuResourceManager` for TLAS/BLAS construction.
[[nodiscard]] MeshHandle createWorldQuadMesh(
    GpuResourceManager& resources,
    const rendercore::VertexPosition positions[4],
    const math::Vector3F& normal,
    const math::Vector3F& tangent
) noexcept
{
    const rendercore::VertexTangentFrame tf = rendercore::packTangentFrame(normal, tangent, 1.0f);
    const rendercore::VertexTangentFrame tangentFrames[4] = { tf, tf, tf, tf };
    const rendercore::UVScaleBias uvSb{ 1.0f, 1.0f, 0.0f, 0.0f };
    const rendercore::VertexUV uvs[4] = {
        rendercore::packUV({ 0.0f, 0.0f }, uvSb),
        rendercore::packUV({ 1.0f, 0.0f }, uvSb),
        rendercore::packUV({ 1.0f, 1.0f }, uvSb),
        rendercore::packUV({ 0.0f, 1.0f }, uvSb),
    };
    const gp::UInt32 indices[6] = { 0u, 1u, 2u, 0u, 2u, 3u };

    rendercore::MeshLayoutHeader layout{};
    layout.vertexCount = 4u;
    layout.indexCount = 6u;
    layout.lodCount = 1u;
    layout.sectionCount = 1u;
    layout.indexFormat = rendercore::IndexFormat::UInt32;
    layout.streams = rendercore::VertexStreamMask::Position | rendercore::VertexStreamMask::TangentFrame |
                     rendercore::VertexStreamMask::UV0;
    layout.bounds.center = { 0.0f, 0.0f, 0.0f };
    layout.bounds.extent = { 5.0f, 5.0f, 5.0f };
    layout.bounds.sphereRadius = 8.0f;

    rendercore::MeshLod lod{};
    lod.indexCount = 6u;
    lod.vertexCount = 4u;
    lod.sectionCount = 1u;

    rendercore::MeshSection sec{};
    sec.indexCount = 6u;
    sec.uv0ScaleBias = uvSb;

    MeshUploadDesc upload{};
    upload.layout = layout;
    upload.lods = gp::ConstVectorView<rendercore::MeshLod>(&lod, 1u);
    upload.sections = gp::ConstVectorView<rendercore::MeshSection>(&sec, 1u);
    upload.vertexStreams[static_cast<gp::UInt32>(rendercore::VertexStream::Position)] = gp::ConstVectorView<gp::UInt8>(
        reinterpret_cast<const gp::UInt8*>(positions), sizeof(rendercore::VertexPosition) * 4u
    );
    upload.vertexStreams[static_cast<gp::UInt32>(rendercore::VertexStream::TangentFrame)] =
        gp::ConstVectorView<gp::UInt8>(reinterpret_cast<const gp::UInt8*>(tangentFrames), sizeof(tangentFrames));
    upload.vertexStreams[static_cast<gp::UInt32>(rendercore::VertexStream::UV0)] =
        gp::ConstVectorView<gp::UInt8>(reinterpret_cast<const gp::UInt8*>(uvs), sizeof(uvs));
    upload.indices = gp::ConstVectorView<gp::UInt8>(reinterpret_cast<const gp::UInt8*>(indices), sizeof(indices));
    return resources.createMesh(upload);
}

[[nodiscard]] GiTraceRayGpu makeTraceRay(
    const math::Vector3F& origin, const math::Vector3F& dir, const gp::Float32 tMin, const gp::Float32 tMax
) noexcept
{
    const math::Vector3F unitDir = dir.getSafeNormal();
    GiTraceRayGpu r{};
    r.originAndTMin[0] = origin.x;
    r.originAndTMin[1] = origin.y;
    r.originAndTMin[2] = origin.z;
    r.originAndTMin[3] = tMin;
    r.dirAndTMax[0] = unitDir.x;
    r.dirAndTMax[1] = unitDir.y;
    r.dirAndTMax[2] = unitDir.z;
    r.dirAndTMax[3] = tMax;
    return r;
}

/// @brief Analytically renders Reverse-Z depth of the Red Wall (`x=0, y in [0,4], z in [-2,2]`) and Green Floor
///        (`y=0, x in [0,4], z in [-2,2]`) into mip 0, then builds `max`-reduced closest-depth HZB mips.
void buildAnalyticClosestHzb(
    const math::Vector3F& cameraPos,
    const math::Matrix4x4F& viewProj,
    const math::Matrix4x4F& invViewProj,
    const gp::UInt32 width,
    const gp::UInt32 height,
    const gp::UInt32 mipCount,
    gp::Vector<gp::Vector<gp::Float32>>& outMips
) noexcept
{
    outMips.clear();
    outMips.resize(mipCount);
    outMips[0].resize(static_cast<gp::USize>(width) * height, 0.0f);

    for (gp::UInt32 py = 0u; py < height; ++py)
    {
        const gp::Float32 v = (static_cast<gp::Float32>(py) + 0.5f) / static_cast<gp::Float32>(height);
        const gp::Float32 ndcY = 1.0f - v * 2.0f;
        for (gp::UInt32 px = 0u; px < width; ++px)
        {
            const gp::Float32 u = (static_cast<gp::Float32>(px) + 0.5f) / static_cast<gp::Float32>(width);
            const gp::Float32 ndcX = u * 2.0f - 1.0f;

            // Unproject a mid-plane point (`z = 0.5`) to construct the exact camera primary ray.
            const math::Vector4<gp::Float32> midWorld =
                invViewProj * math::Vector4<gp::Float32>{ ndcX, ndcY, 0.5f, 1.0f };
            const math::Vector3F midPt{ midWorld.x / midWorld.w, midWorld.y / midWorld.w, midWorld.z / midWorld.w };
            const math::Vector3F rayDir = (midPt - cameraPos).getSafeNormal();

            gp::Float32 bestT = 1.0e9f;
            bool hitAny = false;

            // Intersect Red Wall plane `x = 0.0`, `y in [0, 4]`, `z in [-2, 2]`.
            if (std::fabs(rayDir.x) > 1e-6f)
            {
                const gp::Float32 t = (0.0f - cameraPos.x) / rayDir.x;
                if (t > 0.05f && t < bestT)
                {
                    const math::Vector3F p = cameraPos + rayDir * t;
                    if (p.y >= 0.0f && p.y <= 4.0f && p.z >= -2.0f && p.z <= 2.0f)
                    {
                        bestT = t;
                        hitAny = true;
                    }
                }
            }

            // Intersect Green Floor plane `y = 0.0`, `x in [0, 4]`, `z in [-2, 2]`.
            if (std::fabs(rayDir.y) > 1e-6f)
            {
                const gp::Float32 t = (0.0f - cameraPos.y) / rayDir.y;
                if (t > 0.05f && t < bestT)
                {
                    const math::Vector3F p = cameraPos + rayDir * t;
                    if (p.x >= 0.0f && p.x <= 4.0f && p.z >= -2.0f && p.z <= 2.0f)
                    {
                        bestT = t;
                        hitAny = true;
                    }
                }
            }

            gp::Float32 devDepth = 0.0f;
            if (hitAny)
            {
                const math::Vector3F hitP = cameraPos + rayDir * bestT;
                const math::Vector4<gp::Float32> clip =
                    viewProj * math::Vector4<gp::Float32>{ hitP.x, hitP.y, hitP.z, 1.0f };
                if (clip.w > 1e-5f)
                {
                    devDepth = gp::math::clamp(clip.z / clip.w, 0.0f, 1.0f);
                }
            }
            outMips[0][static_cast<gp::USize>(py) * width + px] = devDepth;
        }
    }

    // Build closest-depth (`max` in Reverse-Z) mip chain.
    gp::UInt32 prevW = width;
    gp::UInt32 prevH = height;
    for (gp::UInt32 mip = 1u; mip < mipCount; ++mip)
    {
        const gp::UInt32 curW = gp::math::max(prevW >> 1u, 1u);
        const gp::UInt32 curH = gp::math::max(prevH >> 1u, 1u);
        outMips[mip].resize(static_cast<gp::USize>(curW) * curH, 0.0f);

        for (gp::UInt32 y = 0u; y < curH; ++y)
        {
            for (gp::UInt32 x = 0u; x < curW; ++x)
            {
                const gp::UInt32 sx0 = gp::math::min(x * 2u, prevW - 1u);
                const gp::UInt32 sx1 = gp::math::min(x * 2u + 1u, prevW - 1u);
                const gp::UInt32 sy0 = gp::math::min(y * 2u, prevH - 1u);
                const gp::UInt32 sy1 = gp::math::min(y * 2u + 1u, prevH - 1u);
                const gp::Float32 d00 = outMips[mip - 1u][static_cast<gp::USize>(sy0) * prevW + sx0];
                const gp::Float32 d10 = outMips[mip - 1u][static_cast<gp::USize>(sy0) * prevW + sx1];
                const gp::Float32 d01 = outMips[mip - 1u][static_cast<gp::USize>(sy1) * prevW + sx0];
                const gp::Float32 d11 = outMips[mip - 1u][static_cast<gp::USize>(sy1) * prevW + sx1];
                outMips[mip][static_cast<gp::USize>(y) * curW + x] =
                    gp::math::max(gp::math::max(d00, d10), gp::math::max(d01, d11));
            }
        }
        prevW = curW;
        prevH = curH;
    }
}

}   // namespace

TEST(GiTracingTest, BackendSelectionAndNamingContracts)
{
    EXPECT_EQ(toString(GiTraceBackend::ScreenSpaceHzb), "ScreenSpaceHzb");
    EXPECT_EQ(toString(GiTraceBackend::GlobalSdf), "GlobalSdf");
    EXPECT_EQ(toString(GiTraceBackend::HardwareRayQuery), "HardwareRayQuery");
    EXPECT_EQ(selectPreferredGiTraceBackend(true), GiTraceBackend::HardwareRayQuery);
    EXPECT_EQ(selectPreferredGiTraceBackend(false), GiTraceBackend::GlobalSdf);
}

TEST(GiTracingGpuTest, AllThreeTracingBackendsReturnSurfaceCacheRadianceAndAgreeOnVulkan)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }
    if (!rhi::getRHIGlobals().rayTracing.supported || !rhi::getRHIGlobals().rayTracing.supportsInlineRayTracing)
    {
        GTEST_SKIP() << "VK_KHR_ray_query unavailable on this GPU.";
    }

    rhi::DynamicRHI* const dynRhi = rhi::getDynamicRHI();
    ASSERT_NE(dynRhi, nullptr);
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();

    // Compile all shaders: SDF compose, SurfaceCache capture + direct lighting, and all 3 GI tracing backends.
    const gp::Vector<gp::UInt8> composeSpv =
        compileTestShader("gi/sdf/GlobalSdfCompose.hlsl", "composeSlabCS", rhi::shader::ShaderFrequency::Compute);
    const gp::Vector<gp::UInt8> captureSpv = compileTestShader(
        "gi/surfacecache/SurfaceCacheCapture.hlsl", "captureCardCS", rhi::shader::ShaderFrequency::Compute
    );
    const gp::Vector<gp::UInt8> directSpv = compileTestShader(
        "gi/surfacecache/SurfaceCacheDirectLighting.hlsl", "directLightingCS", rhi::shader::ShaderFrequency::Compute
    );
    const gp::Vector<gp::UInt8> hzbSpv = compileTestShader(
        "gi/tracing/GiTraceDispatch.hlsl",
        "traceHzbCS",
        rhi::shader::ShaderFrequency::Compute,
        shaderc::ShaderModel::SM_6_0,
        "GP_GI_TRACE_ENTRY_HZB"
    );
    const gp::Vector<gp::UInt8> sdfSpv = compileTestShader(
        "gi/tracing/GiTraceDispatch.hlsl",
        "traceGlobalSdfCS",
        rhi::shader::ShaderFrequency::Compute,
        shaderc::ShaderModel::SM_6_0,
        "GP_GI_TRACE_ENTRY_GLOBAL_SDF"
    );
    const gp::Vector<gp::UInt8> hwrtSpv = compileTestShader(
        "gi/tracing/GiTraceDispatch.hlsl",
        "traceHwrtCS",
        rhi::shader::ShaderFrequency::Compute,
        shaderc::ShaderModel::SM_6_6,
        "GP_GI_TRACE_ENTRY_HWRT"
    );
    ASSERT_FALSE(composeSpv.isEmpty() || captureSpv.isEmpty() || directSpv.isEmpty());
    ASSERT_FALSE(hzbSpv.isEmpty() || sdfSpv.isEmpty() || hwrtSpv.isEmpty());

    const rhi::shader::ComputeShaderRef composeShader = dynRhi->createComputeShader(composeSpv, {});
    const rhi::shader::ComputeShaderRef captureShader = dynRhi->createComputeShader(captureSpv, {});
    const rhi::shader::ComputeShaderRef directShader = dynRhi->createComputeShader(directSpv, {});
    const rhi::shader::ComputeShaderRef hzbShader = dynRhi->createComputeShader(hzbSpv, {});
    const rhi::shader::ComputeShaderRef sdfShader = dynRhi->createComputeShader(sdfSpv, {});
    const rhi::shader::ComputeShaderRef hwrtShader = dynRhi->createComputeShader(hwrtSpv, {});
    ASSERT_TRUE(composeShader.isValid() && captureShader.isValid() && directShader.isValid());
    ASSERT_TRUE(hzbShader.isValid() && sdfShader.isValid() && hwrtShader.isValid());

    const rhi::pipeline::ComputePipelineStateRef composePso = dynRhi->createComputePipelineState(composeShader.get());
    const rhi::pipeline::ComputePipelineStateRef capturePso = dynRhi->createComputePipelineState(captureShader.get());
    const rhi::pipeline::ComputePipelineStateRef directPso = dynRhi->createComputePipelineState(directShader.get());
    const rhi::pipeline::ComputePipelineStateRef hzbPso = dynRhi->createComputePipelineState(hzbShader.get());
    const rhi::pipeline::ComputePipelineStateRef sdfPso = dynRhi->createComputePipelineState(sdfShader.get());
    const rhi::pipeline::ComputePipelineStateRef hwrtPso = dynRhi->createComputePipelineState(hwrtShader.get());
    ASSERT_TRUE(composePso.isValid() && capturePso.isValid() && directPso.isValid());
    ASSERT_TRUE(hzbPso.isValid() && sdfPso.isValid() && hwrtPso.isValid());

    const rhi::pipeline::SamplerStateRef linearClampSampler = dynRhi->createSamplerState(
        rhi::pipeline::SamplerStateDesc(
            rhi::pipeline::SamplerFilter::Bilinear,
            rhi::pipeline::SamplerAddressMode::Clamp,
            rhi::pipeline::SamplerAddressMode::Clamp,
            rhi::pipeline::SamplerAddressMode::Clamp
        )
    );
    const rhi::pipeline::SamplerStateRef linearWrapSampler = dynRhi->createSamplerState(
        rhi::pipeline::SamplerStateDesc(
            rhi::pipeline::SamplerFilter::Bilinear,
            rhi::pipeline::SamplerAddressMode::Wrap,
            rhi::pipeline::SamplerAddressMode::Wrap,
            rhi::pipeline::SamplerAddressMode::Wrap
        )
    );
    ASSERT_TRUE(linearClampSampler.isValid() && linearWrapSampler.isValid());
    EnergyLutTestBuilder energyLut{};
    ASSERT_TRUE(energyLut.build());

    // 1. Build identical 2-surface scene (Red Wall at x=0, Green Floor at y=0) across:
    //    (a) SurfaceCacheAtlas, (b) GlobalSdfClipmap, (c) RayTracingSceneManager TLAS, (d) Closest-depth HZB.

    // (a) SurfaceCacheAtlas (captured + directly lit with distinct Red Wall & Green Floor radiances).
    SurfaceCacheAtlasDesc cacheDesc{};
    cacheDesc.atlasWidth = 128u;
    cacheDesc.atlasHeight = 128u;
    cacheDesc.pageSize = 64u;
    cacheDesc.maxCapturedTilesPerFrame = 4u;
    cacheDesc.maxCapturedTexelsPerFrame = 4u * 64u * 64u;

    SurfaceCacheAtlas cacheAtlas(cacheDesc);
    ASSERT_TRUE(cacheAtlas.initialize());

    const gp::Vector<gp::UInt8> wallCard = makeSingleAxisCardChunk(rendercore::MeshCardAxis::PosX, 2.0f, 2.0f, 0.25f);
    const gp::Vector<gp::UInt8> floorCard = makeSingleAxisCardChunk(rendercore::MeshCardAxis::PosY, 2.0f, 2.0f, 0.25f);
    ASSERT_EQ(
        cacheAtlas.addInstanceCards(
            1u,
            math::Matrix3x4F::translation(-0.25f, 2.0f, 0.0f),
            gp::ConstVectorView<gp::UInt8>(wallCard.data(), wallCard.size())
        ),
        1u
    );
    ASSERT_EQ(
        cacheAtlas.addInstanceCards(
            2u,
            math::Matrix3x4F::translation(2.0f, -0.25f, 0.0f),
            gp::ConstVectorView<gp::UInt8>(floorCard.data(), floorCard.size())
        ),
        1u
    );

    gp::Vector<SurfaceCacheCaptureJob> jobs{};
    cacheAtlas.selectCaptureJobs(math::Vector3F{ 1.0f, 1.0f, 0.0f }, 1ULL, jobs);
    ASSERT_EQ(jobs.size(), 2u);
    ASSERT_TRUE(cacheAtlas.syncCardsToGpu(cmdList));

    const rhi::view::ShaderResourceViewRef cardsSrv = dynRhi->createShaderResourceView(
        cmdList,
        cacheAtlas.getCardsGpuBuffer(),
        rhi::view::ViewDesc::createBufferSRV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(sizeof(SurfaceCacheCardGpu))
            .setNumElements(2u)
            .asViewDesc()
    );
    const rhi::view::UnorderedAccessViewRef albedoUav = dynRhi->createUnorderedAccessView(
        cmdList,
        cacheAtlas.getAlbedoAtlas(),
        rhi::view::ViewDesc::createTextureUAV()
            .setDimension(rhi::resource::TextureDimension::Texture2D)
            .setMipLevel(0u)
            .asViewDesc()
    );
    const rhi::view::UnorderedAccessViewRef normalUav = dynRhi->createUnorderedAccessView(
        cmdList,
        cacheAtlas.getNormalAtlas(),
        rhi::view::ViewDesc::createTextureUAV()
            .setDimension(rhi::resource::TextureDimension::Texture2D)
            .setMipLevel(0u)
            .asViewDesc()
    );
    const rhi::view::UnorderedAccessViewRef emissiveUav = dynRhi->createUnorderedAccessView(
        cmdList,
        cacheAtlas.getEmissiveAtlas(),
        rhi::view::ViewDesc::createTextureUAV()
            .setDimension(rhi::resource::TextureDimension::Texture2D)
            .setMipLevel(0u)
            .asViewDesc()
    );
    const rhi::view::UnorderedAccessViewRef depthUav = dynRhi->createUnorderedAccessView(
        cmdList,
        cacheAtlas.getDepthAtlas(),
        rhi::view::ViewDesc::createTextureUAV()
            .setDimension(rhi::resource::TextureDimension::Texture2D)
            .setMipLevel(0u)
            .asViewDesc()
    );
    const rhi::view::UnorderedAccessViewRef directUav = dynRhi->createUnorderedAccessView(
        cmdList,
        cacheAtlas.getDirectLightingAtlas(),
        rhi::view::ViewDesc::createTextureUAV()
            .setDimension(rhi::resource::TextureDimension::Texture2D)
            .setMipLevel(0u)
            .asViewDesc()
    );
    const rhi::view::UnorderedAccessViewRef finalUav = dynRhi->createUnorderedAccessView(
        cmdList,
        cacheAtlas.getFinalLightingAtlas(),
        rhi::view::ViewDesc::createTextureUAV()
            .setDimension(rhi::resource::TextureDimension::Texture2D)
            .setMipLevel(0u)
            .asViewDesc()
    );

    // Capture Red Wall & Green Floor cards.
    {
        const rhi::sync::TransitionInfo toUav[4] = {
            rhi::sync::TransitionInfo(
                cacheAtlas.getAlbedoAtlas(),
                rhi::sync::ResourceAccess::SRVCompute,
                rhi::sync::ResourceAccess::UAVCompute
            ),
            rhi::sync::TransitionInfo(
                cacheAtlas.getNormalAtlas(),
                rhi::sync::ResourceAccess::SRVCompute,
                rhi::sync::ResourceAccess::UAVCompute
            ),
            rhi::sync::TransitionInfo(
                cacheAtlas.getEmissiveAtlas(),
                rhi::sync::ResourceAccess::SRVCompute,
                rhi::sync::ResourceAccess::UAVCompute
            ),
            rhi::sync::TransitionInfo(
                cacheAtlas.getDepthAtlas(), rhi::sync::ResourceAccess::SRVCompute, rhi::sync::ResourceAccess::UAVCompute
            ),
        };
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(toUav, 4u));
        cmdList.setComputePipelineState(capturePso.get());
        for (const SurfaceCacheCaptureJob& job: jobs)
        {
            SurfaceCacheCaptureGlobals globals{};
            globals.tileRect[0] = job.pageOriginX;
            globals.tileRect[1] = job.pageOriginY;
            globals.tileRect[2] = job.resolution;
            globals.tileRect[3] = job.resolution;
            if (job.cardId == 0u)
            {
                globals.surfaceAlbedo[0] = 0.92f;
                globals.surfaceAlbedo[1] = 0.06f;
                globals.surfaceAlbedo[2] = 0.06f;
                globals.surfaceAlbedo[3] = 1.0f;
                globals.surfaceNormalAndDepth[0] = 1.0f;
            }
            else
            {
                globals.surfaceAlbedo[0] = 0.08f;
                globals.surfaceAlbedo[1] = 0.88f;
                globals.surfaceAlbedo[2] = 0.12f;
                globals.surfaceAlbedo[3] = 1.0f;
                globals.surfaceNormalAndDepth[1] = 1.0f;
            }
            rhi::shader::BatchedShaderParameters& sp = cmdList.getScratchShaderParameters();
            sp.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(globals)), &globals);
            sp.setUAVParameter(1u, albedoUav.get());
            sp.setUAVParameter(2u, normalUav.get());
            sp.setUAVParameter(3u, emissiveUav.get());
            sp.setUAVParameter(4u, depthUav.get());
            cmdList.setBatchedShaderParameters(captureShader.get(), sp);
            cmdList.dispatchComputeShader(job.resolution / 8u, job.resolution / 8u, 1u);
        }
        const rhi::sync::TransitionInfo toSrv[4] = {
            rhi::sync::TransitionInfo(
                cacheAtlas.getAlbedoAtlas(),
                rhi::sync::ResourceAccess::UAVCompute,
                rhi::sync::ResourceAccess::SRVCompute
            ),
            rhi::sync::TransitionInfo(
                cacheAtlas.getNormalAtlas(),
                rhi::sync::ResourceAccess::UAVCompute,
                rhi::sync::ResourceAccess::SRVCompute
            ),
            rhi::sync::TransitionInfo(
                cacheAtlas.getEmissiveAtlas(),
                rhi::sync::ResourceAccess::UAVCompute,
                rhi::sync::ResourceAccess::SRVCompute
            ),
            rhi::sync::TransitionInfo(
                cacheAtlas.getDepthAtlas(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::SRVCompute
            ),
        };
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(toSrv, 4u));
    }

    // (b) GlobalSdfClipmap for Red Wall & Green Floor.
    MeshSdfAtlas sdfAtlas(16u);
    ASSERT_TRUE(sdfAtlas.initialize());
    const gp::Vector<gp::UInt8> wallSdfChunk = buildBoxSdfChunk(4u, 2.5f, 4.0f, 0.25f, 2.0f, 2.0f);
    const gp::Vector<gp::UInt8> floorSdfChunk = buildBoxSdfChunk(4u, 2.5f, 4.0f, 2.0f, 0.25f, 2.0f);
    gp::UInt32 wallSdfIndex = kInvalidMeshSdfIndex;
    gp::UInt32 floorSdfIndex = kInvalidMeshSdfIndex;
    ASSERT_TRUE(sdfAtlas.registerMeshSdf(
        1u, gp::ConstVectorView<gp::UInt8>(wallSdfChunk.data(), wallSdfChunk.size()), wallSdfIndex
    ));
    ASSERT_TRUE(sdfAtlas.registerMeshSdf(
        2u, gp::ConstVectorView<gp::UInt8>(floorSdfChunk.data(), floorSdfChunk.size()), floorSdfIndex
    ));
    ASSERT_TRUE(sdfAtlas.syncToGpu(cmdList));

    GlobalSdfClipmapDesc clipDesc{};
    clipDesc.levelCount = 2u;
    clipDesc.resolution = 64u;
    clipDesc.snapGranularity = 8u;
    clipDesc.level0HalfExtent = 5.0f;
    GlobalSdfClipmap globalSdf(clipDesc);
    ASSERT_TRUE(globalSdf.initialize());
    globalSdf.update(math::Vector3F{ 1.5f, 1.5f, 0.0f });

    GlobalSdfInstanceGpu sdfInstances[2] = {
        makeTranslatedSdfInstance(wallSdfIndex, math::Vector3F{ -0.25f, 2.0f, 0.0f }, 2.5f),
        makeTranslatedSdfInstance(floorSdfIndex, math::Vector3F{ 2.0f, -0.25f, 0.0f }, 2.5f),
    };
    const rhi::resource::BufferRef sdfInstanceBuf = cmdList.createBuffer(
        rhi::resource::BufferCreateDesc::create(
            "GiTracing.SdfInstances",
            sizeof(sdfInstances),
            sizeof(GlobalSdfInstanceGpu),
            rhi::resource::BufferUsageFlags::Static | rhi::resource::BufferUsageFlags::StructuredBuffer |
                rhi::resource::BufferUsageFlags::ShaderResource
        )
            .setInitialState(rhi::sync::ResourceAccess::SRVCompute)
    );
    ASSERT_TRUE(sdfInstanceBuf.isValid());
    {
        void* const dst = cmdList.lockBuffer(
            sdfInstanceBuf.get(),
            0u,
            static_cast<gp::UInt32>(sizeof(sdfInstances)),
            rhi::resource::ResourceLockMode::WriteOnly
        );
        ASSERT_NE(dst, nullptr);
        gp::memory::copyMemory(dst, sdfInstances, sizeof(sdfInstances));
        cmdList.unlockBuffer(sdfInstanceBuf.get());
    }

    const rhi::view::ShaderResourceViewRef headersSrv = dynRhi->createShaderResourceView(
        cmdList,
        sdfAtlas.getMeshHeadersBuffer(),
        rhi::view::ViewDesc::createBufferSRV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(sizeof(MeshSdfGpuHeader))
            .setNumElements(sdfAtlas.getMeshHeaderCount())
            .asViewDesc()
    );
    const rhi::view::ShaderResourceViewRef indirectionSrv = dynRhi->createShaderResourceView(
        cmdList,
        sdfAtlas.getIndirectionBuffer(),
        rhi::view::ViewDesc::createBufferSRV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(sizeof(gp::UInt32))
            .setNumElements(sdfAtlas.getIndirectionCount())
            .asViewDesc()
    );
    const rhi::view::ShaderResourceViewRef sdfInstancesSrv = dynRhi->createShaderResourceView(
        cmdList,
        sdfInstanceBuf.get(),
        rhi::view::ViewDesc::createBufferSRV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(sizeof(GlobalSdfInstanceGpu))
            .setNumElements(2u)
            .asViewDesc()
    );
    const rhi::view::UnorderedAccessViewRef globalSdfUav = dynRhi->createUnorderedAccessView(
        cmdList,
        globalSdf.getVolumeTexture(),
        rhi::view::ViewDesc::createTextureUAV()
            .setDimension(rhi::resource::TextureDimension::Texture3D)
            .setMipLevel(0u)
            .asViewDesc()
    );

    // Compose Global SDF.
    {
        const rhi::sync::TransitionInfo toUav(
            globalSdf.getVolumeTexture(), rhi::sync::ResourceAccess::SRVCompute, rhi::sync::ResourceAccess::UAVCompute
        );
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&toUav, 1u));
        cmdList.setComputePipelineState(composePso.get());
        const Clipmap3D& clipmap = globalSdf.getClipmap();
        for (gp::UInt32 level = 0u; level < clipmap.getLevelCount(); ++level)
        {
            const Clipmap3DLevelUpdate& levelUpdate = clipmap.getLevelUpdate(level);
            const Clipmap3DLevelGpuData& levelGpu = clipmap.getLevelGpuData(level);
            for (gp::UInt32 s = 0u; s < levelUpdate.slabCount; ++s)
            {
                const Clipmap3DUpdateSlab& slab = levelUpdate.slabs[s];
                GlobalSdfComposeGlobals globals{};
                globals.level = levelGpu;
                globals.slabMin[0] = slab.minVoxel[0];
                globals.slabMin[1] = slab.minVoxel[1];
                globals.slabMin[2] = slab.minVoxel[2];
                globals.slabMin[3] = level;
                globals.slabMax[0] = slab.maxVoxel[0];
                globals.slabMax[1] = slab.maxVoxel[1];
                globals.slabMax[2] = slab.maxVoxel[2];
                globals.slabMax[3] = 2u;
                globals.atlasParams[0] = sdfAtlas.getAtlasEdgeBricks();

                rhi::shader::BatchedShaderParameters& sp = cmdList.getScratchShaderParameters();
                sp.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(globals)), &globals);
                sp.setShaderResourceViewParameter(1u, sdfInstancesSrv.get());
                sp.setShaderResourceViewParameter(2u, headersSrv.get());
                sp.setShaderResourceViewParameter(3u, indirectionSrv.get());
                sp.setShaderTexture(4u, sdfAtlas.getBrickAtlasTexture());
                sp.setShaderSampler(5u, linearClampSampler.get());
                sp.setUAVParameter(6u, globalSdfUav.get());
                cmdList.setBatchedShaderParameters(composeShader.get(), sp);
                cmdList.dispatchComputeShader(
                    (slab.maxVoxel[0] - slab.minVoxel[0] + 3u) / 4u,
                    (slab.maxVoxel[1] - slab.minVoxel[1] + 3u) / 4u,
                    (slab.maxVoxel[2] - slab.minVoxel[2] + 3u) / 4u
                );
            }
        }
        const rhi::sync::TransitionInfo toSrv(
            globalSdf.getVolumeTexture(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::SRVCompute
        );
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&toSrv, 1u));
    }

    // Light the surface cache cards via `SurfaceCacheDirectLighting.hlsl` (unshadowed diagonal sun).
    {
        const rhi::sync::TransitionInfo toUav[2] = {
            rhi::sync::TransitionInfo(
                cacheAtlas.getDirectLightingAtlas(),
                rhi::sync::ResourceAccess::SRVCompute,
                rhi::sync::ResourceAccess::UAVCompute
            ),
            rhi::sync::TransitionInfo(
                cacheAtlas.getFinalLightingAtlas(),
                rhi::sync::ResourceAccess::SRVCompute,
                rhi::sync::ResourceAccess::UAVCompute
            ),
        };
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(toUav, 2u));

        SurfaceCacheDirectLightingGlobals globals{};
        globals.atlasAndCardParams[0] = cacheDesc.atlasWidth;
        globals.atlasAndCardParams[1] = cacheDesc.atlasHeight;
        globals.atlasAndCardParams[2] = cacheDesc.pageSize;
        globals.atlasAndCardParams[3] = 2u;
        globals.sdfParams[0] = clipDesc.levelCount;
        globals.sdfParams[1] = 48u;
        globals.light.directionAndShadowBias[0] = 0.70710678f;
        globals.light.directionAndShadowBias[1] = 0.70710678f;
        globals.light.directionAndShadowBias[2] = 0.0f;
        globals.light.directionAndShadowBias[3] = 0.1f;
        globals.light.radianceAndMaxShadowDist[0] = 10.0f;
        globals.light.radianceAndMaxShadowDist[1] = 10.0f;
        globals.light.radianceAndMaxShadowDist[2] = 10.0f;
        globals.light.radianceAndMaxShadowDist[3] = 16.0f;
        globals.light.skyRadianceAndShadowMode[3] = 1.0f;   // Unshadowed so both wall & floor have uniform radiance
        for (gp::UInt32 lvl = 0u; lvl < clipDesc.levelCount; ++lvl)
        {
            globals.levels[lvl] = globalSdf.getClipmap().getLevelGpuData(lvl);
        }

        cmdList.setComputePipelineState(directPso.get());
        rhi::shader::BatchedShaderParameters& sp = cmdList.getScratchShaderParameters();
        sp.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(globals)), &globals);
        sp.setShaderResourceViewParameter(1u, cardsSrv.get());
        sp.setShaderTexture(2u, cacheAtlas.getAlbedoAtlas());
        sp.setShaderTexture(3u, cacheAtlas.getNormalAtlas());
        sp.setShaderTexture(4u, cacheAtlas.getEmissiveAtlas());
        sp.setShaderTexture(5u, cacheAtlas.getDepthAtlas());
        sp.setShaderTexture(6u, globalSdf.getVolumeTexture());
        sp.setShaderSampler(7u, linearWrapSampler.get());
        sp.setUAVParameter(8u, directUav.get());
        sp.setUAVParameter(9u, finalUav.get());
        sp.setShaderTexture(10u, energyLut.getLut().getTexture());
        sp.setShaderSampler(11u, linearClampSampler.get());
        cmdList.setBatchedShaderParameters(directShader.get(), sp);
        cmdList.dispatchComputeShader(cacheDesc.pageSize / 8u, cacheDesc.pageSize / 8u, 2u);

        const rhi::sync::TransitionInfo toSrv[2] = {
            rhi::sync::TransitionInfo(
                cacheAtlas.getDirectLightingAtlas(),
                rhi::sync::ResourceAccess::UAVCompute,
                rhi::sync::ResourceAccess::SRVCompute
            ),
            rhi::sync::TransitionInfo(
                cacheAtlas.getFinalLightingAtlas(),
                rhi::sync::ResourceAccess::UAVCompute,
                rhi::sync::ResourceAccess::SRVCompute
            ),
        };
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(toSrv, 2u));
    }

    // (c) RayTracingSceneManager TLAS with exact Red Wall & Green Floor quads.
    GpuResourceManager resources{};
    RenderScene renderScene{};
    GpuScene gpuScene{};
    ASSERT_TRUE(gpuScene.initialize());
    RayTracingSceneManager rtScene{};

    const rendercore::VertexPosition wallVerts[4] = {
        { 0.0f, 0.0f, -2.0f },
        { 0.0f, 0.0f,  2.0f },
        { 0.0f, 4.0f,  2.0f },
        { 0.0f, 4.0f, -2.0f },
    };
    const rendercore::VertexPosition floorVerts[4] = {
        { 0.0f, 0.0f, -2.0f },
        { 4.0f, 0.0f, -2.0f },
        { 4.0f, 0.0f,  2.0f },
        { 0.0f, 0.0f,  2.0f },
    };
    const MeshHandle wallMesh = createWorldQuadMesh(resources, wallVerts, { 1.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 1.0f });
    const MeshHandle floorMesh = createWorldQuadMesh(resources, floorVerts, { 0.0f, 1.0f, 0.0f }, { 1.0f, 0.0f, 0.0f });
    ASSERT_TRUE(wallMesh.isValid() && floorMesh.isValid());

    const MaterialHandle defaultMat = resources.getDefaultMaterial();
    RenderInstanceDesc wallInst{};
    wallInst.mesh = wallMesh;
    wallInst.materials = gp::ConstVectorView<MaterialHandle>(&defaultMat, 1u);
    wallInst.worldFromLocal = math::Matrix3x4F::identity();
    ASSERT_TRUE(renderScene.addInstance(wallInst).isValid());

    RenderInstanceDesc floorInst{};
    floorInst.mesh = floorMesh;
    floorInst.materials = gp::ConstVectorView<MaterialHandle>(&defaultMat, 1u);
    floorInst.worldFromLocal = math::Matrix3x4F::identity();
    ASSERT_TRUE(renderScene.addInstance(floorInst).isValid());

    gpuScene.sync(renderScene, resources);
    ASSERT_TRUE(rtScene.syncFromScene(renderScene, gpuScene, resources, cmdList));
    ASSERT_NE(rtScene.getTlasBindlessIndex(), 0xFFFFFFFFu);

    // (d) Closest-depth Reverse-Z HZB (`128x128`, 4 mips) from a camera seeing both surfaces cleanly.
    constexpr gp::UInt32 kHzbWidth = 128u;
    constexpr gp::UInt32 kHzbHeight = 128u;
    constexpr gp::UInt32 kHzbMips = 4u;
    const math::Vector3F cameraPos{ 3.5f, 2.5f, -5.0f };
    const math::Vector3F cameraTarget{ 0.8f, 1.0f, 0.0f };
    const math::Matrix4x4F view =
        math::Matrix4x4F::lookAtLH(cameraPos, cameraTarget, math::Vector3F{ 0.0f, 1.0f, 0.0f });
    const math::Matrix4x4F proj = math::Matrix4x4F::perspectiveReverseZLH(1.04719755f, 1.0f, 0.1f, 32.0f);
    const math::Matrix4x4F viewProj = proj * view;
    const math::Matrix4x4F invViewProj = viewProj.inversed();

    gp::Vector<gp::Vector<gp::Float32>> hzbMips{};
    buildAnalyticClosestHzb(cameraPos, viewProj, invViewProj, kHzbWidth, kHzbHeight, kHzbMips, hzbMips);

    const rhi::resource::TextureRef hzbTex = cmdList.createTexture(
        rhi::resource::TextureCreateDesc::create2D(
            "GiTracing.ClosestHzb",
            static_cast<gp::Int32>(kHzbWidth),
            static_cast<gp::Int32>(kHzbHeight),
            rhi::PixelFormat::R32_Float
        )
            .setNumMips(static_cast<gp::UInt8>(kHzbMips))
            .setFlags(rhi::resource::TextureCreateFlags::ShaderResource)
            .setInitialState(rhi::sync::ResourceAccess::CopyDest)
    );
    ASSERT_TRUE(hzbTex.isValid());
    for (gp::UInt32 mip = 0u; mip < kHzbMips; ++mip)
    {
        const gp::UInt32 mw = gp::math::max(kHzbWidth >> mip, 1u);
        const gp::UInt32 mh = gp::math::max(kHzbHeight >> mip, 1u);
        rhi::resource::TextureLockArgs lockArgs{};
        lockArgs.texture = hzbTex.get();
        lockArgs.mipIndex = mip;
        lockArgs.arrayIndex = 0u;
        lockArgs.lockMode = rhi::resource::ResourceLockMode::WriteOnly;
        const rhi::resource::TextureLockResult locked = cmdList.lockTexture(lockArgs);
        ASSERT_NE(locked.data, nullptr);
        for (gp::UInt32 y = 0u; y < mh; ++y)
        {
            gp::memory::copyMemory(
                static_cast<gp::UInt8*>(locked.data) + static_cast<gp::USize>(y) * locked.stride,
                hzbMips[mip].data() + static_cast<gp::USize>(y) * mw,
                static_cast<gp::USize>(mw) * sizeof(gp::Float32)
            );
        }
        cmdList.unlockTexture(lockArgs);
    }
    {
        const rhi::sync::TransitionInfo toSrv(
            hzbTex.get(), rhi::sync::ResourceAccess::CopyDest, rhi::sync::ResourceAccess::SRVCompute
        );
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&toSrv, 1u));
    }

    // 2. Build 6 identical test rays (2 hitting Red Wall, 2 hitting Green Floor, 1 corner-wall hit, 1 sky miss).
    constexpr gp::UInt32 kRayCount = 6u;
    const GiTraceRayGpu rays[kRayCount] = {
        makeTraceRay({ 2.0f, 1.5f, 0.0f }, { -1.0f, 0.0f, 0.0f }, 0.05f, 8.0f),      // Hit Red Wall (t = 2.0)
        makeTraceRay({ 1.5f, 2.2f, -0.4f }, { -0.95f, -0.2f, 0.1f }, 0.05f, 8.0f),   // Hit Red Wall
        makeTraceRay({ 1.5f, 1.8f, 0.0f }, { 0.0f, -1.0f, 0.0f }, 0.05f, 8.0f),      // Hit Green Floor (t = 1.8)
        makeTraceRay({ 2.2f, 1.4f, 0.3f }, { -0.2f, -0.95f, -0.1f }, 0.05f, 8.0f),   // Hit Green Floor
        makeTraceRay({ 1.6f, 1.2f, 0.0f }, { -0.92f, -0.39f, 0.0f }, 0.05f, 8.0f),   // Hit Red Wall near floor
        makeTraceRay({ 1.5f, 2.5f, 0.0f }, { 0.5f, 0.86f, 0.0f }, 0.05f, 8.0f),      // Miss -> Sky
    };

    const rhi::resource::BufferRef raysBuf = cmdList.createBuffer(
        rhi::resource::BufferCreateDesc::create(
            "GiTracing.Rays",
            sizeof(rays),
            sizeof(GiTraceRayGpu),
            rhi::resource::BufferUsageFlags::Static | rhi::resource::BufferUsageFlags::StructuredBuffer |
                rhi::resource::BufferUsageFlags::ShaderResource
        )
            .setInitialState(rhi::sync::ResourceAccess::SRVCompute)
    );
    ASSERT_TRUE(raysBuf.isValid());
    {
        void* const dst = cmdList.lockBuffer(
            raysBuf.get(), 0u, static_cast<gp::UInt32>(sizeof(rays)), rhi::resource::ResourceLockMode::WriteOnly
        );
        ASSERT_NE(dst, nullptr);
        gp::memory::copyMemory(dst, rays, sizeof(rays));
        cmdList.unlockBuffer(raysBuf.get());
    }
    const rhi::view::ShaderResourceViewRef raysSrv = dynRhi->createShaderResourceView(
        cmdList,
        raysBuf.get(),
        rhi::view::ViewDesc::createBufferSRV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(sizeof(GiTraceRayGpu))
            .setNumElements(kRayCount)
            .asViewDesc()
    );

    rhi::resource::BufferCreateDesc outDesc = rhi::resource::BufferCreateDesc::createStructured(
        "GiTracing.OutResults", kRayCount * static_cast<gp::UInt32>(sizeof(GiTraceOutputGpu)), sizeof(GiTraceOutputGpu)
    );
    outDesc.usage |=
        rhi::resource::BufferUsageFlags::UnorderedAccess | rhi::resource::BufferUsageFlags::KeepCPUAccessible;
    outDesc.initialState = rhi::sync::ResourceAccess::UAVCompute;
    const rhi::resource::BufferRef outBuf = cmdList.createBuffer(outDesc);
    ASSERT_TRUE(outBuf.isValid());
    const rhi::view::UnorderedAccessViewRef outUav = dynRhi->createUnorderedAccessView(
        cmdList,
        outBuf.get(),
        rhi::view::ViewDesc::createBufferUAV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(sizeof(GiTraceOutputGpu))
            .setNumElements(kRayCount)
            .asViewDesc()
    );

    const auto readResults = [&cmdList, &outBuf](GiTraceOutputGpu outArr[kRayCount]) noexcept -> void
    {
        const rhi::sync::TransitionInfo toCopySrc(
            outBuf.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc
        );
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&toCopySrc, 1u));
        cmdList.blockUntilGPUIdle(true);

        const void* const ptr = cmdList.lockBuffer(
            outBuf.get(),
            0u,
            kRayCount * static_cast<gp::UInt32>(sizeof(GiTraceOutputGpu)),
            rhi::resource::ResourceLockMode::ReadOnly
        );
        ASSERT_NE(ptr, nullptr);
        gp::memory::copyMemory(outArr, ptr, kRayCount * sizeof(GiTraceOutputGpu));
        cmdList.unlockBuffer(outBuf.get());

        const rhi::sync::TransitionInfo backToUav(
            outBuf.get(), rhi::sync::ResourceAccess::CopySrc, rhi::sync::ResourceAccess::UAVCompute
        );
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&backToUav, 1u));
    };

    constexpr gp::Float32 kSkyR = 0.12f;
    constexpr gp::Float32 kSkyG = 0.24f;
    constexpr gp::Float32 kSkyB = 0.45f;

    // 3. Dispatch Backend 0: Screen-space HZB trace.
    GiTraceOutputGpu hzbResults[kRayCount]{};
    {
        GiTraceHzbDispatchGlobals globals{};
        globals.traceCounts[0] = kRayCount;
        globals.traceCounts[1] = 2u;
        globals.skyRadiance[0] = kSkyR;
        globals.skyRadiance[1] = kSkyG;
        globals.skyRadiance[2] = kSkyB;
        rendercore::toGpuColumnMajor(viewProj, globals.hzbParams.viewProj);
        rendercore::toGpuColumnMajor(invViewProj, globals.hzbParams.invViewProj);
        globals.hzbParams.hzbSizeAndSteps[0] = kHzbWidth;
        globals.hzbParams.hzbSizeAndSteps[1] = kHzbHeight;
        globals.hzbParams.hzbSizeAndSteps[2] = kHzbMips - 1u;
        globals.hzbParams.hzbSizeAndSteps[3] = 128u;
        globals.hzbParams.thicknessAndBias[0] = 0.45f;
        globals.hzbParams.thicknessAndBias[1] = 0.5f;
        globals.hzbParams.thicknessAndBias[2] = 1e-4f;

        cmdList.setComputePipelineState(hzbPso.get());
        rhi::shader::BatchedShaderParameters& sp = cmdList.getScratchShaderParameters();
        sp.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(globals)), &globals);
        sp.setShaderResourceViewParameter(1u, raysSrv.get());
        sp.setShaderResourceViewParameter(2u, cardsSrv.get());
        sp.setShaderTexture(3u, cacheAtlas.getFinalLightingAtlas());
        sp.setShaderTexture(4u, hzbTex.get());
        sp.setShaderSampler(5u, linearClampSampler.get());
        sp.setUAVParameter(6u, outUav.get());
        cmdList.setBatchedShaderParameters(hzbShader.get(), sp);
        cmdList.dispatchComputeShader(1u, 1u, 1u);
        readResults(hzbResults);
    }

    // 4. Dispatch Backend 1: Software Global SDF trace.
    GiTraceOutputGpu sdfResults[kRayCount]{};
    {
        GiTraceGlobalSdfDispatchGlobals globals{};
        globals.traceCounts[0] = kRayCount;
        globals.traceCounts[1] = 2u;
        globals.traceCounts[2] = clipDesc.levelCount;
        globals.traceCounts[3] = 64u;
        globals.skyRadiance[0] = kSkyR;
        globals.skyRadiance[1] = kSkyG;
        globals.skyRadiance[2] = kSkyB;
        for (gp::UInt32 lvl = 0u; lvl < clipDesc.levelCount; ++lvl)
        {
            globals.levels[lvl] = globalSdf.getClipmap().getLevelGpuData(lvl);
        }

        cmdList.setComputePipelineState(sdfPso.get());
        rhi::shader::BatchedShaderParameters& sp = cmdList.getScratchShaderParameters();
        sp.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(globals)), &globals);
        sp.setShaderResourceViewParameter(1u, raysSrv.get());
        sp.setShaderResourceViewParameter(2u, cardsSrv.get());
        sp.setShaderTexture(3u, cacheAtlas.getFinalLightingAtlas());
        sp.setShaderTexture(4u, globalSdf.getVolumeTexture());
        sp.setShaderSampler(5u, linearWrapSampler.get());
        sp.setShaderSampler(6u, linearClampSampler.get());
        sp.setUAVParameter(7u, outUav.get());
        cmdList.setBatchedShaderParameters(sdfShader.get(), sp);
        cmdList.dispatchComputeShader(1u, 1u, 1u);
        readResults(sdfResults);
    }

    // 5. Dispatch Backend 2: Hardware inline RayQuery trace hitting the surface cache.
    GiTraceOutputGpu hwrtResults[kRayCount]{};
    {
        GiTraceHwrtDispatchGlobals globals{};
        globals.traceCounts[0] = kRayCount;
        globals.traceCounts[1] = 2u;
        globals.traceCounts[2] = rtScene.getTlasBindlessIndex();
        globals.skyRadiance[0] = kSkyR;
        globals.skyRadiance[1] = kSkyG;
        globals.skyRadiance[2] = kSkyB;

        cmdList.setComputePipelineState(hwrtPso.get());
        rhi::shader::BatchedShaderParameters& sp = cmdList.getScratchShaderParameters();
        sp.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(globals)), &globals);
        sp.setShaderResourceViewParameter(1u, raysSrv.get());
        sp.setShaderResourceViewParameter(2u, cardsSrv.get());
        sp.setShaderTexture(3u, cacheAtlas.getFinalLightingAtlas());
        sp.setShaderSampler(4u, linearClampSampler.get());
        sp.setUAVParameter(5u, outUav.get());
        cmdList.setBatchedShaderParameters(hwrtShader.get(), sp);
        cmdList.dispatchComputeShader(1u, 1u, 1u);
        readResults(hwrtResults);
    }

    // 6. Verify all 3 backends return radiance from the surface cache and agree within tolerance on every ray!
    for (gp::UInt32 i = 0u; i < 5u; ++i)
    {
        EXPECT_GT(hzbResults[i].hitPosAndHitFlag[3], 0.5f) << "HZB missed hit ray " << i;
        EXPECT_GT(sdfResults[i].hitPosAndHitFlag[3], 0.5f) << "GlobalSDF missed hit ray " << i;
        EXPECT_GT(hwrtResults[i].hitPosAndHitFlag[3], 0.5f) << "HWRT missed hit ray " << i;

        // Hit distances agree within voxel/pixel quantization tolerance.
        EXPECT_NEAR(hzbResults[i].radianceAndHitT[3], hwrtResults[i].radianceAndHitT[3], 0.25f) << "Ray " << i;
        EXPECT_NEAR(sdfResults[i].radianceAndHitT[3], hwrtResults[i].radianceAndHitT[3], 0.25f) << "Ray " << i;

        // Surface-cache radiance agrees tightly across all three backends.
        for (gp::UInt32 c = 0u; c < 3u; ++c)
        {
            EXPECT_NEAR(hzbResults[i].radianceAndHitT[c], hwrtResults[i].radianceAndHitT[c], 0.15f)
                << "HZB vs HWRT radiance mismatch on ray " << i << " channel " << c;
            EXPECT_NEAR(sdfResults[i].radianceAndHitT[c], hwrtResults[i].radianceAndHitT[c], 0.15f)
                << "SDF vs HWRT radiance mismatch on ray " << i << " channel " << c;
        }
    }

    // Rays 0, 1, 4 hit the Red Wall -> strongly red radiance from the cache.
    for (const gp::UInt32 redRay: { 0u, 1u, 4u })
    {
        EXPECT_GT(hwrtResults[redRay].radianceAndHitT[0], 1.5f);
        EXPECT_GT(hwrtResults[redRay].radianceAndHitT[0], hwrtResults[redRay].radianceAndHitT[1] * 8.0f);
    }
    // Rays 2, 3 hit the Green Floor -> strongly green radiance from the cache.
    for (const gp::UInt32 greenRay: { 2u, 3u })
    {
        EXPECT_GT(hwrtResults[greenRay].radianceAndHitT[1], 1.5f);
        EXPECT_GT(hwrtResults[greenRay].radianceAndHitT[1], hwrtResults[greenRay].radianceAndHitT[0] * 6.0f);
    }

    // Ray 5 misses in all three backends and returns identical sky radiance.
    EXPECT_LT(hzbResults[5].hitPosAndHitFlag[3], 0.5f);
    EXPECT_LT(sdfResults[5].hitPosAndHitFlag[3], 0.5f);
    EXPECT_LT(hwrtResults[5].hitPosAndHitFlag[3], 0.5f);
    EXPECT_NEAR(hzbResults[5].radianceAndHitT[0], kSkyR, 1e-4f);
    EXPECT_NEAR(sdfResults[5].radianceAndHitT[1], kSkyG, 1e-4f);
    EXPECT_NEAR(hwrtResults[5].radianceAndHitT[2], kSkyB, 1e-4f);

    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u);
}

}   // namespace gp::renderer::tests
