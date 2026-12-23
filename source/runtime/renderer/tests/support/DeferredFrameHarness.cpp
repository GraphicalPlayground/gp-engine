// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "DeferredFrameHarness.hpp"
#include "builder/RDGBlackboard.hpp"
#include "builder/RDGBuilder.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "deferred/DeferredRendererShaderManifest.hpp"
#include "deferred/RenderFrameInputs.hpp"
#include "deferred/SceneTextures.hpp"
#include "device/DynamicRHI.hpp"
#include "geometry/MeshLayout.hpp"
#include "geometry/VertexPacking.hpp"
#include "geometry/VertexStreams.hpp"
#include "hotreload/RDGPassRegistry.hpp"
#include "maths/matrix/Matrix3x4.hpp"
#include "maths/simd/packing/PackVector4F.hpp"
#include "memory/Memory.hpp"
#include "modules/ModuleManager.hpp"
#include "reflection/ShaderReflectionBridge.hpp"
#include "RendererTestRHI.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "resources/MaterialDesc.hpp"
#include "resources/MeshUploadDesc.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "resources/TextureInitializer.hpp"
#include "scene/GpuLight.hpp"
#include "shaders/RDGShaderBindingTable.hpp"
#include "shaders/RuntimeShaderRegistry.hpp"
#include "TestShaderCompiler.hpp"
#include "transfer/RDGClearPasses.hpp"
#include "transfer/RDGCopyPasses.hpp"
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

/// @brief Static feature name the harness registers the renderer under.
constexpr gp::StringView kHarnessRendererName = "renderer/deferred-harness";

/// @brief Feature id of the frame-input callback, registered ahead of the renderer.
constexpr gp::StringView kHarnessInputsName = "tests/deferred-harness-inputs";

/// @brief Feature id of the scene color copy, registered behind the renderer.
constexpr gp::StringView kHarnessHdrCopyName = "tests/deferred-harness-hdr-copy";

/// @brief Creates the renderer module for the host.
/// @param[in] hostMalloc Host allocator, forwarded as the module's shadow allocator.
/// @param[out] outBoundShadowMalloc Receives `hostMalloc`.
/// @return New renderer.
[[nodiscard]] gp::modules::IModule* createHarnessRenderer(
    gp::memory::Malloc* const hostMalloc, gp::memory::Malloc** const outBoundShadowMalloc
) noexcept
{
    if (outBoundShadowMalloc != nullptr)
    {
        *outBoundShadowMalloc = hostMalloc;
    }
    return new DeferredRenderer();
}

/// @brief Destroys a renderer created by `createHarnessRenderer`.
/// @param[in] module Renderer to delete.
void destroyHarnessRenderer(gp::modules::IModule* const module) noexcept
{
    delete module;
}

