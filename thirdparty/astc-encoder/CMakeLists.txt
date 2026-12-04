# Copyright (c) - Graphical Playground. All rights reserved.
# For more information, see https://graphical-playground.com/legal
# mailto:support AT graphical-playground DOT com

include(gp-build-tool)

# ASTC block encoder for the texture cooker's MobileASTC platform. One SSE4.1 static core library, no CLI.
gpStartThirdparty("astc-encoder" VERSION "5.3.0")
  gpThirdpartySource(
    URL    "https://github.com/ARM-software/astc-encoder/archive/refs/tags/5.3.0.tar.gz"
    HASH   "SHA256=6bd248f460b90576f90a5499c0f6b8d785b3af3837bcab82607d9a3b5bba77e2"
    TARGET "astcenc-sse4.1-static"
  )

  gpThirdpartySetCMakeArgs(
    ASTCENC_UNIVERSAL_BUILD=OFF
    ASTCENC_ISA_SSE41=ON
    ASTCENC_CLI=OFF
    ASTCENC_SHAREDLIB=OFF
    ASTCENC_UNITTEST=OFF
    ASTCENC_WERROR=OFF
  )
gpEndThirdparty()
