// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/gameplay/game_mode.hpp>

#include <cstdint>
#include <limits>

#include <core/string_id.hpp>
#include <runtime/components/pawn_component.hpp>
#include <runtime/components/spawn_point_component.hpp>
#include <runtime/gameplay/game_framework.hpp>
#include <runtime/gameplay/player_controller.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_serializer.hpp>

void runtime::gameplay::game_rules::on_game_start(game_framework& game)
{
    game.start_players();
}

void runtime::gameplay::game_rules::on_game_end(game_framework&) {}

runtime::node* runtime::gameplay::game_rules::choose_spawn_point(game_framework&,
                                                                 player_controller& player,
                                                                 std::span<node* const> candidates)
{
    node* best = nullptr;
    bool best_reserved = false;
    std::uint64_t best_used = std::numeric_limits<std::uint64_t>::max();
    for (node* candidate : candidates)
    {
        const spawn_point_component* point = candidate->get_component<spawn_point_component>();
        const bool reserved = point != nullptr && point->player == player.index();
        const std::uint64_t used = point != nullptr ? point->last_used : 0;
        if (best == nullptr || (reserved && !best_reserved) || (reserved == best_reserved && used < best_used))
        {
            best = candidate;
            best_reserved = reserved;
            best_used = used;
        }
    }
    return best;
}

runtime::node* runtime::gameplay::game_rules::make_pawn(game_framework&,
                                                        player_controller&,
                                                        node& spawn_point,
                                                        std::string_view prefab)
{
    scene* target = spawn_point.scene();
    if (target == nullptr)
    {
        return nullptr;
    }
    if (!prefab.empty())
    {
        return instantiate_prefab(prefab, target->root);
    }
    node& made = target->create_node(core::string_id{"pawn"});
    made.add_component(pawn_component{});
    return &made;
}

bool runtime::gameplay::game_rules::can_possess(game_framework&, player_controller&, node&)
{
    return true;
}

void runtime::gameplay::game_rules::on_possessed(game_framework&, player_controller&, node&) {}

void runtime::gameplay::game_rules::on_unpossessed(game_framework&, player_controller&, node&) {}

void runtime::gameplay::game_rules::on_player_spawned(game_framework&, player_controller&, node&) {}
