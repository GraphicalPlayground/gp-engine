# Copyright (c) - Graphical Playground. All rights reserved.
# For more information, see https://graphical-playground.com/legal
# mailto:support AT graphical-playground DOT com

include(gp-build-tool)

# Reference tangent-space generator; the mesh cooker uses it so baked normal maps decode with matching tangents.
gpStartThirdparty("mikktspace" VERSION "2020.03.26")
  gpThirdpartySource(
    URL  "https://github.com/mmikk/MikkTSpace/archive/3e895b49d05ea07e4c2133156cfa94369e19e409.tar.gz"
    HASH "SHA256=aeba65ddee85a679133d510d71d00b108f603752f90b15b9ecf7777033f6e351"
  )

  gpThirdpartySetLibraryType(STATIC)
  gpThirdpartyDisableStrictWarnings()

  gpThirdpartySetSources(
    mikktspace.c
  )

  gpThirdpartySetIncludeDirectories(".")
gpEndThirdparty()
