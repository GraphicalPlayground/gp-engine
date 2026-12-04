// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"

/// @brief DLL export/import visibility macro for the `rendercore` module.
#if GP_IS_MONOLITHIC
    #define GP_RENDERCORE_API
#else
    #if defined(GP_RENDERCORE_EXPORTS)
        #define GP_RENDERCORE_API GP_DLLEXPORT
    #else
        #define GP_RENDERCORE_API GP_DLLIMPORT
    #endif
#endif
