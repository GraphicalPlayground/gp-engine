// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "logging/LogMacros.hpp"

/// @brief DLL export/import visibility macro for the `shaderc/dxc` module.
#if GP_IS_MONOLITHIC
    #define GP_SHADERC_DXC_API
#else
    #if defined(GP_SHADERC_DXC_EXPORTS)
        #define GP_SHADERC_DXC_API GP_DLLEXPORT
    #else
        #define GP_SHADERC_DXC_API GP_DLLIMPORT
    #endif
#endif

namespace gp
{

/// @brief Log category for DXC HLSL frontend compilation and include-handler diagnostics.
GP_DECLARE_EXPORTED_LOG_CATEGORY_EXTERN(GP_SHADERC_DXC_API, LogShaderCDXC);

}   // namespace gp
