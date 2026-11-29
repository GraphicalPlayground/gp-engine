# Copyright (c) - Graphical Playground. All rights reserved.
# For more information, see https://graphical-playground.com/legal
# mailto:support AT graphical-playground DOT com

include(gp-build-tool)

# DXC exposes a COM/C-ABI so the Release import lib is ABI-safe in Debug builds.
# Pre-populate Vulkan_dxc_LIBRARY_DEBUG before FindVulkan runs to silence the warning.
if(WIN32 AND DEFINED ENV{VULKAN_SDK} AND NOT Vulkan_dxc_DEBUG_LIBRARY)
  if(EXISTS "$ENV{VULKAN_SDK}/Lib/dxcompiler.lib")
    set(Vulkan_dxc_DEBUG_LIBRARY "$ENV{VULKAN_SDK}/Lib/dxcompiler.lib" CACHE FILEPATH "" FORCE)
  endif()
endif()

find_package(Vulkan COMPONENTS dxc QUIET)

gpStartThirdparty("dxc" VERSION "1.9.2609")
  gpThirdpartyRequiresPlatforms(Windows Linux macOS)

  # SYSTEM: LunarG Vulkan SDK (works on Windows, Linux, and macOS)
  gpThirdpartySystem(
    FIND_PACKAGE Vulkan
    TARGET       Vulkan::dxc_lib
  )

  # BINARY fallback: Linux official release already uses include/, lib/, bin/
  gpThirdpartyBinary(
    PLATFORMS Linux
    COMPILERS GCC Clang
    URL  "https://github.com/GraphicalPlayground/gp-thirdparties/releases/download/dxc-1.9.2609/dxc-1.9.2609-linux-x86-x64.tar.gz"
    HASH "SHA256=96faadc7f5c282d2ffda49804beb4c3ee38127bc252b723234e3c5cdf7aa39a1"
  )

  # BINARY fallback: Windows requires repacking inc/ + lib/x64/ + bin/x64/ into include/ + lib/ + bin/
  gpThirdpartyBinary(
    PLATFORMS Windows
    COMPILERS MSVC Clang Clang-CL
    URL  "https://github.com/GraphicalPlayground/gp-thirdparties/releases/download/dxc-1.9.2609/dxc-1.9.2609-windows-x64.rar"
    HASH "SHA256=48f055fcd731ffaf561cb52eca06302068bfb98ae2eb403df1e4edf24bbd9a33"
  )

  # Binary fallback: macOS uses LunarG Vulkan SDK, but we can also provide a binary fallback for convenience.
  gpThirdpartyBinary(
    PLATFORMS macOS
    COMPILERS Clang
    URL  "https://github.com/GraphicalPlayground/gp-thirdparties/releases/download/dxc-1.9.2609/dxc-1.9.2609-macos-arm64.tar.gz"
    HASH "SHA256=c0b0a24d20e34a4bbdf0b8f4c6cf509f291b36dea5a7c2c72e58148dad80be2d"
  )
gpEndThirdparty()
