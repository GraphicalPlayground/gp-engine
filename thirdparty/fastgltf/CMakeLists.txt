# Copyright (c) - Graphical Playground. All rights reserved.
# For more information, see https://graphical-playground.com/legal
# mailto:support AT graphical-playground DOT com

include(gp-build-tool)

gpStartThirdparty("fastgltf" VERSION "1.0.2")
  gpThirdpartyRequiresPlatforms(Windows Linux macOS)
  gpThirdpartyDependsOn(simdjson simdutf)

  gpThirdpartySource(
    URL    "https://github.com/spnda/fastgltf/archive/refs/tags/v1.0.2.tar.gz"
    HASH   "SHA256=a0c5eb24f39e1fc5f54f104ca30648856f8618a6d8eaf3fcc15f1c0ac65de073"
    TARGET "fastgltf::fastgltf"
  )

  # Forces a static build, consistent with simdjson/simdutf, and silences upstream warnings.
  gpThirdpartyDisableStrictWarnings()

  gpThirdpartySetCMakeArgs(
    FASTGLTF_USE_64BIT_FLOAT=OFF

    FASTGLTF_ENABLE_CPP_MODULES=OFF
    FASTGLTF_USE_STD_MODULE=OFF

    # Reuse the simdjson::simdjson / simdutf::simdutf targets from thirdparty/ (see gpThirdpartyDependsOn).
    FASTGLTF_DOWNLOAD_SIMDJSON=OFF
    FASTGLTF_DOWNLOAD_SIMDUTF=OFF

    # Must match SIMDJSON_ENABLE_MEMORY_FILE_MAPPING_ON_WINDOWS in thirdparty/simdjson.
    FASTGLTF_WINDOWS_MEMORY_MAP=OFF

    FASTGLTF_ENABLE_INSTALL=OFF
    FASTGLTF_ENABLE_TESTS=OFF
    FASTGLTF_ENABLE_EXAMPLES=OFF
    FASTGLTF_ENABLE_DOCS=OFF
    FASTGLTF_ENABLE_FUZZING=OFF

    FASTGLTF_ENABLE_GLTF_RS=OFF
    FASTGLTF_ENABLE_ASSIMP=OFF
  )

  # clang-cl lowers fastgltf's `_Float16` accessor conversions to compiler-rt helpers (`__extendhfsf2`), but lld-link
  # only pulls the MSVC runtime: hand consumers the clang builtins archive explicitly.
  if(MSVC AND CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    execute_process(
      COMMAND "${CMAKE_CXX_COMPILER}" /clang:-print-libgcc-file-name /clang:--rtlib=compiler-rt
      OUTPUT_VARIABLE _gpFastgltfClangBuiltins
      OUTPUT_STRIP_TRAILING_WHITESPACE
    )
    file(TO_CMAKE_PATH "${_gpFastgltfClangBuiltins}" _gpFastgltfClangBuiltins)
    if(EXISTS "${_gpFastgltfClangBuiltins}")
      gpThirdpartySetLinkLibraries(INTERFACE "${_gpFastgltfClangBuiltins}")
    endif()
  endif()
gpEndThirdparty()
