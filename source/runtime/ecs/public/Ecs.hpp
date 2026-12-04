// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"

/// @brief DLL export/import visibility macro for the `ecs` module.
#if GP_IS_MONOLITHIC
    #define GP_ECS_API
#else
    #if defined(GP_ECS_EXPORTS)
        #define GP_ECS_API GP_DLLEXPORT
    #else
        #define GP_ECS_API GP_DLLIMPORT
    #endif
#endif
