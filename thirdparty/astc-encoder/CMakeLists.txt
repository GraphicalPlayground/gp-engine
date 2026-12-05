# Copyright (c) - Graphical Playground. All rights reserved.
# For more information, see https://graphical-playground.com/legal
# mailto:support AT graphical-playground DOT com

include(gp-build-tool)

# ASTC block encoder for the texture cooker's MobileASTC platform. One static core library, no CLI.
# SSE4.1 on x86-64 hosts, NEON on arm64 hosts (Apple Silicon, ARM Linux).
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(arm64|ARM64|aarch64|AARCH64)$" OR CMAKE_OSX_ARCHITECTURES STREQUAL "arm64")
  set(GP_ASTCENC_TARGET "astcenc-neon-static")
  set(GP_ASTCENC_ISA_ARGS ASTCENC_ISA_NEON=ON ASTCENC_ISA_SSE41=OFF)
else()
  set(GP_ASTCENC_TARGET "astcenc-sse4.1-static")
  set(GP_ASTCENC_ISA_ARGS ASTCENC_ISA_SSE41=ON ASTCENC_ISA_NEON=OFF)
endif()
gpStartThirdparty("astc-encoder" VERSION "5.3.0")
  gpThirdpartySource(
    URL    "https://github.com/ARM-software/astc-encoder/archive/refs/tags/5.3.0.tar.gz"
    HASH   "SHA256=6bd248f460b90576f90a5499c0f6b8d785b3af3837bcab82607d9a3b5bba77e2"
    TARGET "${GP_ASTCENC_TARGET}"
  )

  gpThirdpartySetCMakeArgs(
    ASTCENC_UNIVERSAL_BUILD=OFF
    ${GP_ASTCENC_ISA_ARGS}
    ASTCENC_CLI=OFF
    ASTCENC_SHAREDLIB=OFF
    ASTCENC_UNITTEST=OFF
    ASTCENC_WERROR=OFF
  )
gpEndThirdparty()
