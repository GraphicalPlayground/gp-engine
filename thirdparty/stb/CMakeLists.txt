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
    # stb_image fails a progressive JPEG whose last Huffman code ends in the padding bits before EOI (e.g.
    # ABeautifulGame's Bishop_black_ORM.jpg, "bad huffman code"); zero-fill there like libjpeg does.
    PATCH_COMMAND git --git-dir= apply "${CMAKE_CURRENT_SOURCE_DIR}/patches/fix_jpeg_marker_zero_fill.patch"
  )

  gpThirdpartySetIncludeDirectories(".")
gpEndThirdparty()
