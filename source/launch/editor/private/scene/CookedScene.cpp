// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "CookedScene.hpp"
#include "AssetBlobWriter.hpp"
#include "assets/RenderAssetBridge.hpp"
#include "CookContext.hpp"
#include "DerivedDataCache.hpp"
#include "EditorLog.hpp"
#include "Engine.hpp"
#include "GltfImporter.hpp"
#include "ManifestWriter.hpp"
#include "maths/matrix/Matrix4x4.hpp"
#include "MeshCooker.hpp"
#include "MeshDescription.hpp"
#include "resources/GpuResourceManager.hpp"
#include "scene/components/MeshComponents.hpp"
#include "scene/components/TransformComponents.hpp"
#include "scene/SceneInstantiator.hpp"
#include "vfs/VirtualFileSystem.hpp"
#include "world/World.hpp"

namespace gp::editor
{

namespace
{

/// @brief URI naming the demo cube mesh asset.
constexpr gp::StringView kDemoCubeUri = "engine://demo/Cube#mesh0";

/// @brief Cooks a unit cube (4 vertices per face, so each face keeps its flat normal) into the cache.
/// @param[in,out] context Cook context with a cache.
/// @param[in,out] manifest Receives the mesh row.
/// @return The mesh id, or `kInvalidAssetId`.
[[nodiscard]] asset::AssetId cookDemoCube(cooker::CookContext& context, cooker::ManifestWriter& manifest) noexcept
{
    constexpr Float32 kFaceNormals[6u][3u] = {
        {  0.0f,  0.0f,  1.0f },
        {  0.0f,  0.0f, -1.0f },
        {  1.0f,  0.0f,  0.0f },
        { -1.0f,  0.0f,  0.0f },
        {  0.0f,  1.0f,  0.0f },
        {  0.0f, -1.0f,  0.0f }
    };
    constexpr Float32 kCorners[4u][2u] = {
        { -0.5f, -0.5f },
        {  0.5f, -0.5f },
        {  0.5f,  0.5f },
        { -0.5f,  0.5f }
    };
    cooker::MeshDescription cube{};
    for (const Float32(&n)[3u]: kFaceNormals)
    {
        // Two axes spanning the face: `u` is perpendicular to the normal, `v = n x u`.
        const math::Vector3<Float32> normal{ n[0], n[1], n[2] };
        const math::Vector3<Float32> u{ n[1] + n[2], n[0], 0.0f };
        const math::Vector3<Float32> v = math::Vector3<Float32>::cross(normal, u);
        const UInt32 base = static_cast<UInt32>(cube.positions.size());
        for (const Float32(&corner)[2u]: kCorners)
        {
            cube.positions.pushBack(normal * 0.5f + u * corner[0] + v * corner[1]);
            cube.normals.pushBack(normal);
            cube.uv0.pushBack(math::Vector2<Float32>{ corner[0] + 0.5f, corner[1] + 0.5f });
        }
        for (const UInt32 index: { 0u, 1u, 2u, 0u, 2u, 3u })
        {
            cube.indices.pushBack(base + index);
        }
    }

    cooker::DerivedDataCache& cache = *context.getDerivedDataCache();
    const asset::AssetId id = context.registerAsset(kDemoCubeUri);
    cooker::AssetBlobWriter writer(asset::AssetType::Mesh, id, 0u, cooker::kMeshCookerVersion);
    if (id == asset::kInvalidAssetId || !cooker::cookMesh(cube, cooker::MeshCookSettings{}, writer))
    {
        return asset::kInvalidAssetId;
    }
    const gp::Vector<UInt8> blob = writer.finish();
    if (!cache.store(asset::AssetType::Mesh, gp::ConstVectorView<UInt8>(blob.data(), blob.size())) ||
        !manifest.add(id, asset::AssetType::Mesh, cache.makeBlobUri(id, asset::AssetType::Mesh).view()))
    {
        return asset::kInvalidAssetId;
    }
    return id;
}

/// @brief Spawns a root entity drawing `mesh` with `material` at `worldFromLocal`.
/// @param[in,out] world World receiving the entity.
/// @param[in] mesh Mesh drawn.
/// @param[in] material Material of section 0.
/// @param[in] worldFromLocal Placement.
/// @return The entity.
ecs::Entity spawnMeshEntity(
    ecs::World& world,
    const renderer::MeshHandle mesh,
    const renderer::MaterialHandle material,
    const math::Matrix3x4F& worldFromLocal
) noexcept
{
    const ecs::Entity entity = world.create();
    world.add(entity, engine::makeLocalTransform(worldFromLocal));
    world.add(entity, engine::WorldTransform{});
    engine::StaticMeshComponent meshComponent{};
    meshComponent.mesh = mesh;
    meshComponent.material = material;
    world.add(entity, meshComponent);
    return entity;
}

/// @brief Spawns the cube demo: a glossy coral cube (animated by the host) over a rough grey slab.
/// @param[in,out] engine Engine with resources and assets.
/// @param[in] cubeId Cooked cube mesh.
/// @param[out] outAnimatedEntity Receives the cube.
/// @return False if the mesh or a material could not be created.
[[nodiscard]] bool
    spawnDemoScene(engine::Engine& engine, const asset::AssetId cubeId, ecs::Entity& outAnimatedEntity) noexcept
{
    renderer::GpuResourceManager& resources = *engine.getResources();
    renderer::MaterialDesc cubeMaterial{};
    cubeMaterial.baseColorFactor[0] = 0.90f;
    cubeMaterial.baseColorFactor[1] = 0.32f;
    cubeMaterial.baseColorFactor[2] = 0.25f;
    cubeMaterial.metallicFactor = 0.0f;
    cubeMaterial.roughnessFactor = 0.35f;
    renderer::MaterialDesc floorMaterial{};
    floorMaterial.baseColorFactor[0] = 0.55f;
    floorMaterial.baseColorFactor[1] = 0.56f;
    floorMaterial.baseColorFactor[2] = 0.60f;
    floorMaterial.metallicFactor = 0.0f;
    floorMaterial.roughnessFactor = 0.85f;
    const renderer::MaterialHandle materials[2] = { resources.createMaterial(cubeMaterial),
                                                    resources.createMaterial(floorMaterial) };
    const renderer::MeshHandle cube = engine.getAssets()->getMesh(cubeId);
    if (!cube.isValid() || !materials[0].isValid() || !materials[1].isValid())
    {
        resources.release(materials[0]);
        resources.release(materials[1]);
        return false;
    }

    ecs::World& world = engine.getScene().getWorld();
    outAnimatedEntity = spawnMeshEntity(world, cube, materials[0], math::Matrix3x4F::identity());
    static_cast<void>(spawnMeshEntity(
        world,
        cube,
        materials[1],
        (math::Matrix4x4F::translation(0.0f, -1.05f, 0.0f) * math::Matrix4x4F::scale(3.8f, 0.08f, 3.8f)).toMatrix3x4()
    ));
    return true;
}

}   // namespace

bool loadCookedScene(
    const gp::StringView sceneUri,
    engine::Engine& engine,
    ecs::Entity& outAnimatedEntity,
    gp::thread::JobSystem* const jobSystem
) noexcept
{
    outAnimatedEntity = ecs::Entity{};
    engine::RenderAssetBridge* const assets = engine.getAssets();
    if (assets == nullptr)
    {
        return false;
    }

    // shortcut: always cooks for desktop BC formats; choose from the device's format support once mobile targets
    //           exist.
    cooker::DerivedDataCache cache{};
    cooker::CookContext context(cooker::CookPlatform::DesktopBC, &cache, jobSystem);
    cooker::ManifestWriter manifest{};
    const asset::AssetId sceneId = cooker::importGltf(sceneUri, context, manifest);
    asset::AssetId cubeId = asset::kInvalidAssetId;
    if (sceneId == asset::kInvalidAssetId)
    {
        GP_LOG_WARNING(LogEditor, "glTF scene '{}' not cooked; showing the cube demo.", sceneUri);
        cubeId = cookDemoCube(context, manifest);
    }

    const gp::Vector<UInt8> manifestBlob = manifest.finish(asset::makeAssetId(engine::kCookedManifestUri), 1u);
    if (!vfs::VirtualFileSystem::writeAtomic(engine::kCookedManifestUri, manifestBlob.data(), manifestBlob.size())
             .hasValue() ||
        !assets->loadManifest(engine::kCookedManifestUri))
    {
        GP_LOG_ERROR(LogEditor, "Cooked manifest '{}' could not be written.", engine::kCookedManifestUri);
        return false;
    }

    ecs::World& world = engine.getScene().getWorld();
    if (sceneId != asset::kInvalidAssetId)
    {
        return engine::instantiateScene(sceneId, *assets, world);
    }
    return cubeId != asset::kInvalidAssetId && spawnDemoScene(engine, cubeId, outAnimatedEntity);
}

}   // namespace gp::editor
