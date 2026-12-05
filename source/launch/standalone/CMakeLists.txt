include(gp-build-tool)

gpStartExecutable(standalone)
  gpAddDependency(PUBLIC core)
  gpAddDependency(PUBLIC launch)
  gpAddDependency(PUBLIC engine)
  gpAddDependency(PUBLIC application)
  gpAddDependency(PUBLIC hal/sdl3)

  # shortcut: compiles the editor's shader library until cooked shaders exist; then this block and the shaderc
  #           link go away.
  set(GP_EDITOR_PRIVATE_DIR "${CMAKE_CURRENT_LIST_DIR}/../editor/private")
  gpAddSourceFile(
    "${GP_EDITOR_PRIVATE_DIR}/scene/EditorShaderLibrary.cpp"
  )
  gpAddCompileOption(PRIVATE "-I${GP_EDITOR_PRIVATE_DIR}")
  gpAddDependency(PRIVATE rendercore)
  gpAddDependency(PRIVATE renderer)
  gpAddDependency(PRIVATE shaderc/base)
gpEndExecutable()
