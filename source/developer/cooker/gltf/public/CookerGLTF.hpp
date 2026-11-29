// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"

/// @brief DLL export/import visibility macro for the `cooker/gltf` module.
#if GP_IS_MONOLITHIC
    #define GP_COOKER_GLTF_API
#else
    #if defined(GP_COOKER_GLTF_EXPORTS)
        #define GP_COOKER_GLTF_API GP_DLLEXPORT
    #else
        #define GP_COOKER_GLTF_API GP_DLLIMPORT
    #endif
#endif
