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

  # SYSTEM: LunarG Vulkan SDK (only when the SDK actually exports Vulkan::dxc_lib; otherwise fall through to BINARY)
  if(TARGET Vulkan::dxc_lib)
    gpThirdpartySystem(
      FIND_PACKAGE Vulkan
      TARGET       Vulkan::dxc_lib
    )
  endif()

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
    URL  "https://github.com/GraphicalPlayground/gp-thirdparties/releases/download/dxc-1.9.2609/dxc-1.9.2609-windows-x64.zip"
    HASH "SHA256=a917f8efe688ec8ee74eb71f502a68ab84e3ab2c816922696a70a22f34285d1c"
  )

  # Binary fallback: macOS uses LunarG Vulkan SDK, but we can also provide a binary fallback for convenience.
  gpThirdpartyBinary(
    PLATFORMS macOS
    COMPILERS Clang
    URL  "https://github.com/GraphicalPlayground/gp-thirdparties/releases/download/dxc-1.9.2609/dxc-1.9.2609-macos-arm64.tar.gz"
    HASH "SHA256=56141688d291f851713f9a9e64c8206cc864de851350236a37b5920d2211e9bb"
  )
gpEndThirdparty()
