# Copyright (c) - Graphical Playground. All rights reserved.
# For more information, see https://graphical-playground/legal
# mailto:support AT graphical-playground DOT com

include(gp-build-tool)

gpStartModule(renderer)
  # Test-only: the GPU suites compile the shipped HLSL (ADR-0069). The renderer itself never links a compiler.
  gpEnableTests(DEPENDENCIES shaderc/base gp::thirdparty::stb)

  gpAddDependency(PUBLIC core)
  gpAddDependency(PUBLIC rhi/base)
  gpAddDependency(PUBLIC rdg)
  gpAddDependency(PUBLIC rendercore)
gpEndModule()
