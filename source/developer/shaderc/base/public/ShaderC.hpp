// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "logging/LogMacros.hpp"

/// @brief DLL export/import visibility macro for the `shaderc/base` module.
#if GP_IS_MONOLITHIC
    #define GP_SHADERC_API
#else
    #if defined(GP_SHADERC_BASE_EXPORTS)
        #define GP_SHADERC_API GP_DLLEXPORT
    #else
        #define GP_SHADERC_API GP_DLLIMPORT
    #endif
#endif

namespace gp
{

/// @brief Log category for core shader compilation, caching, permutation, and format registry diagnostics.
GP_DECLARE_EXPORTED_LOG_CATEGORY_EXTERN(GP_SHADERC_API, LogShaderC);

}   // namespace gp
