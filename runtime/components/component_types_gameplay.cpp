// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file component_types_gameplay.cpp
 * @brief Registers the gameplay framework's components: pawns, spawn points
 *        and game modes.
 *
 * - @c "pawn": the player that possesses it as the game starts, how fast it
 *   walks, jumps and turns (in degrees per second), whether it walks
 *   relative to the gameplay camera and its jump action; the input it is
 *   handed is not saved. @c "spawn_point": the player it is reserved for,
 *   its tag and whether it is enabled. @c "game_mode": the prefab players
 *   spawn as, as an asset reference (a @c .prefab.json), and how many
 *   players the mode starts with (runtime/gameplay/game_framework.hpp).
 */

#include <runtime/components/component_types_areas.hpp>

#include <runtime/components/game_mode_component.hpp>
#include <runtime/components/pawn_component.hpp>
#include <runtime/components/spawn_point_component.hpp>
#include <runtime/reflection.hpp>

void runtime::register_gameplay_component_types(type_registry& registry)
{
    registry.register_component<runtime::pawn_component>("pawn")
        .field("auto_possess", &runtime::pawn_component::auto_possess)
        .field("move_speed", &runtime::pawn_component::move_speed)
        .field("jump_speed", &runtime::pawn_component::jump_speed)
        .field("turn_rate", &runtime::pawn_component::turn_rate)
        .field("view_relative", &runtime::pawn_component::view_relative)
        .field("jump_action", &runtime::pawn_component::jump_action);

    registry.register_component<runtime::spawn_point_component>("spawn_point")
        .field("player", &runtime::spawn_point_component::player)
        .field("tag", &runtime::spawn_point_component::tag)
        .field("enabled", &runtime::spawn_point_component::enabled);

    registry.register_component<runtime::game_mode_component>("game_mode")
        .field("pawn_prefab", &runtime::game_mode_component::pawn_prefab)
        .asset("prefab")
        .field("players", &runtime::game_mode_component::players);
}
