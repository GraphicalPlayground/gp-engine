# Copyright (c) - Graphical Playground. All rights reserved.
# For more information, see https://graphical-playground/legal
# mailto:support AT graphical-playground DOT com

include(gp-build-tool)

gpStartModule(cooker/texture)
  gpEnableTests(WHITEBOX)

  gpAddDependency(PUBLIC cooker/base)
  gpAddDependency(PUBLIC rendercore)
  gpAddDependency(PRIVATE gp::thirdparty::stb)
  gpAddDependency(PRIVATE gp::thirdparty::compressonator)
  gpAddDependency(PRIVATE gp::thirdparty::astc_encoder)
gpEndModule()
