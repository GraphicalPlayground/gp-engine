// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"

/// @brief DLL export/import visibility macro for the `materialc` module.
#if GP_IS_MONOLITHIC
    #define GP_MATERIALC_API
#else
    #if defined(GP_MATERIALC_EXPORTS)
        #define GP_MATERIALC_API GP_DLLEXPORT
    #else
        #define GP_MATERIALC_API GP_DLLIMPORT
    #endif
#endif
