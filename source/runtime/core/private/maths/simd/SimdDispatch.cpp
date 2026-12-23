// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "maths/simd/SimdDispatch.hpp"
#include "maths/simd/SimdConfig.hpp"

#if GP_ARCHITECTURE_X64 && GP_SSE2_INTRINSICS
    #include <immintrin.h>
    #if defined(_MSC_VER)
        #include <intrin.h>
    #endif
#endif

namespace gp::simd
{

#if GP_ARCHITECTURE_X64 && GP_SSE2_INTRINSICS

namespace
{

/// @brief Checks the CPU features the kernels use, and that the operating system saves the wide registers.
/// @note Not compiled for AVX2: it runs on CPUs without it. Only `_xgetbv` needs a target, on Clang and GCC.
/// @return True if the kernels can run.
    #if GP_COMPILER_CLANG || GP_COMPILER_GCC
__attribute__((target("xsave")))
    #endif
bool detectAvx2() noexcept
{
    #if defined(_MSC_VER)
    int registers[4]{};
    __cpuid(registers, 0);
    if (registers[0] < 7)
    {
        return false;
    }

    constexpr int kPopcntOsxsaveAvx = (1 << 23) | (1 << 27) | (1 << 28);
    __cpuid(registers, 1);
    if ((registers[2] & kPopcntOsxsaveAvx) != kPopcntOsxsaveAvx)
    {
        return false;
    }

    constexpr unsigned long long kXmmAndYmmState = 0x6u;
    if ((_xgetbv(0) & kXmmAndYmmState) != kXmmAndYmmState)
    {
        return false;
    }

    constexpr int kBmi1Avx2 = (1 << 3) | (1 << 5);
    __cpuidex(registers, 7, 0);
    return (registers[1] & kBmi1Avx2) == kBmi1Avx2;
    #else
    __builtin_cpu_init();
    return __builtin_cpu_supports("avx2") && __builtin_cpu_supports("bmi") && __builtin_cpu_supports("popcnt");
    #endif
}

}   // namespace

const bool g_isAvx2Available = detectAvx2();

#else

const bool g_isAvx2Available = false;

#endif

}   // namespace gp::simd
