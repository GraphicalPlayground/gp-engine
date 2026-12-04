// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "component/ComponentMacros.hpp"
#include "containers/strings/Name.hpp"
#include "CoreMinimal.hpp"   // IWYU pragma: keep

namespace gp::engine
{

/// @brief Display name of an entity (editor outliner, logs).
struct NameComponent
{
    gp::Name name{};   //<! Interned name.
};

GP_ECS_COMPONENT(NameComponent);

}   // namespace gp::engine
