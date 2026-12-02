# Copyright (c) - Graphical Playground. All rights reserved.
# For more information, see https://graphical-playground.com/legal
# mailto:support AT graphical-playground DOT com

include(gp-build-tool)

gpStartThirdparty("simdutf" VERSION "9.5.1")
  gpThirdpartyRequiresPlatforms(Windows Linux macOS iOS Android)

  gpThirdpartySource(
    URL    "https://github.com/simdutf/simdutf/archive/refs/tags/v9.5.1.tar.gz"
    HASH   "SHA256=c04207d091ad016f2b770f54b27987b9180e4dc303e758b990e7573d28eefa0d"
    TARGET "simdutf::simdutf"
  )

  # Forces a static build and keeps upstream warnings out of the engine's /WX build.
  gpThirdpartyDisableStrictWarnings()

  gpThirdpartySetCMakeArgs(
    SIMDUTF_TESTS=OFF
    SIMDUTF_BENCHMARKS=OFF
    SIMDUTF_TOOLS=OFF
    SIMDUTF_FUZZERS=OFF
    SIMDUTF_ICONV=OFF
  )
gpEndThirdparty()
