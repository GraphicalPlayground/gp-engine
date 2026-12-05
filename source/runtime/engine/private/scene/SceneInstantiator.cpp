// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "scene/SceneInstantiator.hpp"
#include "assets/RenderAssetBridge.hpp"
#include "maths/simd/quat/QuatF.hpp"
#include "maths/simd/vector/Vector4F.hpp"
#include "scene/components/CameraComponent.hpp"
#include "scene/components/LightComponents.hpp"
#include "scene/components/MeshComponents.hpp"
#include "scene/components/TransformComponents.hpp"
#include "world/World.hpp"

namespace gp::engine
{

void spawnSceneEntities(
    const asset::SceneBlobView& scene,
    RenderAssetBridge& bridge,
    ecs::World& world,
    gp::Vector<ecs::Entity>& outEntities
) noexcept
{
    outEntities.clear();
    outEntities.reserve(scene.entities.size());
    for (USize row = 0u; row < scene.entities.size(); ++row)
    {
        const asset::SceneEntity& source = scene.entities[row];
        const ecs::Entity entity = world.create();
        outEntities.pushBack(entity);

        LocalTransform local{};
        local.transform.rotation = simd::quatLoad(source.rotation);
        local.transform.translation = simd::vectorLoad3(source.translation);
        local.transform.scale = simd::vectorLoad3(source.scale);
        world.add(entity, local);
        world.add(entity, WorldTransform{});
        // `readSceneChunk` guarantees parents come first, so the index is already spawned.
        if (source.parentIndex >= 0 && static_cast<USize>(source.parentIndex) < row)
        {
            world.add(entity, Parent{ outEntities[static_cast<USize>(source.parentIndex)] });
        }

        if (source.mesh != asset::kInvalidAssetId)
        {
            // shortcut: section 0's material only, as `StaticMeshComponent` draws one section; pass the material
            //           range once the renderer draws every section.
            StaticMeshComponent mesh{};
            mesh.mesh = bridge.getMesh(source.mesh);
            mesh.material = source.materialCount > 0u && source.firstMaterial < scene.materials.size()
                                ? bridge.getMaterial(scene.materials[source.firstMaterial])
                                : renderer::MaterialHandle::invalid();
            world.add(entity, mesh);
        }

        if (source.lightIndex >= 0 && static_cast<USize>(source.lightIndex) < scene.lights.size())
        {
            // shortcut: spot cones and physical units are not mapped (the light component has neither); the
            //           intensity is passed as-is.
            const asset::SceneLight& sourceLight = scene.lights[static_cast<USize>(source.lightIndex)];
            LightComponent light{};
            light.type = sourceLight.type == asset::SceneLightType::Directional ? renderer::GpuLightType::Directional
                         : sourceLight.type == asset::SceneLightType::Spot      ? renderer::GpuLightType::Spot
                                                                                : renderer::GpuLightType::Point;
            light.color[0] = sourceLight.color[0];
            light.color[1] = sourceLight.color[1];
            light.color[2] = sourceLight.color[2];
            light.intensity = sourceLight.intensity;
            light.range = sourceLight.range > 0.0f ? sourceLight.range : light.range;   // 0 is infinite.
            world.add(entity, light);
        }

        if (source.cameraIndex >= 0 && static_cast<USize>(source.cameraIndex) < scene.cameras.size())
        {
            const asset::SceneCamera& sourceCamera = scene.cameras[static_cast<USize>(source.cameraIndex)];
            CameraComponent camera{};
            camera.verticalFovRadians = sourceCamera.verticalFov;
            camera.nearPlane = sourceCamera.nearZ;
            camera.farPlane = sourceCamera.farZ > 0.0f ? sourceCamera.farZ : camera.farPlane;   // 0 is infinite.
            world.add(entity, camera);
        }
    }
}

bool instantiateScene(const asset::AssetId sceneId, RenderAssetBridge& bridge, ecs::World& world) noexcept
{
    gp::Vector<UInt8> bytes{};
    asset::AssetBlobView blob{};
    asset::SceneBlobView scene{};
    if (!bridge.loadBlocking(sceneId, asset::AssetType::Scene, bytes, blob) ||
        !asset::readSceneChunk(blob.getRawChunkBytes(asset::ChunkType::Scene), scene))
    {
        return false;
    }
    gp::Vector<ecs::Entity> entities{};
    spawnSceneEntities(scene, bridge, world, entities);
    return true;
}

}   // namespace gp::engine