/// @brief Uploads an axis-aligned box centered on the origin: 24 vertices (flat faces) and 36 indices.
/// @param[in,out] resources Resource manager receiving the mesh.
/// @param[in] halfExtent Half size along each axis.
/// @return Handle of the uploaded mesh.
[[nodiscard]] MeshHandle createBoxMesh(GpuResourceManager& resources, const math::Vector3<gp::Float32>& halfExtent)
{
    constexpr gp::UInt32 kFaceCount = 6u;
    constexpr gp::UInt32 kVertexCount = kFaceCount * 4u;
    constexpr gp::UInt32 kIndexCount = kFaceCount * 6u;
    // Per face: outward normal, then the tangent; the bitangent is `cross(normal, tangent)`.
    const math::Vector3<gp::Float32> normals[kFaceCount] = {
        {  1.0f,  0.0f,  0.0f },
        { -1.0f,  0.0f,  0.0f },
        {  0.0f,  1.0f,  0.0f },
        {  0.0f, -1.0f,  0.0f },
        {  0.0f,  0.0f,  1.0f },
        {  0.0f,  0.0f, -1.0f },
    };
    const math::Vector3<gp::Float32> tangents[kFaceCount] = {
        {  0.0f, 0.0f, -1.0f },
        {  0.0f, 0.0f,  1.0f },
        {  1.0f, 0.0f,  0.0f },
        {  1.0f, 0.0f,  0.0f },
        {  1.0f, 0.0f,  0.0f },
        { -1.0f, 0.0f,  0.0f },
    };

    rendercore::VertexPosition positions[kVertexCount]{};
    rendercore::VertexTangentFrame tangentFrames[kVertexCount]{};
    rendercore::VertexUV uvs[kVertexCount]{};
    gp::UInt32 indices[kIndexCount]{};
    const rendercore::UVScaleBias uvScaleBias{ 1.0f, 1.0f, 0.0f, 0.0f };
    const gp::Float32 cornerSigns[4][2] = {
        { -1.0f, -1.0f },
        {  1.0f, -1.0f },
        {  1.0f,  1.0f },
        { -1.0f,  1.0f }
    };
    for (gp::UInt32 face = 0u; face < kFaceCount; ++face)
    {
        const math::Vector3<gp::Float32>& n = normals[face];
        const math::Vector3<gp::Float32>& t = tangents[face];
        const math::Vector3<gp::Float32> b{ n.y * t.z - n.z * t.y, n.z * t.x - n.x * t.z, n.x * t.y - n.y * t.x };
        const rendercore::VertexTangentFrame frame = rendercore::packTangentFrame(n, t, 1.0f);
        for (gp::UInt32 corner = 0u; corner < 4u; ++corner)
        {
            const gp::UInt32 vertex = face * 4u + corner;
            const gp::Float32 su = cornerSigns[corner][0];
            const gp::Float32 sv = cornerSigns[corner][1];
            positions[vertex] = math::Vector3<gp::Float32>{ (n.x + t.x * su + b.x * sv) * halfExtent.x,
                                                            (n.y + t.y * su + b.y * sv) * halfExtent.y,
                                                            (n.z + t.z * su + b.z * sv) * halfExtent.z };
            tangentFrames[vertex] = frame;
            uvs[vertex] = rendercore::packUV({ 0.5f + 0.5f * su, 0.5f - 0.5f * sv }, uvScaleBias);
        }
        // Counter-clockwise seen from outside: (0, 1, 2) and (0, 2, 3) wind around `normal = cross(t, b)`.
        const gp::UInt32 base = face * 4u;
        const gp::UInt32 faceIndices[6] = { base, base + 1u, base + 2u, base, base + 2u, base + 3u };
        gp::memory::copyMemory(&indices[face * 6u], faceIndices, sizeof(faceIndices));
    }

    rendercore::MeshLayoutHeader layout{};
    layout.vertexCount = kVertexCount;
    layout.indexCount = kIndexCount;
    layout.lodCount = 1u;
    layout.sectionCount = 1u;
    layout.indexFormat = rendercore::IndexFormat::UInt32;
    layout.streams = rendercore::VertexStreamMask::Position | rendercore::VertexStreamMask::TangentFrame |
                     rendercore::VertexStreamMask::UV0;
    layout.bounds.center = { 0.0f, 0.0f, 0.0f };
    layout.bounds.extent = { halfExtent.x, halfExtent.y, halfExtent.z };
    layout.bounds.sphereRadius = halfExtent.length();

    rendercore::MeshLod lod{};
    lod.indexCount = kIndexCount;
    lod.vertexCount = kVertexCount;
    lod.sectionCount = 1u;

    rendercore::MeshSection section{};
    section.indexCount = kIndexCount;
    section.uv0ScaleBias = uvScaleBias;

    MeshUploadDesc upload{};
    upload.layout = layout;
    upload.lods = gp::ConstVectorView<rendercore::MeshLod>(&lod, 1u);
    upload.sections = gp::ConstVectorView<rendercore::MeshSection>(&section, 1u);
    upload.vertexStreams[static_cast<gp::UInt32>(rendercore::VertexStream::Position)] =
        gp::ConstVectorView<gp::UInt8>(reinterpret_cast<const gp::UInt8*>(positions), sizeof(positions));
    upload.vertexStreams[static_cast<gp::UInt32>(rendercore::VertexStream::TangentFrame)] =
        gp::ConstVectorView<gp::UInt8>(reinterpret_cast<const gp::UInt8*>(tangentFrames), sizeof(tangentFrames));
    upload.vertexStreams[static_cast<gp::UInt32>(rendercore::VertexStream::UV0)] =
        gp::ConstVectorView<gp::UInt8>(reinterpret_cast<const gp::UInt8*>(uvs), sizeof(uvs));
    upload.indices = gp::ConstVectorView<gp::UInt8>(reinterpret_cast<const gp::UInt8*>(indices), sizeof(indices));
    return resources.createMesh(upload);
}

