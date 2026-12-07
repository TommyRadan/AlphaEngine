// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/gameplay/player_controller.hpp>

#include <runtime/gameplay/game_framework.hpp>

runtime::gameplay::player_controller::player_controller(game_framework& game, int index) : m_game(&game), m_index(index)
{
}

bool runtime::gameplay::player_controller::possess(node& pawn)
{
    return m_game->possess(*this, pawn);
}

void runtime::gameplay::player_controller::unpossess()
{
    m_game->unpossess(*this);
}

runtime::node* runtime::gameplay::player_controller::spawn(node* spawn_point, std::string_view prefab)
{
    return m_game->spawn(*this, spawn_point, prefab);
}
