// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"    // IWYU pragma: keep
#include "containers/strings/String.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "material/CompiledMaterialLayout.hpp"
#include "MaterialC.hpp"

namespace gp::materialc
{

/// @brief Index of a node in its `MaterialGraph`.
using MaterialNodeId = UInt32;

/// @brief Sentinel for "no node".
inline constexpr MaterialNodeId kInvalidMaterialNode = 0xFFFFFFFFu;

/// @brief What a material graph node computes (node set v1).
enum class MaterialNodeKind : UInt8
{
    Constant = 0,         //<! `float1..4` literal.
    ScalarParameter,      //<! Per-instance `float`.
    VectorParameter,      //<! Per-instance `float4`.
    TextureParameter,     //<! Per-instance texture; only a `TextureSample` reads it.
    TextureSample,        //<! `float4` sample of a texture parameter at a UV.
    TexCoord,             //<! UV set 0 (`float2`).
    WorldPosition,        //<! World-space position (`float3`).
    VertexColor,          //<! Linear vertex color (`float4`).
    Time,                 //<! Seconds (`float`).
    CustomInterpolator,   //<! Its input is evaluated per vertex and read interpolated per pixel.
    Add,                  //<! `a + b`.
    Subtract,             //<! `a - b`.
    Multiply,             //<! `a * b`.
    Divide,               //<! `a / b`.
    Min,                  //<! `min(a, b)`.
    Max,                  //<! `max(a, b)`.
    Dot,                  //<! `dot(a, b)` (`float`).
    Power,                //<! `pow(a, b)`.
    Lerp,                 //<! `lerp(a, b, t)`.
    Saturate,             //<! `saturate(a)`.
    Sin,                  //<! `sin(a)`.
    Cos,                  //<! `cos(a)`.
    Abs,                  //<! `abs(a)`.
    Floor,                //<! `floor(a)`.
    Frac,                 //<! `frac(a)`.
    Sqrt,                 //<! `sqrt(a)`.
    Normalize,            //<! `normalize(a)`.
    Swizzle,              //<! Reorders or selects components (`a.zyx`, `a.xx`).
    Append,               //<! Concatenates components (`float3(a.xy, b)`).
    NormalMapUnpack,      //<! Two-channel tangent-space normal map sample to a unit `float3`.
    CollectionParameter   //<! Global `float4` shared by every material (parameter collection slot).
};

/// @brief How a `TextureSample` decodes its texels.
enum class MaterialTextureSampleMode : UInt8
{
    Linear = 0,   //<! Data texture (masks, normal maps): texels used as stored.
    Color = 1     //<! sRGB color texture: RGB decoded to linear.
};

/// @brief Material attributes a graph can drive. Each maps to one field of the template's output structs.
enum class MaterialOutput : UInt8
{
    BaseColor = 0,         //<! Pixel, `float3`.
    Metallic,              //<! Pixel, `float`.
    Roughness,             //<! Pixel, `float`.
    Normal,                //<! Pixel, `float3`, tangent space.
    Emissive,              //<! Pixel, `float3`.
    Opacity,               //<! Pixel, `float`; tested only when the material is masked.
    AmbientOcclusion,      //<! Pixel, `float`.
    WorldPositionOffset,   //<! Vertex, `float3`.
    CustomInterpolator0,   //<! Vertex, `float1..4`; set by `addCustomInterpolator`.
    CustomInterpolator1,   //<! Vertex.
    CustomInterpolator2,   //<! Vertex.
    CustomInterpolator3,   //<! Vertex.
    Count
};

/// @brief Number of `MaterialOutput` values.
inline constexpr UInt32 kMaterialOutputCount = static_cast<UInt32>(MaterialOutput::Count);

/// @brief Tells whether an output is evaluated per vertex.
/// @param[in] output Output to classify.
/// @return True for world position offset and the custom interpolators.
[[nodiscard]] constexpr bool isVertexMaterialOutput(const MaterialOutput output) noexcept
{
    return static_cast<UInt8>(output) >= static_cast<UInt8>(MaterialOutput::WorldPositionOffset);
}

/// @brief Component count of an output's template field.
/// @param[in] output Output to query.
/// @return `1`, `3`, or `4` (custom interpolators take up to 4).
[[nodiscard]] constexpr UInt32 getMaterialOutputWidth(const MaterialOutput output) noexcept
{
    switch (output)
    {
    case MaterialOutput::Metallic:
    case MaterialOutput::Roughness:
    case MaterialOutput::Opacity:
    case MaterialOutput::AmbientOcclusion:
        return 1u;
    case MaterialOutput::CustomInterpolator0:
    case MaterialOutput::CustomInterpolator1:
    case MaterialOutput::CustomInterpolator2:
    case MaterialOutput::CustomInterpolator3:
        return 4u;
    default:
        return 3u;
    }
}

/// @brief One node of a material graph.
/// @details Inputs always name lower node ids, so a graph is a DAG by construction and its node order is a valid
///          evaluation order.
struct MaterialNode
{
    MaterialNodeKind kind{ MaterialNodeKind::Constant };   ///< What the node computes.
    UInt8 componentCount{ 1u };   ///< Width of a `Constant`; of a `Swizzle`, the selected component count.
    MaterialTextureSampleMode sampleMode{ MaterialTextureSampleMode::Linear };   ///< `TextureSample` decoding.
    UInt8 swizzle[4]{ 0u, 1u, 2u, 3u };   ///< `Swizzle` source component of each result component.
    MaterialNodeId inputs[3]{ kInvalidMaterialNode, kInvalidMaterialNode, kInvalidMaterialNode };   ///< Operands.
    UInt32 interpolatorIndex{ 0u };               ///< `CustomInterpolator` slot, or `CollectionParameter` vector slot.
    Float32 value[4]{ 0.0f, 0.0f, 0.0f, 0.0f };   ///< `Constant` literal or parameter default.
    gp::String name{};                            ///< Parameter name.
};

/// @brief Author-facing material description: a DAG of nodes plus the attributes it drives.
/// @details The source the compiler lowers to typed SSA IR (`MaterialIR.hpp`). It does no type checking: a width
///          mismatch is reported by `compileMaterial`, with the offending node id.
class GP_MATERIALC_API MaterialGraph final
{
public:
    /// @brief Adds a `float` literal.
    /// @param[in] x Value.
    /// @return Node id.
    MaterialNodeId addConstant(Float32 x) noexcept;

