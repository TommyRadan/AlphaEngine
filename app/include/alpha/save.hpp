// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file save.hpp
 * @brief Save games: the state of the loaded levels as a difference against the level files, the nodes and component
 * types that take part, custom data sections, and slots in the user's preference directory written and read on the
 * engine's I/O thread.
 *
 * @par Stability
 * Experimental: may change or go away in any release, without deprecation (app/CLAUDE.md).
 *
 * Part of the public API game code includes (alpha/alpha.hpp lists it all).
 */

#pragma once

#include <runtime/components/save_component.hpp>
#include <runtime/save_game.hpp>

namespace alpha
{
    using runtime::mark_save_baseline;
    using runtime::save_component;
    using runtime::save_document;
    using runtime::save_finished;
    using runtime::save_games;
    using runtime::save_key_of;
    using runtime::save_operation;
} // namespace alpha