/// @brief Creates a dielectric or metallic material.
/// @param[in,out] resources Resource manager receiving the material.
/// @param[in] r Linear base color red.
/// @param[in] g Linear base color green.
/// @param[in] b Linear base color blue.
/// @param[in] metallic Metallic factor.
/// @param[in] roughness Roughness factor.
/// @return Handle of the material.
[[nodiscard]] MaterialHandle createMaterial(
    GpuResourceManager& resources,
    const gp::Float32 r,
    const gp::Float32 g,
    const gp::Float32 b,
    const gp::Float32 metallic,
    const gp::Float32 roughness
) noexcept
{
    MaterialDesc desc{};
    desc.baseColorFactor[0] = r;
    desc.baseColorFactor[1] = g;
    desc.baseColorFactor[2] = b;
    desc.baseColorFactor[3] = 1.0f;
    desc.metallicFactor = metallic;
    desc.roughnessFactor = roughness;
    return resources.createMaterial(desc);
}

/// @brief Adds one instance of `mesh` translated to `position`.
/// @param[in,out] scene Scene receiving the instance.
/// @param[in] mesh Mesh to draw.
/// @param[in] material Material of its single section.
/// @param[in] position World-space translation.
void addInstance(
    RenderScene& scene, const MeshHandle mesh, const MaterialHandle material, const math::Vector3<gp::Float32>& position
) noexcept
{
    RenderInstanceDesc desc{};
    desc.mesh = mesh;
    desc.materials = gp::ConstVectorView<MaterialHandle>(&material, 1u);
    desc.worldFromLocal = math::Matrix3x4F::identity();
    desc.worldFromLocal.m03 = position.x;
    desc.worldFromLocal.m13 = position.y;
    desc.worldFromLocal.m23 = position.z;
    EXPECT_TRUE(scene.addInstance(desc).isValid());
}

}   // namespace

DeferredFrameHarness::~DeferredFrameHarness() noexcept
{
    shutdown();
}

