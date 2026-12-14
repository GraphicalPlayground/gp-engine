# Copyright (c) - Graphical Playground. All rights reserved.
# For more information, see https://graphical-playground/legal
# mailto:support AT graphical-playground DOT com

include(gp-build-tool)

gpStartModule(shaderc/vulkan)
  # WHITEBOX: `RenderCoreReflection*` drives DXC and spirv-reflect directly on the raw SPIR-V.
  gpEnableTests(WHITEBOX)

  gpAddDependency(PUBLIC core)
  gpAddDependency(PUBLIC shaderc/base)

  gpAddDependency(PRIVATE shaderc/dxc)
  # Header-only layouts checked against their HLSL mirror by `RenderCoreReflection*` (ADR-0066 R6).
  gpAddDependency(PRIVATE rendercore)
  gpAddDependency(PRIVATE gp::thirdparty::spirv_reflect)
  gpAddDependency(PRIVATE gp::thirdparty::spirv_cross)
gpEndModule()
