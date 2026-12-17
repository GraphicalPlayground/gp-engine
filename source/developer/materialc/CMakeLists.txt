# Copyright (c) - Graphical Playground. All rights reserved.
# For more information, see https://graphical-playground/legal
# mailto:support AT graphical-playground DOT com

include(gp-build-tool)

gpStartModule(materialc)
  # WHITEBOX: `MaterialCompiler.tests` compiles the generated HLSL with DXC against the real MaterialTemplate.hlsli.
  gpEnableTests(WHITEBOX)

  gpAddDependency(PUBLIC core)
  gpAddDependency(PUBLIC rendercore)
  # Test-only today: the DXC compile check of the generated HLSL. The host compile hook (P8.1 wiring) will use it too.
  gpAddDependency(PRIVATE shaderc/dxc)
gpEndModule()