bool DeferredFrameHarness::initialize(gp::modules::ModuleManager& moduleManager) noexcept
{
    gp::rdg::RDGHostDesc desc{};
    desc.width = kWidth;
    desc.height = kHeight;
    desc.backBufferFormat = gp::rhi::PixelFormat::B8G8R8A8_UNorm;
    desc.createViewport = false;
    if (!m_host.initialize(desc))
    {
        ADD_FAILURE() << "RDGHost failed to initialize.";
        return false;
    }
    m_isInitialized = true;
    m_moduleManager = &moduleManager;

    const gp::rhi::resource::TextureCreateDesc colorDesc =
        gp::rhi::resource::TextureCreateDesc::create2D(
            "HarnessSceneColor",
            static_cast<gp::Int32>(kWidth),
            static_cast<gp::Int32>(kHeight),
            gp::rhi::PixelFormat::R8G8B8A8_UNorm
        )
            .setFlags(
                gp::rhi::resource::TextureCreateFlags::RenderTargetable |
                gp::rhi::resource::TextureCreateFlags::ShaderResource
            )
            .setClearValue(gp::rhi::resource::ClearValueBinding::kBlack)
            .setInitialState(gp::rhi::sync::ResourceAccess::CopySrc);
    gp::rhi::command::CommandListImmediate& cmdList = gp::rhi::command::getImmediateCommandList();
    m_colorTarget = cmdList.createTexture(colorDesc);
    gp::rhi::resource::TextureCreateDesc pqDesc = colorDesc;
    pqDesc.format = gp::rhi::PixelFormat::R10G10B10A2_UNorm;
    m_pqTarget = cmdList.createTexture(pqDesc);
    if (!m_colorTarget.isValid() || !m_pqTarget.isValid())
    {
        ADD_FAILURE() << "Failed to create the offscreen scene color target.";
        return false;
    }

    const gp::rhi::resource::TextureCreateDesc hdrDesc =
        gp::rhi::resource::TextureCreateDesc::create2D(
            "HarnessSceneColorHdr",
            static_cast<gp::Int32>(kWidth),
            static_cast<gp::Int32>(kHeight),
            gp::rhi::PixelFormat::R16G16B16A16_Float
        )
            .setFlags(gp::rhi::resource::TextureCreateFlags::ShaderResource)
            .setInitialState(gp::rhi::sync::ResourceAccess::CopySrc);
    m_hdrTarget = cmdList.createTexture(hdrDesc);
    if (!m_hdrTarget.isValid())
    {
        ADD_FAILURE() << "Failed to create the HDR readback target.";
        return false;
    }

    // Registered first so the renderer's callback finds the inputs on the blackboard.
    m_host.getPassRegistry().registerPass(
        gp::rdg::RDGHost::makeFeatureId(kHarnessInputsName), &DeferredFrameHarness::publishFrame, this
    );
    if (!moduleManager.registerStaticModule(kHarnessRendererName, &createHarnessRenderer, &destroyHarnessRenderer))
    {
        ADD_FAILURE() << "Failed to register the harness renderer module.";
        return false;
    }
    m_renderer = static_cast<DeferredRenderer*>(m_host.addFeatureModule(moduleManager, kHarnessRendererName));
    if (m_renderer == nullptr)
    {
        ADD_FAILURE() << "RDGHost failed to add the deferred renderer.";
        return false;
    }

    m_host.getPassRegistry().registerPass(
        gp::rdg::RDGHost::makeFeatureId(kHarnessHdrCopyName), &DeferredFrameHarness::copySceneColorHdr, this
    );

    m_renderer->setGeometryPool(&m_resources.getGeometryPool());
    DeferredRendererSettings& settings = m_renderer->getRendererSettings();
    settings.renderWidth = kWidth;
    settings.renderHeight = kHeight;
    // Tests light analytic scenes with exact intensities: the ones about the atmosphere or GI turn it on.
    settings.enableAtmosphere = false;
    setConsoleVariable("r.Gi.Method", "None");
    if (!registerManifestShaders(settings.shaders))
    {
        return false;
    }

    // Fixed camera above and in front of the scene, looking at its center.
    setCamera({ 0.0f, 3.2f, 6.5f }, { 0.0f, 0.6f, 0.0f }, { 0.0f, 1.0f, 0.0f });
    m_view.nearPlane = 0.1f;
    m_view.farPlane = 60.0f;
    m_view.clipFromView = math::Matrix4x4F::perspectiveReverseZRH(
        0.9f, static_cast<gp::Float32>(kWidth) / static_cast<gp::Float32>(kHeight), m_view.nearPlane, m_view.farPlane
    );
    m_view.viewportSize[0] = kWidth;
    m_view.viewportSize[1] = kHeight;
    return true;
}

void DeferredFrameHarness::shutdown() noexcept
{
    if (!m_isInitialized)
    {
        return;
    }
    gp::rhi::command::getImmediateCommandList().blockUntilGPUIdle(true);
    static_cast<void>(m_host.getPassRegistry().unregisterFeature(gp::rdg::RDGHost::makeFeatureId(kHarnessInputsName)));
    static_cast<void>(m_host.getPassRegistry().unregisterFeature(gp::rdg::RDGHost::makeFeatureId(kHarnessHdrCopyName)));
    m_host.shutdown();
    if (m_moduleManager != nullptr)
    {
        static_cast<void>(m_moduleManager->unloadModule(kHarnessRendererName, gp::modules::ModuleShutdownPhase::Exit));
    }
    m_renderer = nullptr;
    m_colorTarget = gp::rhi::resource::TextureRef{};
    m_pqTarget = gp::rhi::resource::TextureRef{};
    m_hdrTarget = gp::rhi::resource::TextureRef{};
    m_isInitialized = false;
}

