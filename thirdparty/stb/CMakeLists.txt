# Copyright (c) - Graphical Playground. All rights reserved.
# For more information, see https://graphical-playground.com/legal
# mailto:support AT graphical-playground DOT com

include(gp-build-tool)

# Header-only single-file libraries (stb_image is the only one consumed). Each consumer defines the matching
# STB_*_IMPLEMENTATION macro in exactly one translation unit.
gpStartThirdparty("stb" VERSION "2.30")
  gpThirdpartyGit(
    REPOSITORY "https://github.com/nothings/stb.git"
    TAG        "6b5799bae8a1fe3792691ef4b72ae26434c3e799"
  )

  gpThirdpartySetIncludeDirectories(".")
gpEndThirdparty()