    /// @brief Adds a `float1..4` literal.
    /// @param[in] value Components; only the first `componentCount` are used.
    /// @param[in] componentCount Width in `[1, 4]`.
    /// @return Node id.
    MaterialNodeId addConstant(const Float32 (&value)[4], UInt32 componentCount) noexcept;

    /// @brief Adds a per-instance `float` parameter. Parameters with the same name are one parameter.
    /// @param[in] name Parameter name, unique per kind.
    /// @param[in] defaultValue Value of the parent material.
    /// @return Node id.
    MaterialNodeId addScalarParameter(gp::StringView name, Float32 defaultValue) noexcept;

    /// @brief Adds a per-instance `float4` parameter.
    /// @param[in] name Parameter name, unique per kind.
    /// @param[in] defaultValue Value of the parent material.
    /// @return Node id.
    MaterialNodeId addVectorParameter(gp::StringView name, const Float32 (&defaultValue)[4]) noexcept;

    /// @brief Adds a per-instance texture parameter.
    /// @param[in] name Parameter name, unique per kind.
    /// @return Node id, usable only as the texture of `addTextureSample`.
    MaterialNodeId addTextureParameter(gp::StringView name) noexcept;

    /// @brief Adds a read of a global parameter collection vector (`float4`).
    /// @details Collections are shared by every material and set at runtime without recompiling (e.g. weather
    ///          wetness); `slot` must be below `rendercore::kMaterialCollectionVectorCount`.
    /// @param[in] slot Collection vector index.
    /// @return Node id.
    MaterialNodeId addCollectionParameter(UInt32 slot) noexcept;

    /// @brief Adds a texture sample (`float4`).
    /// @param[in] texture A `TextureParameter` node.
    /// @param[in] uv A `float2` node.
    /// @param[in] mode How the texels are decoded.
    /// @return Node id.
    MaterialNodeId addTextureSample(MaterialNodeId texture, MaterialNodeId uv, MaterialTextureSampleMode mode) noexcept;

    /// @brief Adds a geometry or frame input (`TexCoord`, `WorldPosition`, `VertexColor`, `Time`).
    /// @param[in] kind One of the four input kinds.
    /// @return Node id.
    MaterialNodeId addInput(MaterialNodeKind kind) noexcept;

    /// @brief Adds a custom interpolator: `vertexValue` is evaluated per vertex, the node reads it per pixel.
    /// @param[in] vertexValue A `float1..4` node evaluated in the vertex stage.
    /// @return Node id, or `kInvalidMaterialNode` when all `rendercore::kMaxMaterialCustomInterpolators` are used.
    MaterialNodeId addCustomInterpolator(MaterialNodeId vertexValue) noexcept;

