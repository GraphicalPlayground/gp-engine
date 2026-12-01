// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#pragma once

/// @file SimdForward.hpp
/// @brief Lightweight forward-declaration header for `gp::simd` types.
/// @details Because primary SIMD register types (`Vector4F`, `QuatF`, `Mask4F`, `Mask4I`, `ScalarF`,
///          `ScalarD`) are platform-dependent aliases to hardware intrinsics (`__m128`, `float32x4_t`,
///          `v128_t`) on SIMD targets and `struct`s on scalar fallback, they cannot be safely
///          forward-declared as `struct`s without violating the One Definition Rule. Following RTM's
///          `rtm/fwd.h` design, this header exports the lightweight `SimdTypes.hpp` definitions
///          directly so downstream headers obtain exact ABI-compatible declarations.

#include "maths/simd/SimdTypes.hpp"   // IWYU pragma: export
