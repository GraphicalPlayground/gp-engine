// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "pathtracing/RayTracingSceneExtension.hpp"
#include "builder/RDGBuilder.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"   // IWYU pragma: keep
#include "console/AutoConsoleVariable.hpp"
#include "deferred/DeferredRendererInternal.hpp"
#include "scene/GpuScene.hpp"
#include "scene/RayTracingSceneManager.hpp"

namespace gp::renderer
{

namespace
{

/// @brief `r.RayTracing.VirtualGeometry.Enable`: trace Cluster DAG meshes through their live cut.
gp::console::AutoConsoleVariable<gp::Int32> g_cvarVgRayTracingEnable(
    "r.RayTracing.VirtualGeometry.Enable",
    1,
    "Ray trace Cluster DAG meshes through a BLAS of their live virtual geometry cut (0 = fallback LOD BLAS)."
);

/// @brief `r.RayTracing.VirtualGeometry.LodBias`: log2 multiplier of the cut's pixel error.
gp::console::AutoConsoleVariable<gp::Float32> g_cvarVgRayTracingLodBias(
    "r.RayTracing.VirtualGeometry.LodBias",
    0.0f,
    "Log2 multiplier of the pixel error the ray tracing cut accepts (1 = twice coarser than the raster)."
);

/// @brief `r.RayTracing.VirtualGeometry.MaxBuiltPrimitivesPerFrame`: triangle budget of a frame's cut builds.
gp::console::AutoConsoleVariable<gp::Int32> g_cvarVgRayTracingMaxBuiltPrimitives(
    "r.RayTracing.VirtualGeometry.MaxBuiltPrimitivesPerFrame",
    2 * 1024 * 1024,
    "Triangles the ray tracing cut BLAS builds may stream out per frame (one mesh always fits)."
);

/// @brief `r.RayTracing.VirtualGeometry.RelativeErrorTolerance`: hysteresis of the cut rebuilds.
gp::console::AutoConsoleVariable<gp::Float32> g_cvarVgRayTracingTolerance(
    "r.RayTracing.VirtualGeometry.RelativeErrorTolerance",
    0.5f,
    "Fraction the wanted cut error may drift from the built one before the mesh BLAS is rebuilt."
);

/// @brief `r.RayTracing.VirtualGeometry.ClusterOps`: build the cuts with hardware cluster operations when supported.
gp::console::AutoConsoleVariable<gp::Int32> g_cvarVgRayTracingClusterOps(
    "r.RayTracing.VirtualGeometry.ClusterOps",
    1,
    "Build the ray tracing cuts from per-cluster acceleration structures when the GPU supports it (0 = triangle BLAS)."
);

/// @brief Reads the cut tuning from the cvars.
[[nodiscard]] ClusterRayTracingSettings readClusterRayTracingSettings() noexcept
{
    ClusterRayTracingSettings settings{};
    settings.isEnabled = g_cvarVgRayTracingEnable.getValueOnAnyThread() != 0;
    settings.lodBias = g_cvarVgRayTracingLodBias.getValueOnAnyThread();
    settings.maxBuiltPrimitivesPerFrame =
        static_cast<UInt32>(gp::math::max(g_cvarVgRayTracingMaxBuiltPrimitives.getValueOnAnyThread(), 0));
    settings.relativeErrorTolerance = gp::math::max(g_cvarVgRayTracingTolerance.getValueOnAnyThread(), 0.0f);
    settings.useClusterOps = g_cvarVgRayTracingClusterOps.getValueOnAnyThread() != 0;
    return settings;
}

}   // namespace

RayTracingSceneExtension::RayTracingSceneExtension() noexcept = default;

RayTracingSceneExtension::~RayTracingSceneExtension() noexcept
{
    release();
}

void RayTracingSceneExtension::setEnabled(const bool isEnabled) noexcept
{
    m_isEnabled = isEnabled;
}

void RayTracingSceneExtension::setFullDetail(const bool useFullDetail) noexcept
{
    m_useFullDetail = useFullDetail;
}

bool RayTracingSceneExtension::isEnabled() const noexcept
{
    return m_isEnabled;
}

void RayTracingSceneExtension::onSceneUpdate(
    const RenderScene& scene, const GpuResourceManager& resources, const GpuScene& gpuScene
) noexcept
{
    m_isSynced = false;
    if (!m_isEnabled || gpuScene.getInstanceCount() == 0u)
    {
        return;
    }
    if (!m_sceneManager)
    {
        m_sceneManager = gp::makeUnique<RayTracingSceneManager>();
    }
    // Disabled cuts stay cached (and age out) but no instance traces them.
    ClusterRayTracingSettings settings = readClusterRayTracingSettings();
    settings.isEnabled = settings.isEnabled && !m_useFullDetail;
    m_clusterRayTracing.beginFrame();
    m_isSynced = m_sceneManager->syncFromScene(
        scene,
        gpuScene,
        resources,
        gp::rhi::command::getImmediateCommandList(),
        settings.isEnabled ? &m_clusterRayTracing : nullptr,
        m_skinning,
        m_useFullDetail
    );
    if (m_streamOut.shader.isValid())
    {
        static_cast<void>(m_clusterRayTracing.updateCuts(scene, resources, m_clusterView, settings));
    }
}

void RayTracingSceneExtension::postRender(gp::rdg::RDGBuilder& builder) noexcept
{
    const deferred::CullingData* const culling = builder.getBlackboard().tryGet<deferred::CullingData>();
    ClusterRayTracingPassInputs inputs{};
    if (culling != nullptr)
    {
        inputs.meshlets = culling->meshlets;
        inputs.meshletVertices = culling->meshletVertices;
        inputs.meshletTriangles = culling->meshletTriangles;
        inputs.positions = culling->positions;
        inputs.meshletCapacity = culling->meshletCapacity;
    }
    static_cast<void>(m_clusterRayTracing.addPasses(builder, m_streamOut, inputs));
}

void RayTracingSceneExtension::setGeometryPool(GeometryPool* const pool) noexcept
{
    m_clusterRayTracing.setGeometryPool(pool);
}

void RayTracingSceneExtension::setSkinning(const SkinningSceneExtension* const skinning) noexcept
{
    m_skinning = skinning;
}

void RayTracingSceneExtension::setClusterRayTracingFrame(
    const ClusterRayTracingView& view, const gp::rdg::RDGComputeShader& streamOut
) noexcept
{
    m_clusterView = view;
    m_streamOut = streamOut;
}

const ClusterRayTracing& RayTracingSceneExtension::getClusterRayTracing() const noexcept
{
    return m_clusterRayTracing;
}

void RayTracingSceneExtension::release() noexcept
{
    if (m_sceneManager)
    {
        m_sceneManager->release();
        m_sceneManager.reset();
    }
    m_clusterRayTracing.release();
    m_isSynced = false;
}

bool RayTracingSceneExtension::isTlasReady() const noexcept
{
    return m_isSynced && getTlasBindlessIndex() != kInvalidBindlessIndex;
}

UInt32 RayTracingSceneExtension::getTlasBindlessIndex() const noexcept
{
    return m_sceneManager ? m_sceneManager->getTlasBindlessIndex() : kInvalidBindlessIndex;
}

gp::rhi::resource::Buffer* RayTracingSceneExtension::getHitInstanceBuffer() const noexcept
{
    return (m_sceneManager != nullptr) ? m_sceneManager->getHitInstanceBuffer() : nullptr;
}

const RayTracingSceneManager* RayTracingSceneExtension::getSceneManager() const noexcept
{
    return m_sceneManager.get();
}

}   // namespace gp::renderer