void DeferredFrameHarness::buildReferenceScene() noexcept
{
    const MeshHandle floor = createBoxMesh(m_resources, { 4.0f, 0.1f, 4.0f });
    const MeshHandle box = createBoxMesh(m_resources, { 0.5f, 0.5f, 0.5f });
    const MeshHandle pillar = createBoxMesh(m_resources, { 0.3f, 1.0f, 0.3f });
    const MaterialHandle floorMaterial = createMaterial(m_resources, 0.7f, 0.7f, 0.7f, 0.0f, 0.8f);
    const MaterialHandle redMaterial = createMaterial(m_resources, 0.8f, 0.1f, 0.1f, 0.0f, 0.5f);
    const MaterialHandle greenMaterial = createMaterial(m_resources, 0.1f, 0.7f, 0.2f, 0.0f, 0.3f);
    const MaterialHandle goldMaterial = createMaterial(m_resources, 1.0f, 0.78f, 0.34f, 1.0f, 0.25f);

    m_scene.beginFrame();
    addInstance(m_scene, floor, floorMaterial, { 0.0f, -0.1f, 0.0f });
    addInstance(m_scene, box, redMaterial, { -1.4f, 0.5f, 0.3f });
    addInstance(m_scene, box, greenMaterial, { 1.3f, 0.5f, -0.4f });
    addInstance(m_scene, pillar, goldMaterial, { 0.0f, 1.0f, -1.2f });

    GpuLight sun{};
    sun.type = GpuLightType::Directional;
    sun.direction[0] = -0.4f;
    sun.direction[1] = -0.8f;
    sun.direction[2] = -0.45f;
    sun.color[0] = 3.0f;
    sun.color[1] = 2.9f;
    sun.color[2] = 2.7f;
    static_cast<void>(m_scene.addLight(sun));

    GpuLight warm{};
    warm.type = GpuLightType::Point;
    warm.position[0] = -1.0f;
    warm.position[1] = 1.2f;
    warm.position[2] = 1.5f;
    warm.range = 5.0f;
    warm.color[0] = 4.0f;
    warm.color[1] = 2.0f;
    warm.color[2] = 0.8f;
    static_cast<void>(m_scene.addLight(warm));

    GpuLight cool{};
    cool.type = GpuLightType::Point;
    cool.position[0] = 1.6f;
    cool.position[1] = 1.0f;
    cool.position[2] = 0.8f;
    cool.range = 4.0f;
    cool.color[0] = 0.6f;
    cool.color[1] = 1.4f;
    cool.color[2] = 4.0f;
    static_cast<void>(m_scene.addLight(cool));
}

bool DeferredFrameHarness::renderFrames(const gp::UInt32 frameCount, gp::thread::JobSystem* const jobSystem) noexcept
{
    bool isOk = true;
    for (gp::UInt32 frame = 0u; frame < frameCount; ++frame)
    {
        if (frame > 0u)
        {
            m_scene.beginFrame();
        }
        m_resources.advanceFrame();
        static_cast<void>(m_host.beginFrame());
        isOk = m_host.endFrame(jobSystem, false) && isOk;
        m_scene.clearDirty();

        // A static camera: from the second frame on, last frame's matrix equals this one.
        m_view.prevClipFromWorld = m_view.clipFromView * m_view.viewFromWorld;
        m_view.hasPrevClipFromWorld = true;
        ++m_view.frameIndex;
    }
    return isOk;
}

