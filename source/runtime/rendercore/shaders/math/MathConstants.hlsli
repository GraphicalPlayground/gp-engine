// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Math constants shared by every shader domain. One definition, so two headers that both need `kPi` never collide.
//
// Mounted at `/Engine/RenderCore`; include it as `#include "/Engine/RenderCore/math/MathConstants.hlsli"`.

#pragma once

static const float kPi = 3.14159265f;
