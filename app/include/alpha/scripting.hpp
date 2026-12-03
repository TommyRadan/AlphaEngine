// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file scripting.hpp
 * @brief Lua: the scripted behaviour, @c runtime::lua_behavior.
 *
 * @par Stability
 * Unstable: may change in a minor release (app/CLAUDE.md).
 *
 * Part of the public API game code includes (alpha/alpha.hpp lists it all).
 */

#pragma once

#include <alpha/config.hpp>

#if !ALPHA_WITH_SCRIPTING
#error "<alpha/scripting.hpp>: this build of the engine has no scripting (ALPHAENGINE_WITH_SCRIPTING is off)"
#endif

#include <runtime/scripting/lua_behavior.hpp>

namespace alpha
{
    using runtime::lua_behavior;
} // namespace alpha
