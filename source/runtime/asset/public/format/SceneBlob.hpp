// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "Asset.hpp"
#include "AssetTypes.hpp"
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include <cstddef>
#include <type_traits>

namespace gp::asset
{

/// @brief "No parent / no light / no camera" index in scene tables.
inline constexpr Int32 kSceneNoIndex = -1;

/// @brief Kind of punctual light (glTF `KHR_lights_punctual`).
enum class SceneLightType : UInt32
{
    Directional = 0,
    Point = 1,
    Spot = 2
};

/// @brief Counts at the start of the `Scene` chunk; the tables follow in field order.
/// @details Chunk layout: `SceneBlobHeader | SceneEntity[entityCount] | AssetId[materialRefCount] |
///          SceneLight[lightCount] | SceneCamera[cameraCount] | SceneSkin[skinCount] | SceneJoint[jointCount]`, with no
///          padding (every table is 8-byte sized).
struct SceneBlobHeader
{
public:
    UInt32 entityCount{ 0u };        //<! Rows in the entity table.
    UInt32 materialRefCount{ 0u };   //<! Entries in the material id table.
    UInt32 lightCount{ 0u };         //<! Rows in the light table.
    UInt32 cameraCount{ 0u };        //<! Rows in the camera table.
    UInt32 skinCount{ 0u };          //<! Rows in the skin table.
    UInt32 jointCount{ 0u };         //<! Rows in the joint table (every skin's joints, skin after skin).
};

/// @brief One scene node: local TRS, parent, and what it carries.
/// @details Parents always come before their children (`parentIndex < own index`), so instantiation is a single
///          forward pass and a cycle cannot be encoded.
struct SceneEntity
{
public:
    Float32 translation[3]{ 0.0f, 0.0f, 0.0f };      //<! Local translation.
    Int32 parentIndex{ kSceneNoIndex };              //<! Parent entity, or `kSceneNoIndex` for a root.
    Float32 rotation[4]{ 0.0f, 0.0f, 0.0f, 1.0f };   //<! Local rotation quaternion (x, y, z, w).
    Float32 scale[3]{ 1.0f, 1.0f, 1.0f };            //<! Local scale.
    Int32 lightIndex{ kSceneNoIndex };               //<! Row in the light table, or `kSceneNoIndex`.
    AssetId mesh{ kInvalidAssetId };                 //<! Mesh asset, or `kInvalidAssetId`.
    UInt32 firstMaterial{ 0u };                      //<! First entry in the material id table (one per section).
    UInt32 materialCount{ 0u };                      //<! Material id count.
    Int32 cameraIndex{ kSceneNoIndex };              //<! Row in the camera table, or `kSceneNoIndex`.
    Int32 skinIndex{ kSceneNoIndex };   //<! Row in the skin table (mesh entities only), or `kSceneNoIndex`.
};

/// @brief One light row.
struct SceneLight
{
public:
    SceneLightType type{ SceneLightType::Point };   //<! Light kind.
    Float32 color[3]{ 1.0f, 1.0f, 1.0f };           //<! Linear RGB color.
    Float32 intensity{ 1.0f };                      //<! Candela (point/spot) or lux (directional).
    Float32 range{ 0.0f };                          //<! Attenuation range; 0 means infinite.
    Float32 innerConeCos{ 1.0f };                   //<! Spot inner cone cosine.
    Float32 outerConeCos{ 0.0f };                   //<! Spot outer cone cosine.
};

/// @brief One perspective camera row.
struct SceneCamera
{
public:
    Float32 verticalFov{ 1.0f };   //<! Vertical field of view in radians.
    Float32 aspectRatio{ 0.0f };   //<! Width / height; 0 means "use the viewport".
    Float32 nearZ{ 0.1f };         //<! Near plane distance.
    Float32 farZ{ 0.0f };          //<! Far plane distance; 0 means infinite.
};

/// @brief One skin: the run of joints a skinned mesh's `VertexSkin::joints` index into.
struct SceneSkin
{
public:
    UInt32 firstJoint{ 0u };   //<! First row in the joint table.
    UInt32 jointCount{ 0u };   //<! Joint count; vertex joint indices are `< jointCount`.
};

/// @brief One joint of a skin: the entity that animates it and its bind pose.
/// @details The bone matrix of the joint is `jointWorld * inverseBindMatrix`: the inverse bind matrix moves a vertex
///          from the mesh's bind space into the joint's space.
struct SceneJoint
{
public:
    Int32 entityIndex{ kSceneNoIndex };   //<! Joint entity (any row of the entity table).
    UInt32 reserved{ 0u };                //<! Padding to 56 bytes; always 0.
    Float32 inverseBindMatrix[12]{
        1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f
    };   //<! Row-major 3x4, translation in column 3.
};

static_assert(sizeof(SceneBlobHeader) == 24, "SceneBlobHeader must be 24 bytes.");
static_assert(sizeof(SceneSkin) == 8, "SceneSkin must be 8 bytes.");
static_assert(sizeof(SceneJoint) == 56, "SceneJoint must be 56 bytes.");
static_assert(sizeof(SceneEntity) == 72, "SceneEntity must be 72 bytes.");
static_assert(offsetof(SceneEntity, mesh) == 48, "mesh must be 8-byte aligned.");
static_assert(sizeof(SceneLight) == 32, "SceneLight must be 32 bytes.");
static_assert(sizeof(SceneCamera) == 16, "SceneCamera must be 16 bytes.");
static_assert(std::is_trivially_copyable_v<SceneEntity>);
static_assert(std::is_trivially_copyable_v<SceneLight>);
static_assert(std::is_trivially_copyable_v<SceneCamera>);
static_assert(std::is_trivially_copyable_v<SceneSkin>);
static_assert(std::is_trivially_copyable_v<SceneJoint>);

/// @brief Validated views over the tables of a `Scene` chunk.
struct SceneBlobView
{
public:
    gp::ConstVectorView<SceneEntity> entities{};   //<! Entity table.
    gp::ConstVectorView<AssetId> materials{};      //<! Material id table.
    gp::ConstVectorView<SceneLight> lights{};      //<! Light table.
    gp::ConstVectorView<SceneCamera> cameras{};    //<! Camera table.
    gp::ConstVectorView<SceneSkin> skins{};        //<! Skin table.
    gp::ConstVectorView<SceneJoint> joints{};      //<! Joint table.
};

/// @brief Returns the byte size of a `Scene` chunk with the given counts.
/// @param[in] header Table counts.
/// @return Header plus every table, in bytes.
[[nodiscard]] constexpr UInt64 computeSceneChunkSize(const SceneBlobHeader& header) noexcept
{
    return sizeof(SceneBlobHeader) + UInt64{ header.entityCount } * sizeof(SceneEntity) +
           UInt64{ header.materialRefCount } * sizeof(AssetId) + UInt64{ header.lightCount } * sizeof(SceneLight) +
           UInt64{ header.cameraCount } * sizeof(SceneCamera) + UInt64{ header.skinCount } * sizeof(SceneSkin) +
           UInt64{ header.jointCount } * sizeof(SceneJoint);
}

/// @brief Validates a `Scene` chunk and views its tables in place.
/// @details Checks the exact size, then every entity: parent before child, light/camera/skin rows and the material
///          run inside their tables (a skin only on a mesh entity), then every skin's joint run and joint entity.
/// @param[in] bytes Uncompressed chunk bytes, 8-byte aligned.
/// @param[out] outView Receives the table views when valid.
/// @return False if any check fails.
[[nodiscard]] GP_ASSET_API bool readSceneChunk(const gp::ConstVectorView<UInt8> bytes, SceneBlobView& outView) noexcept;

}   // namespace gp::asset
