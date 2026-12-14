# Copyright (c) - Graphical Playground. All rights reserved.
# For more information, see https://graphical-playground/legal
# mailto:support AT graphical-playground DOT com

include(gp-build-tool)

gpStartModule(cooker/mesh)
  gpEnableTests()

  gpAddDependency(PUBLIC cooker/base)
  gpAddDependency(PUBLIC rendercore)
  gpAddDependency(PRIVATE gp::thirdparty::meshoptimizer)
  gpAddDependency(PRIVATE gp::thirdparty::mikktspace)
gpEndModule()
