# Copyright (c) - Graphical Playground. All rights reserved.
# For more information, see https://graphical-playground.com/legal
# mailto:support AT graphical-playground DOT com

include(gp-build-tool)

gpStartThirdparty("simdjson" VERSION "5.3.0")
  gpThirdpartyRequiresPlatforms(Windows Linux macOS iOS Android)

  gpThirdpartySource(
    URL    "https://github.com/simdjson/simdjson/archive/refs/tags/v5.3.0.tar.gz"
    HASH   "SHA256=5e59df8bd3fa760937e6a2ca68193399c85b52b5042716700b149a734737dced"
    TARGET "simdjson::simdjson"
  )

  # Forces a static build (simdjson's DLL mode relies on WINDOWS_EXPORT_ALL_SYMBOLS) and
  # keeps upstream warnings out of the engine's /WX build.
  gpThirdpartyDisableStrictWarnings()

  gpThirdpartySetCMakeArgs(
    SIMDJSON_INSTALL=OFF
    SIMDJSON_DEVELOPER_MODE=OFF
    SIMDJSON_BUILD_STATIC_LIB=OFF

    # Must match FASTGLTF_WINDOWS_MEMORY_MAP (both off: avoids onecore + Win10 1803 floor).
    SIMDJSON_ENABLE_MEMORY_FILE_MAPPING_ON_WINDOWS=OFF
  )
gpEndThirdparty()