void DeferredFrameHarness::addTiltedBox(
    const math::Vector3<gp::Float32>& position,
    const math::Vector3<gp::Float32>& halfExtent,
    const gp::Float32 cosAngle,
    const gp::Float32 sinAngle
) noexcept
{
    const MaterialHandle material = createMaterial(m_resources, 0.5f, 0.5f, 0.5f, 0.0f, 0.5f);
    RenderInstanceDesc desc{};
    desc.mesh = createBoxMesh(m_resources, { halfExtent.x, halfExtent.y, halfExtent.z });
    desc.materials = gp::ConstVectorView<MaterialHandle>(&material, 1u);
    desc.worldFromLocal = math::Matrix3x4F::identity();
    desc.worldFromLocal.m00 = cosAngle;
    desc.worldFromLocal.m01 = -sinAngle;
    desc.worldFromLocal.m10 = sinAngle;
    desc.worldFromLocal.m11 = cosAngle;
    desc.worldFromLocal.m03 = position.x;
    desc.worldFromLocal.m13 = position.y;
    desc.worldFromLocal.m23 = position.z;
    EXPECT_TRUE(m_scene.addInstance(desc).isValid());
}

void DeferredFrameHarness::addBox(
    const math::Vector3<gp::Float32>& position,
    const math::Vector3<gp::Float32>& halfExtent,
    const MaterialDesc& material
) noexcept
{
    addInstance(m_scene, createBoxMesh(m_resources, halfExtent), m_resources.createMaterial(material), position);
}

void DeferredFrameHarness::addLight(const GpuLight& light) noexcept
{
    static_cast<void>(m_scene.addLight(light));
}

void DeferredFrameHarness::setCamera(
    const math::Vector3<gp::Float32>& eye,
    const math::Vector3<gp::Float32>& target,
    const math::Vector3<gp::Float32>& up
) noexcept
{
    m_view.viewFromWorld = math::Matrix4x4F::lookAtRH(eye, target, up);
    m_view.cameraPosition[0] = eye.x;
    m_view.cameraPosition[1] = eye.y;
    m_view.cameraPosition[2] = eye.z;
}

bool DeferredFrameHarness::readbackSceneColorHdr(gp::Vector<gp::Float32>& outRgb) noexcept
{
    gp::rhi::DynamicRHI* const rhi = gp::rhi::getDynamicRHI();
    gp::rhi::command::CommandListImmediate& cmdList = gp::rhi::command::getImmediateCommandList();
    cmdList.blockUntilGPUIdle(true);

    // Scene color is stored pre-exposed; tests want radiance.
    const gp::Float32 toRadiance = 1.0f / m_renderer->getPreExposure();
    outRgb.resize(static_cast<gp::USize>(kWidth) * kHeight * 3u, 0.0f);
    gp::rhi::resource::TextureLockArgs lockArgs{};
    lockArgs.texture = m_hdrTarget.get();
    lockArgs.mipIndex = 0u;
    lockArgs.lockMode = gp::rhi::resource::ResourceLockMode::ReadOnly;
    const gp::rhi::resource::TextureLockResult locked = rhi->lockTexture(cmdList, lockArgs);
    if (locked.data == nullptr)
    {
        return false;
    }
    for (gp::UInt32 y = 0u; y < kHeight; ++y)
    {
        const gp::UInt16* const row = reinterpret_cast<const gp::UInt16*>(
            static_cast<const gp::UInt8*>(locked.data) + static_cast<gp::USize>(y) * locked.stride
        );
        for (gp::UInt32 x = 0u; x < kWidth; ++x)
        {
            for (gp::UInt32 channel = 0u; channel < 3u; ++channel)
            {
                outRgb[(static_cast<gp::USize>(y) * kWidth + x) * 3u + channel] =
                    gp::simd::detail::halfToFloat(row[x * 4u + channel]) * toRadiance;
            }
        }
    }
    rhi->unlockTexture(cmdList, lockArgs);
    return true;
}

