// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "geometry/VertexStreams.hpp"
#include "maths/vector/Vector2.hpp"
#include "maths/vector/Vector3.hpp"
#include "maths/vector/Vector4.hpp"

namespace gp::cooker
{

/// @brief Editable, importer-agnostic mesh: full-precision attribute arrays plus an indexed triangle list.
/// @details Every attribute array is either empty (absent) or holds one element per position. Importers fill it
///          as-is; the mesh cooker welds, optimizes and quantizes it. Missing normals become flat face normals;
///          missing tangents are generated with MikkTSpace from `uv0` (or an arbitrary basis when there are no UVs).
///          A zero normal or tangent marks one missing vertex, for a mesh where only some parts have the attribute.
struct MeshDescription
{
public:
    gp::Vector<math::Vector3<Float32>> positions{};   //<! Object-space positions (required).
    gp::Vector<math::Vector3<Float32>> normals{};     //<! Unit normals, or empty.
    gp::Vector<math::Vector4<Float32>> tangents{};    //<! Unit tangent in `xyz`, bitangent sign in `w`, or empty.
    gp::Vector<math::Vector2<Float32>> uv0{};         //<! First texture coordinate set, or empty.
    gp::Vector<math::Vector2<Float32>> uv1{};         //<! Second texture coordinate set, or empty.
    gp::Vector<math::Vector4<Float32>> colors{};      //<! Linear RGBA vertex colors, or empty.
    gp::Vector<rendercore::VertexSkin> skin{};        //<! Packed joint influences (`packVertexSkin`), or empty.
    gp::Vector<UInt32> indices{};                     //<! Triangle list (3 indices per triangle).
    gp::Vector<UInt32> triangleSections{};            //<! Material slot per triangle, or empty for slot 0.
    gp::Vector<UInt32> doubleSidedSlots{};            //<! Material slots whose back faces are visible.
};

}   // namespace gp::cooker
