# Copyright (c) - Graphical Playground. All rights reserved.
# For more information, see https://graphical-playground/legal
# mailto:support AT graphical-playground DOT com

include(gp-build-tool)

gpStartModule(shaderc/vulkan)
  gpEnableTests()

  gpAddDependency(PUBLIC core)
  gpAddDependency(PUBLIC shaderc/base)

  gpAddDependency(PRIVATE shaderc/dxc)
  gpAddDependency(PRIVATE gp::thirdparty::spirv_reflect)
  gpAddDependency(PRIVATE gp::thirdparty::spirv_cross)
gpEndModule()
