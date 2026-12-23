// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "scene/SceneInstantiator.hpp"
#include "assets/RenderAssetBridge.hpp"
#include "logging/LogFormatter.hpp"
#include "maths/simd/quat/QuatF.hpp"
#include "maths/simd/vector/Vector4F.hpp"
#include "memory/Memory.hpp"
#include "scene/components/CameraComponent.hpp"
#include "scene/components/LightComponents.hpp"
#include "scene/components/MeshComponents.hpp"
#include "scene/components/NameComponent.hpp"
#include "scene/components/TransformComponents.hpp"
#include "world/World.hpp"

namespace gp::engine
{

namespace
{

gp::Vector<renderer::MaterialHandle>& getStaticMeshMaterialPool() noexcept
{
    static gp::Vector<renderer::MaterialHandle> s_pool{};
    return s_pool;
}

gp::Vector<SkinJoint>& getSkinJointPool() noexcept
{
    static gp::Vector<SkinJoint> s_pool{};
    return s_pool;
}

}   // namespace

UInt32 appendSkinJoints(const gp::ConstVectorView<SkinJoint> joints) noexcept
{
    gp::Vector<SkinJoint>& pool = getSkinJointPool();
    const UInt32 offset = static_cast<UInt32>(pool.size());
    for (USize i = 0u; i < joints.size(); ++i)
    {
        pool.pushBack(joints[i]);
    }
    return offset;
}

gp::ConstVectorView<SkinJoint> getSkinJoints(const UInt32 offset, const UInt32 count) noexcept
{
    const gp::Vector<SkinJoint>& pool = getSkinJointPool();
    if (count == 0u || static_cast<USize>(offset) + static_cast<USize>(count) > pool.size())
    {
        return {};
    }
    return gp::ConstVectorView<SkinJoint>(pool.data() + offset, count);
}

UInt32 appendStaticMeshMaterials(const gp::ConstVectorView<renderer::MaterialHandle> materials) noexcept
{
    gp::Vector<renderer::MaterialHandle>& pool = getStaticMeshMaterialPool();
    const UInt32 offset = static_cast<UInt32>(pool.size());
    for (USize i = 0u; i < materials.size(); ++i)
    {
        pool.pushBack(materials[i]);
    }
    return offset;
}

gp::ConstVectorView<renderer::MaterialHandle> getStaticMeshMaterials(const UInt32 offset, const UInt32 count) noexcept
{
    const gp::Vector<renderer::MaterialHandle>& pool = getStaticMeshMaterialPool();
    if (count == 0u || static_cast<USize>(offset) + static_cast<USize>(count) > pool.size())
    {
        return {};
    }
    return gp::ConstVectorView<renderer::MaterialHandle>(pool.data() + offset, count);
}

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

        char nameBuf[48]{};
        if (source.mesh != asset::kInvalidAssetId)
        {
            (void)gp::log::formatTo(nameBuf, "StaticMesh_{}", static_cast<unsigned>(row));
        }
        else if (source.lightIndex >= 0 && static_cast<USize>(source.lightIndex) < scene.lights.size())
        {
            (void)gp::log::formatTo(nameBuf, "SceneLight_{}", static_cast<unsigned>(row));
        }
        else if (source.cameraIndex >= 0 && static_cast<USize>(source.cameraIndex) < scene.cameras.size())
        {
            (void)gp::log::formatTo(nameBuf, "SceneCamera_{}", static_cast<unsigned>(row));
        }
        else
        {
            (void)gp::log::formatTo(nameBuf, "SceneNode_{}", static_cast<unsigned>(row));
        }
        world.add(entity, NameComponent{ gp::Name(nameBuf) });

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
            StaticMeshComponent mesh{};
            mesh.mesh = bridge.getMesh(source.mesh);
            if (source.materialCount > 0u && source.firstMaterial < scene.materials.size())
            {
                const USize available = scene.materials.size() - static_cast<USize>(source.firstMaterial);
                const UInt32 count =
                    static_cast<UInt32>(source.materialCount < available ? source.materialCount : available);
                gp::Vector<renderer::MaterialHandle> resolved{};
                resolved.reserve(count);
                for (UInt32 m = 0u; m < count; ++m)
                {
                    resolved.pushBack(bridge.getMaterial(scene.materials[source.firstMaterial + m]));
                }
                mesh.material = resolved[0];
                if (count > 1u)
                {
                    mesh.materialRunOffset = appendStaticMeshMaterials(
                        gp::ConstVectorView<renderer::MaterialHandle>(resolved.data(), count)
                    );
                    mesh.materialRunCount = count;
                }
            }
            world.add(entity, mesh);
        }

        if (source.lightIndex >= 0 && static_cast<USize>(source.lightIndex) < scene.lights.size())
        {
            // Units match one to one: candela (point/spot) or lux (directional) is what the shaders expect.
            const asset::SceneLight& sourceLight = scene.lights[static_cast<USize>(source.lightIndex)];
            LightComponent light{};
            light.type = sourceLight.type == asset::SceneLightType::Directional ? renderer::GpuLightType::Directional
                         : sourceLight.type == asset::SceneLightType::Spot      ? renderer::GpuLightType::Spot
                                                                                : renderer::GpuLightType::Point;
            light.color[0] = sourceLight.color[0];
            light.color[1] = sourceLight.color[1];
            light.color[2] = sourceLight.color[2];
            light.intensity = sourceLight.intensity;
            light.range = sourceLight.range > 0.0f ? sourceLight.range : computeUnboundedLightRange(light.intensity);
            light.spotCosInner = sourceLight.innerConeCos;
            light.spotCosOuter = sourceLight.outerConeCos;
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

    // Joints may come after the mesh they deform, so skins resolve once every entity exists.
    gp::Vector<SkinJoint> joints{};
    for (USize row = 0u; row < scene.entities.size(); ++row)
    {
        const Int32 skinIndex = scene.entities[row].skinIndex;
        if (skinIndex < 0 || static_cast<USize>(skinIndex) >= scene.skins.size() ||
            !world.has<StaticMeshComponent>(outEntities[row]))
        {
            continue;
        }
        const asset::SceneSkin& skin = scene.skins[static_cast<USize>(skinIndex)];
        joints.clear();
        for (UInt32 j = 0u; j < skin.jointCount; ++j)
        {
            const asset::SceneJoint& source = scene.joints[skin.firstJoint + j];
            SkinJoint joint{};
            joint.entity = outEntities[static_cast<USize>(source.entityIndex)];
            gp::memory::copyMemory(
                &joint.inverseBindMatrix, source.inverseBindMatrix, sizeof(source.inverseBindMatrix)
            );
            joints.pushBack(joint);
        }
        SkinnedMeshComponent skinned{};
        skinned.jointRunOffset = appendSkinJoints(gp::ConstVectorView<SkinJoint>(joints.data(), joints.size()));
        skinned.jointCount = skin.jointCount;
        world.add(outEntities[row], skinned);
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
