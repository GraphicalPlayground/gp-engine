# Copyright (c) - Graphical Playground. All rights reserved.
# For more information, see https://graphical-playground.com/legal
# mailto:support AT graphical-playground DOT com

include(gp-build-tool)

# Offline mesh processing for the mesh cooker: welding, vertex cache/fetch ordering, simplification and meshlets.
gpStartThirdparty("meshoptimizer" VERSION "0.25")
  gpThirdpartySource(
    URL  "https://github.com/zeux/meshoptimizer/archive/refs/tags/v0.25.tar.gz"
    HASH "SHA256=68b2fef4e4eaad98e00c657c1e7f8982a7176e61dd7efdeaec67a025b8519be9"
  )

  gpThirdpartySetLibraryType(STATIC)

  gpThirdpartySetSources(
    src/allocator.cpp
    src/clusterizer.cpp
    src/indexanalyzer.cpp
    src/indexcodec.cpp
    src/indexgenerator.cpp
    src/overdrawoptimizer.cpp
    src/partition.cpp
    src/quantization.cpp
    src/rasterizer.cpp
    src/simplifier.cpp
    src/spatialorder.cpp
    src/stripifier.cpp
    src/vcacheoptimizer.cpp
    src/vertexcodec.cpp
    src/vertexfilter.cpp
    src/vfetchoptimizer.cpp
  )

  gpThirdpartySetIncludeDirectories("src")
gpEndThirdparty()
