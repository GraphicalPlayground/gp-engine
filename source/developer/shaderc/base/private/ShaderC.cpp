// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "ShaderC.hpp"
#include "logging/LogEnums.hpp"
#include "modules/ModuleMacros.hpp"

namespace gp
{

GP_DEFINE_LOG_CATEGORY(LogShaderC, gp::log::LogLevel::Info, gp::log::LogLevel::Trace);

}   // namespace gp

GP_IMPLEMENT_DEFAULT_MODULE("shaderc/base")
