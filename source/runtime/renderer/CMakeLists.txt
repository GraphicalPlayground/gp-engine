# Copyright (c) - Graphical Playground. All rights reserved.
# For more information, see https://graphical-playground/legal
# mailto:support AT graphical-playground DOT com

include(gp-build-tool)

gpStartModule(renderer)
  gpEnableTests()

  gpAddDependency(PUBLIC core)
  gpAddDependency(PUBLIC rhi/base)
  gpAddDependency(PUBLIC rdg)
  gpAddDependency(PUBLIC rendercore)
gpEndModule()
