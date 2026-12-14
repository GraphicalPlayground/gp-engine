# Copyright (c) - Graphical Playground. All rights reserved.
# For more information, see https://graphical-playground.com/legal
# mailto:support AT graphical-playground DOT com

include(gp-build-tool)

# CPU block encoders (CMP_Core) for the texture cooker: BC4, BC5, BC6H and BC7.
# Only the four kernels are built. cmp_core.cpp, the BC1-3 kernels and core_simd_*.cpp exist only to dispatch
# BC1 to SSE/AVX/AVX-512 code, which would need per-file ISA flags.
gpStartThirdparty("compressonator" VERSION "4.5.52")
  gpThirdpartySource(
    URL  "https://github.com/GPUOpen-Tools/compressonator/archive/refs/tags/V4.5.52.tar.gz"
    HASH "SHA256=3a55094045838a6fa19185a6ac869f1265568907587a80bfcaaa3b25aca0e567"
  )

  gpThirdpartySetLibraryType(STATIC)
  gpThirdpartyDisableStrictWarnings()
  # The kernels call SSE4.1 rounding intrinsics unconditionally; every x64 cooking host has SSE4.1.
  # Clang needs the target feature to compile them, MSVC does not.
  if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    # bcn_common_kernel.h calls qsort without including <stdlib.h>; libstdc++/libc++ on Linux do not pull it in.
    # clang-cl uses the MSVC driver (MSVC=TRUE), rejects GCC-style -include, and already pulls in stdlib.h via Windows headers.
    if(NOT MSVC)
      gpThirdpartySetCompileOptions(PRIVATE -include stdlib.h)
    endif()
    if(NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^(arm64|ARM64|aarch64|AARCH64)$")
      gpThirdpartySetCompileOptions(PRIVATE -msse4.1)
    endif()
  endif()

  gpThirdpartySetSources(
    cmp_core/shaders/bc4_encode_kernel.cpp
    cmp_core/shaders/bc5_encode_kernel.cpp
    cmp_core/shaders/bc6_encode_kernel.cpp
    cmp_core/shaders/bc7_encode_kernel.cpp
  )

  gpThirdpartySetIncludeDirectories(
    cmp_core/shaders
    cmp_core/source
    applications/_libs/cmp_math
  )
gpEndThirdparty()
