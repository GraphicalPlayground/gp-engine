// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"

/// @brief DLL export/import visibility macro for the `asset` module.
#if GP_IS_MONOLITHIC
    #define GP_ASSET_API
#else
    #if defined(GP_ASSET_EXPORTS)
        #define GP_ASSET_API GP_DLLEXPORT
    #else
        #define GP_ASSET_API GP_DLLIMPORT
    #endif
#endif
