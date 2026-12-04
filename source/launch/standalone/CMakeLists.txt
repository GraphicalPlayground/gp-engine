include(gp-build-tool)

gpStartExecutable(standalone)
  gpAddDependency(PUBLIC core)
  gpAddDependency(PUBLIC launch)
  gpAddDependency(PUBLIC engine)
  gpAddDependency(PUBLIC application)
  gpAddDependency(PUBLIC hal/sdl3)

  # shortcut: compiles the editor's shader library and glTF loader until cooked shaders and scenes exist (CK-506 /
  #           ENG-507 load cooked data only, then this block and the shaderc / fastgltf / stb links go away).
  set(GP_EDITOR_PRIVATE_DIR "${CMAKE_CURRENT_LIST_DIR}/../editor/private")
  gpAddSourceFile(
    "${GP_EDITOR_PRIVATE_DIR}/scene/EditorShaderLibrary.cpp"
    "${GP_EDITOR_PRIVATE_DIR}/scene/GltfSceneLoader.cpp"
  )
  gpAddCompileOption(PRIVATE "-I${GP_EDITOR_PRIVATE_DIR}")
  gpAddDependency(PRIVATE rendercore)
  gpAddDependency(PRIVATE renderer)
  gpAddDependency(PRIVATE shaderc/base)
  gpAddDependency(PRIVATE gp::thirdparty::fastgltf)
  gpAddDependency(PRIVATE gp::thirdparty::stb)
gpEndExecutable()
