// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file gameplay.hpp
 * @brief The gameplay framework: game modes and their rules, the game's
 *        state, player controllers and the pawns they possess, spawn
 *        points and the camera manager.
 *
 * The engine runs one framework (@c alpha::gameplay::game_framework,
 * reached as @c engine_services::gameplay; Lua's @c gameplay table). A
 * game's rules are an @c alpha::gameplay::game_mode, a behaviour on a node
 * that carries an @c alpha::game_mode_component, registered as any
 * behaviour is; or a Lua script with hooks of the same names; or the
 * project's @c gameplay.game_mode setting names one. Its players
 * (@c alpha::gameplay::player_controller) possess pawns, nodes with an
 * @c alpha::pawn_component, and hand them their input each fixed step; they
 * spawn at nodes with an @c alpha::spawn_point_component. The camera
 * manager (@c alpha::gameplay::camera_manager) shows the game through a
 * camera node and blends from one to another over time along an easing
 * curve (@c alpha::math::easing). runtime/gameplay/game_framework.hpp has
 * when each part runs.
 *
 * @par Stability
 * Unstable: may change in a minor release (app/CLAUDE.md).
 *
 * Part of the public API game code includes (alpha/alpha.hpp lists it all).
 */

#pragma once

#include <runtime/components/game_mode_component.hpp>
#include <runtime/components/pawn_component.hpp>
#include <runtime/components/spawn_point_component.hpp>
#include <runtime/gameplay/camera_manager.hpp>
#include <runtime/gameplay/game_framework.hpp>
#include <runtime/gameplay/game_mode.hpp>
#include <runtime/gameplay/gameplay_settings.hpp>
#include <runtime/gameplay/player_controller.hpp>

namespace alpha
{
    using runtime::game_mode_component;
    using runtime::pawn_component;
    using runtime::spawn_point_component;

    /// The gameplay framework: game modes, the game's state, players, spawning and the camera manager.
    namespace gameplay = runtime::gameplay;
} // namespace alpha
