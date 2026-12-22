# Copyright (c) - Graphical Playground. All rights reserved.
# For more information, see https://graphical-playground/legal
# mailto:support AT graphical-playground DOT com

include(gp-build-tool)

gpStartModule(cooker/gltf)
  gpEnableTests(WHITEBOX)
  gpAddDependency(PUBLIC cooker/base)
  gpAddDependency(PRIVATE cooker/mesh)
  gpAddDependency(PRIVATE cooker/texture)
  gpAddDependency(PRIVATE materialc)
  gpAddDependency(PRIVATE gp::thirdparty::fastgltf)
gpEndModule()
