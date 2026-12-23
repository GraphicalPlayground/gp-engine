// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// The one rule that turns a normal toward the viewer, shared by every pass that shades a surface so the raster image
// and the path-traced reference agree.

#pragma once

/// `-1` when the viewer sees the back of a triangle, `+1` otherwise. The vertex normal defines the front, not the
/// winding: a mirrored instance reverses the winding.
float getFacingSide(float3 geometricNormal, float3 vertexNormal, float3 viewDirection)
{
    return (dot(geometricNormal, viewDirection) * dot(geometricNormal, vertexNormal) < 0.0f) ? -1.0f : 1.0f;
}

/// Shading normal as seen from `viewDirection` (unit, away from the surface). A back face reverses the whole normal, as
/// glTF asks for double-sided materials. A normal that still leans away (a strong normal map or a coarse silhouette) is
/// bent just enough to be visible, which stays continuous where a fallback normal would jump.
float3 turnNormalToViewer(float3 normal, float side, float3 viewDirection)
{
    const float kMinNoV = 0.001f;
    const float3 facing = normal * side;
    const float NoV = dot(facing, viewDirection);
    return (NoV > kMinNoV) ? facing : normalize(facing + viewDirection * (kMinNoV - NoV));
}

/// `0` when light from `L` arrives behind the side of a thin sheet that the viewer sees, `1` otherwise. A normal map can
/// tilt toward a light behind the sheet, and the bias of a shadow map lets that light through. A closed body shadows
/// itself. `surfaceNormal` is the vertex normal on the viewer's side.
float getSheetVisibility(bool isDoubleSided, float3 surfaceNormal, float3 L)
{
    return (isDoubleSided && dot(surfaceNormal, L) <= 0.0f) ? 0.0f : 1.0f;
}
