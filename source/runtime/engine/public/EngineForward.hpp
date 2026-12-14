// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"

#if GP_IS_MONOLITHIC
    #define GP_ENGINE_API
#else
    #if defined(GP_ENGINE_EXPORTS)
        #define GP_ENGINE_API GP_DLLEXPORT
    #else
        #define GP_ENGINE_API GP_DLLIMPORT
    #endif
#endif

namespace gp::engine
{

class Engine;
class Scene;
class TransformSystem;
class RenderSyncSystem;
class CameraSystem;

}   // namespace gp::engine
