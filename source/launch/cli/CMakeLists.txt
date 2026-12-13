# Copyright (c) - Graphical Playground. All rights reserved.
# For more information, see https://graphical-playground/legal
# mailto:support AT graphical-playground DOT com

include(gp-build-tool)

gpStartExecutable(cli)
  gpAddDependency(PUBLIC core)
  gpAddDependency(PUBLIC launch)
  gpAddDependency(PUBLIC engine)
  gpAddDependency(PUBLIC application)
  gpAddDependency(PUBLIC hal/sdl3)
  gpAddDependency(PRIVATE rendercore)
  gpAddDependency(PRIVATE renderer)
  gpAddDependency(PRIVATE gp::thirdparty::stb)

  # shortcut: compiles the editor's shader library, cooker front end and viewport camera until cooked shaders and a
  #           shared tools module exist; then this block and the shaderc / cooker links go away.
  set(GP_EDITOR_PRIVATE_DIR "${CMAKE_CURRENT_LIST_DIR}/../editor/private")
  gpAddSourceFile(
    "${GP_EDITOR_PRIVATE_DIR}/scene/EditorShaderLibrary.cpp"
    "${GP_EDITOR_PRIVATE_DIR}/scene/CookedScene.cpp"
    "${GP_EDITOR_PRIVATE_DIR}/scene/SandboxScene.cpp"
  )
  gpAddCompileOption(PRIVATE "-I${GP_EDITOR_PRIVATE_DIR}")
  gpAddDependency(PRIVATE shaderc/base)
  # Cooks on demand like the editor, so a scene loads even when the editor never opened it.
  gpAddDependency(PRIVATE cooker/gltf)
  gpAddDependency(PRIVATE cooker/mesh)
gpEndExecutable()