bool DeferredFrameHarness::readbackColor(gp::Vector<gp::UInt8>& outRgba) noexcept
{
    gp::rhi::DynamicRHI* const rhi = gp::rhi::getDynamicRHI();
    gp::rhi::command::CommandListImmediate& cmdList = gp::rhi::command::getImmediateCommandList();
    cmdList.blockUntilGPUIdle(true);

    constexpr gp::UInt32 kBytesPerPixel = 4u;
    constexpr gp::UInt32 kRowBytes = kWidth * kBytesPerPixel;
    outRgba.resize(static_cast<gp::USize>(kRowBytes) * kHeight, 0u);
    gp::rhi::resource::TextureLockArgs lockArgs{};
    lockArgs.texture = m_colorTarget.get();
    lockArgs.mipIndex = 0u;
    lockArgs.lockMode = gp::rhi::resource::ResourceLockMode::ReadOnly;
    const gp::rhi::resource::TextureLockResult locked = rhi->lockTexture(cmdList, lockArgs);
    if (locked.data == nullptr)
    {
        return false;
    }
    for (gp::UInt32 y = 0u; y < kHeight; ++y)
    {
        gp::memory::copyMemory(
            outRgba.data() + static_cast<gp::USize>(y) * kRowBytes,
            static_cast<const gp::UInt8*>(locked.data) + static_cast<gp::USize>(y) * locked.stride,
            kRowBytes
        );
    }
    rhi->unlockTexture(cmdList, lockArgs);
    return true;
}

bool DeferredFrameHarness::readbackPq(gp::Vector<gp::Float32>& outRgb) noexcept
{
    gp::rhi::DynamicRHI* const rhi = gp::rhi::getDynamicRHI();
    gp::rhi::command::CommandListImmediate& cmdList = gp::rhi::command::getImmediateCommandList();
    cmdList.blockUntilGPUIdle(true);

    outRgb.resize(static_cast<gp::USize>(kWidth) * kHeight * 3u, 0.0f);
    gp::rhi::resource::TextureLockArgs lockArgs{};
    lockArgs.texture = m_pqTarget.get();
    lockArgs.mipIndex = 0u;
    lockArgs.lockMode = gp::rhi::resource::ResourceLockMode::ReadOnly;
    const gp::rhi::resource::TextureLockResult locked = rhi->lockTexture(cmdList, lockArgs);
    if (locked.data == nullptr)
    {
        return false;
    }
    for (gp::UInt32 y = 0u; y < kHeight; ++y)
    {
        const gp::UInt32* const row = reinterpret_cast<const gp::UInt32*>(
            static_cast<const gp::UInt8*>(locked.data) + static_cast<gp::USize>(y) * locked.stride
        );
        for (gp::UInt32 x = 0u; x < kWidth; ++x)
        {
            for (gp::UInt32 channel = 0u; channel < 3u; ++channel)
            {
                outRgb[(static_cast<gp::USize>(y) * kWidth + x) * 3u + channel] =
                    static_cast<gp::Float32>((row[x] >> (10u * channel)) & 1023u) / 1023.0f;
            }
        }
    }
    rhi->unlockTexture(cmdList, lockArgs);
    return true;
}

DeferredRendererSettings& DeferredFrameHarness::getSettings() noexcept
{
    return m_renderer->getRendererSettings();
}

RenderView& DeferredFrameHarness::getView() noexcept
{
    return m_view;
}

