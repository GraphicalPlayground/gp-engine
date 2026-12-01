// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"

#if !defined(GP_NO_INTRINSICS)
    #if GP_ARCHITECTURE_X86 || GP_ARCHITECTURE_X64
        #if defined(__AVX2__)
            #define GP_AVX2_INTRINSICS GP_TRUE
            #define GP_FMA_INTRINSICS  GP_TRUE
            #define GP_AVX_INTRINSICS  GP_TRUE
            #define GP_SSE4_INTRINSICS GP_TRUE
            #define GP_SSE3_INTRINSICS GP_TRUE
            #define GP_SSE2_INTRINSICS GP_TRUE
        #elif defined(__AVX__)
            #define GP_AVX_INTRINSICS  GP_TRUE
            #define GP_SSE4_INTRINSICS GP_TRUE
            #define GP_SSE3_INTRINSICS GP_TRUE
            #define GP_SSE2_INTRINSICS GP_TRUE
        #elif defined(__SSE4_1__)
            #define GP_SSE4_INTRINSICS GP_TRUE
            #define GP_SSE3_INTRINSICS GP_TRUE
            #define GP_SSE2_INTRINSICS GP_TRUE
        #elif defined(__SSSE3__)
            #define GP_SSE3_INTRINSICS GP_TRUE
            #define GP_SSE2_INTRINSICS GP_TRUE
        #elif GP_ARCHITECTURE_X64 || defined(__SSE2__) || (defined(_M_IX86_FP) && (_M_IX86_FP >= 2))
            #define GP_SSE2_INTRINSICS GP_TRUE
        #endif

        #if defined(__FMA__) && !defined(GP_FMA_INTRINSICS)
            #define GP_FMA_INTRINSICS GP_TRUE
        #endif
    #endif

    #if GP_ARCHITECTURE_ARM64
        #define GP_NEON_INTRINSICS   GP_TRUE
        #define GP_NEON64_INTRINSICS GP_TRUE
    #elif GP_ARCHITECTURE_ARM32 && (defined(__ARM_NEON) || defined(__ARM_NEON__))
        #define GP_NEON_INTRINSICS GP_TRUE
    #endif

    #if GP_ARCHITECTURE_WASM && defined(__wasm_simd128__)
        #define GP_WASM128_INTRINSICS GP_TRUE
    #endif
#endif

#if !defined(GP_AVX_INTRINSICS)
    #define GP_AVX_INTRINSICS GP_FALSE
#endif
#if !defined(GP_AVX2_INTRINSICS)
    #define GP_AVX2_INTRINSICS GP_FALSE
#endif
#if !defined(GP_FMA_INTRINSICS)
    #define GP_FMA_INTRINSICS GP_FALSE
#endif
#if !defined(GP_SSE2_INTRINSICS)
    #define GP_SSE2_INTRINSICS GP_FALSE
#endif
#if !defined(GP_SSE3_INTRINSICS)
    #define GP_SSE3_INTRINSICS GP_FALSE
#endif
#if !defined(GP_SSE4_INTRINSICS)
    #define GP_SSE4_INTRINSICS GP_FALSE
#endif
#if !defined(GP_NEON_INTRINSICS)
    #define GP_NEON_INTRINSICS GP_FALSE
#endif
#if !defined(GP_NEON64_INTRINSICS)
    #define GP_NEON64_INTRINSICS GP_FALSE
#endif
#if !defined(GP_WASM128_INTRINSICS)
    #define GP_WASM128_INTRINSICS GP_FALSE
#endif

// If SSE2, NEON, and WASM SIMD aren't used, we default to the scalar implementation
#if !GP_NO_INTRINSICS && !GP_SSE2_INTRINSICS && !GP_NEON_INTRINSICS && !GP_WASM128_INTRINSICS
    #undef GP_NO_INTRINSICS
    #define GP_NO_INTRINSICS GP_TRUE
#endif

