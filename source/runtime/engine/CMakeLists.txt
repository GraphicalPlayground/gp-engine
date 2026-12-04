# Copyright (c) - Graphical Playground. All rights reserved.
# For more information, see https://graphical-playground/legal
# mailto:support AT graphical-playground DOT com

include(gp-build-tool)

gpStartModule(engine)
  gpEnableTests()

  gpAddDependency(PUBLIC core)
  gpAddDependency(PUBLIC ecs)
  gpAddDependency(PUBLIC asset)
  gpAddDependency(PUBLIC rendercore)
  gpAddDependency(PUBLIC renderer)
  gpAddDependency(PUBLIC rdg)
gpEndModule()