void DeferredFrameHarness::publishFrame(
    gp::rdg::RDGBuilder& builder, [[maybe_unused]] const gp::rdg::RDGTextureHandle backBuffer, void* const userData
)
{
    DeferredFrameHarness& harness = *static_cast<DeferredFrameHarness*>(userData);
    if (harness.m_transientHeapClearBytes != 0u)
    {
        const gp::rdg::RDGBufferHandle heapFill = builder.createBuffer(
            "HarnessHeapFill",
            gp::rhi::resource::BufferCreateDesc::createStructured(
                "HarnessHeapFill", harness.m_transientHeapClearBytes, static_cast<gp::UInt32>(sizeof(gp::UInt32))
            )
                .setUsage(
                    gp::rhi::resource::BufferUsageFlags::StructuredBuffer |
                    gp::rhi::resource::BufferUsageFlags::ShaderResource |
                    gp::rhi::resource::BufferUsageFlags::UnorderedAccess
                )
        );
        static_cast<void>(gp::rdg::addClearUavPass(builder, heapFill, 0u, gp::rdg::RDGPassFlags::NeverCull));
    }
    RenderFrameInputs& inputs = builder.getBlackboard().create<RenderFrameInputs>();
    inputs.scene = &harness.m_scene;
    inputs.resources = &harness.m_resources;
    inputs.view = harness.m_view;

    // Leaves the graph in `CopySrc`, the state `readbackColor` locks it in.
    SceneViewOutput& output = builder.getBlackboard().create<SceneViewOutput>();
    output.encoding = harness.m_encoding;
    output.colorTarget = builder.importExternalTexture(
        "HarnessSceneColor",
        (harness.m_encoding == DisplayEncoding::Pq) ? harness.m_pqTarget.get() : harness.m_colorTarget.get(),
        gp::rhi::sync::ResourceAccess::CopySrc,
        gp::rhi::sync::ResourceAccess::CopySrc
    );
}

void DeferredFrameHarness::copySceneColorHdr(
    gp::rdg::RDGBuilder& builder, [[maybe_unused]] const gp::rdg::RDGTextureHandle backBuffer, void* const userData
)
{
    const DeferredFrameHarness& harness = *static_cast<const DeferredFrameHarness*>(userData);
    const gp::rdg::RDGTextureHandle sceneColor = builder.findTextureByName(gp::Name("SceneColorHDR"));
    // A test that changes the render size reads the final color only.
    if (!sceneColor.isValid() ||
        builder.getTextureNode(sceneColor)->desc.extent != harness.m_hdrTarget->getDesc().extent)
    {
        return;
    }
    const gp::rdg::RDGTextureHandle target = builder.importExternalTexture(
        "HarnessSceneColorHdr",
        harness.m_hdrTarget.get(),
        gp::rhi::sync::ResourceAccess::CopySrc,
        gp::rhi::sync::ResourceAccess::CopySrc
    );
    static_cast<void>(gp::rdg::addCopyTexturePass(builder, sceneColor, target));
}

bool DeferredFrameHarness::registerManifestShaders(DeferredRendererShaders& outShaders) noexcept
{
    gp::rdg::RuntimeShaderRegistry& registry = m_host.getShaderRegistry();
    bool isOk = true;
    for (const DeferredRendererShaderEntry& entry: getDeferredRendererShaderManifest())
    {
        if (!isShaderRequirementMet(entry.requirement))
        {
            continue;
        }
        gp::shaderc::ShaderCompileResult result{};
        if (!compileTestShaderResult(
                entry.path,
                entry.entryPoint,
                entry.frequency,
                entry.requiresShaderModel66 ? gp::shaderc::ShaderModel::SM_6_6 : gp::shaderc::ShaderModel::SM_6_0,
                (entry.defineName != nullptr) ? gp::StringView(entry.defineName) : gp::StringView{},
                result
            ))
        {
            isOk = false;
            continue;
        }

        gp::rdg::RDGShaderBindingTable bindings{};
        gp::shaderc::ShaderReflectionBridge::buildBindingTable(result.reflection, bindings);
        const gp::rdg::ShaderAssetHandle asset = registry.registerShader(
            entry.frequency,
            gp::ConstVectorView<gp::UInt8>(result.bytecode.data(), result.bytecode.size()),
            result.codeHash,
            bindings
        );
        gp::rhi::shader::Shader* const shader = registry.getShader(asset);
        if (shader == nullptr)
        {
            ADD_FAILURE() << "RHI rejected " << entry.path << ":" << entry.entryPoint;
            isOk = false;
            continue;
        }
        gp::shaderc::ShaderReflectionBridge::populateShaderValidationData(result.reflection, *shader);
        outShaders.*entry.slot = asset;
    }
    if (!outShaders.isComplete())
    {
        ADD_FAILURE() << "The manifest did not produce a complete DeferredRendererShaders set.";
        return false;
    }
    return isOk;
}

}   // namespace gp::renderer::tests
