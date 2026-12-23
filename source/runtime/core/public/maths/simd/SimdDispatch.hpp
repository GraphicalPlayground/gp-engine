// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreAPI.hpp"
#include "CoreMinimal.hpp"

namespace gp::simd
{

/// @brief True if this CPU and operating system can run the kernels of `maths/simd/avx2`. Always false outside x64.
/// @details `SimdConfig.hpp` describes what the whole engine is compiled for (SSE2 on x64). This is about the machine
/// it
///          runs on: a few hot loops are also compiled for AVX2 and selected at runtime, which doubles their width
///          without raising the minimum hardware requirement.
/// @note Set during static initialization. Code that runs earlier reads false, and takes the portable path.
extern GP_CORE_API const bool g_isAvx2Available;

}   // namespace gp::simd