#if GP_SSE2_INTRINSICS
    #include <emmintrin.h>
    #include <xmmintrin.h>

    #if !defined(GP_SIMD_CALL) && !defined(GP_USE_VECTORCALL)
        #if GP_COMPILER_MSVC && !defined(_MANAGED) && !defined(_M_CEE) && (!defined(_M_IX86_FP) || (_M_IX86_FP > 1))
            #define GP_USE_VECTORCALL GP_TRUE
        #elif defined(_MSC_VER) && defined(__clang__)
            #define GP_USE_VECTORCALL GP_TRUE
        #endif
    #endif
#endif

#if GP_SSE3_INTRINSICS
    #include <pmmintrin.h>
    #include <tmmintrin.h>
#endif

#if GP_SSE4_INTRINSICS
    #include <smmintrin.h>
#endif

#if GP_AVX_INTRINSICS
    #include <immintrin.h>
#endif

#if GP_WASM128_INTRINSICS
    #include <wasm_simd128.h>
#endif

#if GP_NEON64_INTRINSICS && GP_COMPILER_MSVC
    // MSVC specific header
    #include <arm64_neon.h>
#elif GP_NEON_INTRINSICS
    #include <arm_neon.h>
#endif

#if !defined(GP_SIMD_CALL)
    #if defined(GP_USE_VECTORCALL)
        #define GP_SIMD_CALL __vectorcall
    #else
        #define GP_SIMD_CALL
    #endif
#endif

namespace gp::simd
{

/// @brief Identifies the active SIMD instruction set backend selected at compile time.
enum class Backend : gp::UInt8
{
    Scalar,   // Portable scalar fallback with no hardware SIMD intrinsics.
    SSE2,     // x86/x64 SSE2 baseline (may also enable SSE3, SSE4.1, AVX, AVX2, and FMA).
    NEON32,   // 32-bit ARM NEON (single-precision SIMD; double-precision uses scalar lanes).
    NEON64,   // 64-bit ARM AArch64 NEON (both single- and double-precision SIMD).
    Wasm128   // WebAssembly 128-bit SIMD (`v128_t`).
};

#if GP_SSE2_INTRINSICS
inline constexpr Backend kActiveBackend = Backend::SSE2;
#elif GP_NEON64_INTRINSICS
inline constexpr Backend kActiveBackend = Backend::NEON64;
#elif GP_NEON_INTRINSICS
inline constexpr Backend kActiveBackend = Backend::NEON32;
#elif GP_WASM128_INTRINSICS
inline constexpr Backend kActiveBackend = Backend::Wasm128;
#else
inline constexpr Backend kActiveBackend = Backend::Scalar;
#endif

/// @brief Compile-time flags mirroring SimdConfig.hpp macros for `if constexpr` branching.
inline constexpr bool kHasSSE2 =
#if defined(GP_SSE2_INTRINSICS) && GP_SSE2_INTRINSICS
    true;
#else
    false;
#endif

inline constexpr bool kHasSSE3 =
#if defined(GP_SSE3_INTRINSICS) && GP_SSE3_INTRINSICS
    true;
#else
    false;
#endif

inline constexpr bool kHasSSE4 =
#if GP_SSE4_INTRINSICS
    true;
#else
    false;
#endif

inline constexpr bool kHasAVX =
#if GP_AVX_INTRINSICS
    true;
#else
    false;
#endif

inline constexpr bool kHasAVX2 =
#if GP_AVX2_INTRINSICS
    true;
#else
    false;
#endif

inline constexpr bool kHasFMA =
#if GP_FMA_INTRINSICS
    true;
#else
    false;
#endif

inline constexpr bool kHasNEON =
#if GP_NEON_INTRINSICS
    true;
#else
    false;
#endif

inline constexpr bool kHasNEON64 =
#if GP_NEON64_INTRINSICS
    true;
#else
    false;
#endif

inline constexpr bool kHasWasm128 =
#if GP_WASM128_INTRINSICS
    true;
#else
    false;
#endif

inline constexpr bool kIsScalarFallback = (kActiveBackend == Backend::Scalar);

inline constexpr bool kUsesVectorCall =
#if GP_USE_VECTORCALL
    true;
#else
    false;
#endif

}   // namespace gp::simd