    /// @brief Adds a one-operand node (`Saturate` .. `Normalize`, `NormalMapUnpack`).
    /// @param[in] kind Operation.
    /// @param[in] a Operand.
    /// @return Node id.
    MaterialNodeId addUnary(MaterialNodeKind kind, MaterialNodeId a) noexcept;

    /// @brief Adds a two-operand node (`Add` .. `Power`, `Append`).
    /// @param[in] kind Operation.
    /// @param[in] a First operand.
    /// @param[in] b Second operand.
    /// @return Node id.
    MaterialNodeId addBinary(MaterialNodeKind kind, MaterialNodeId a, MaterialNodeId b) noexcept;

    /// @brief Adds `lerp(a, b, t)`.
    /// @param[in] a Value at `t == 0`.
    /// @param[in] b Value at `t == 1`.
    /// @param[in] t Blend factor (scalar or same width).
    /// @return Node id.
    MaterialNodeId addLerp(MaterialNodeId a, MaterialNodeId b, MaterialNodeId t) noexcept;

    /// @brief Adds a swizzle from a mask such as `"zyx"` or `"xx"`.
    /// @param[in] a Operand.
    /// @param[in] mask One to four characters from `xyzw` (or `rgba`).
    /// @return Node id, or `kInvalidMaterialNode` when the mask is malformed.
    MaterialNodeId addSwizzle(MaterialNodeId a, gp::StringView mask) noexcept;

    /// @brief Connects an output; a later call for the same output replaces the earlier one.
    /// @param[in] output Attribute to drive (not a custom interpolator: use `addCustomInterpolator`).
    /// @param[in] value Node computing it.
    void setOutput(MaterialOutput output, MaterialNodeId value) noexcept;

    /// @brief Sets whether the opacity output is tested (alpha-masked material).
    /// @param[in] isMasked True to test.
    void setMasked(bool isMasked) noexcept
    {
        m_isMasked = isMasked;
    }

    /// @brief Sets whether back faces render.
    /// @param[in] isTwoSided True to disable back-face culling.
    void setTwoSided(bool isTwoSided) noexcept
    {
        m_isTwoSided = isTwoSided;
    }

    /// @brief Sets the lighting model the outputs feed.
    /// @param[in] shadingModel Lighting model.
    void setShadingModel(rendercore::MaterialShadingModel shadingModel) noexcept
    {
        m_shadingModel = shadingModel;
    }

    /// @brief Returns the nodes, in id order.
    /// @return View of every node.
    [[nodiscard]] const gp::Vector<MaterialNode>& getNodes() const noexcept
    {
        return m_nodes;
    }

    /// @brief Returns the node driving an output.
    /// @param[in] output Attribute to query.
    /// @return Node id, or `kInvalidMaterialNode` when unconnected.
    [[nodiscard]] MaterialNodeId getOutput(const MaterialOutput output) const noexcept
    {
        return m_outputs[static_cast<UInt32>(output)];
    }

    /// @brief Tells whether the opacity output is tested.
    /// @return True for an alpha-masked material.
    [[nodiscard]] bool isMasked() const noexcept
    {
        return m_isMasked;
    }

    /// @brief Tells whether back faces render.
    /// @return True when two-sided.
    [[nodiscard]] bool isTwoSided() const noexcept
    {
        return m_isTwoSided;
    }

    /// @brief Returns the lighting model.
    /// @return Shading model.
    [[nodiscard]] rendercore::MaterialShadingModel getShadingModel() const noexcept
    {
        return m_shadingModel;
    }

private:
    /// @brief Appends a node.
    /// @param[in] node Node to append.
    /// @return Its id.
    MaterialNodeId pushNode(MaterialNode&& node) noexcept;

    gp::Vector<MaterialNode> m_nodes{};
    MaterialNodeId m_outputs[kMaterialOutputCount]{ kInvalidMaterialNode, kInvalidMaterialNode, kInvalidMaterialNode,
                                                    kInvalidMaterialNode, kInvalidMaterialNode, kInvalidMaterialNode,
                                                    kInvalidMaterialNode, kInvalidMaterialNode, kInvalidMaterialNode,
                                                    kInvalidMaterialNode, kInvalidMaterialNode, kInvalidMaterialNode };
    UInt32 m_interpolatorCount{ 0u };
    rendercore::MaterialShadingModel m_shadingModel{ rendercore::MaterialShadingModel::DefaultLit };
    bool m_isMasked{ false };
    bool m_isTwoSided{ false };
};

}   // namespace gp::materialc
