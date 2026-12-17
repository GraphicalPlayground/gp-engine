// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "format/SceneBlob.hpp"
#include "memory/Memory.hpp"

namespace gp::asset
{

bool readSceneChunk(const gp::ConstVectorView<UInt8> bytes, SceneBlobView& outView) noexcept
{
    if (bytes.size() < sizeof(SceneBlobHeader) ||
        (reinterpret_cast<UIntPtr>(bytes.data()) % alignof(SceneEntity)) != 0u)
    {
        return false;
    }

    SceneBlobHeader header{};
    gp::memory::copyMemory(&header, bytes.data(), sizeof(header));
    if (computeSceneChunkSize(header) != bytes.size())
    {
        return false;
    }

    const UInt8* cursor = bytes.data() + sizeof(SceneBlobHeader);
    SceneBlobView view{};
    view.entities = gp::ConstVectorView<SceneEntity>(reinterpret_cast<const SceneEntity*>(cursor), header.entityCount);
    cursor += UInt64{ header.entityCount } * sizeof(SceneEntity);
    view.materials = gp::ConstVectorView<AssetId>(reinterpret_cast<const AssetId*>(cursor), header.materialRefCount);
    cursor += UInt64{ header.materialRefCount } * sizeof(AssetId);
    view.lights = gp::ConstVectorView<SceneLight>(reinterpret_cast<const SceneLight*>(cursor), header.lightCount);
    cursor += UInt64{ header.lightCount } * sizeof(SceneLight);
    view.cameras = gp::ConstVectorView<SceneCamera>(reinterpret_cast<const SceneCamera*>(cursor), header.cameraCount);
    cursor += UInt64{ header.cameraCount } * sizeof(SceneCamera);
    view.skins = gp::ConstVectorView<SceneSkin>(reinterpret_cast<const SceneSkin*>(cursor), header.skinCount);
    cursor += UInt64{ header.skinCount } * sizeof(SceneSkin);
    view.joints = gp::ConstVectorView<SceneJoint>(reinterpret_cast<const SceneJoint*>(cursor), header.jointCount);

    for (UInt32 i = 0u; i < header.entityCount; ++i)
    {
        const SceneEntity& entity = view.entities[i];
        const bool hasValidParent = entity.parentIndex == kSceneNoIndex ||
                                    (entity.parentIndex >= 0 && static_cast<UInt32>(entity.parentIndex) < i);
        const bool hasValidLight =
            entity.lightIndex == kSceneNoIndex ||
            (entity.lightIndex >= 0 && static_cast<UInt32>(entity.lightIndex) < header.lightCount);
        const bool hasValidCamera =
            entity.cameraIndex == kSceneNoIndex ||
            (entity.cameraIndex >= 0 && static_cast<UInt32>(entity.cameraIndex) < header.cameraCount);
        const bool hasValidMaterials = entity.firstMaterial <= header.materialRefCount &&
                                       entity.materialCount <= header.materialRefCount - entity.firstMaterial;
        const bool hasValidSkin = entity.skinIndex == kSceneNoIndex ||
                                  (entity.skinIndex >= 0 && static_cast<UInt32>(entity.skinIndex) < header.skinCount &&
                                   entity.mesh != kInvalidAssetId);
        if (!hasValidParent || !hasValidLight || !hasValidCamera || !hasValidMaterials || !hasValidSkin)
        {
            return false;
        }
    }

    for (const SceneSkin& skin: view.skins)
    {
        if (skin.firstJoint > header.jointCount || skin.jointCount > header.jointCount - skin.firstJoint)
        {
            return false;
        }
    }
    for (const SceneJoint& joint: view.joints)
    {
        if (joint.entityIndex < 0 || static_cast<UInt32>(joint.entityIndex) >= header.entityCount)
        {
            return false;
        }
    }

    for (const SceneLight& light: view.lights)
    {
        if (light.type > SceneLightType::Spot)
        {
            return false;
        }
    }

    outView = view;
    return true;
}

}   // namespace gp::asset
