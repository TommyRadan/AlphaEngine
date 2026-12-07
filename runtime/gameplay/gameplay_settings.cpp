// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/gameplay/gameplay_settings.hpp>

#include <core/log.hpp>
#include <core/settings_registry.hpp>

namespace runtime::gameplay
{
    void register_settings(core::settings_registry& registry, gameplay_settings& out)
    {
        core::typed_section<gameplay_settings> section = core::add_typed_section(registry, "gameplay", out);
        section.add_text("game_mode", &gameplay_settings::game_mode)
            .with_env("ALPHAENGINE_GAME_MODE")
            .with_cli("--game-mode")
            .with_help("  --game-mode <mode>       game mode run while no scene names one: a behaviour's name or a "
                       "Lua script\n");
        section.add_text("pawn_prefab", &gameplay_settings::pawn_prefab)
            .with_env("ALPHAENGINE_PAWN_PREFAB")
            .with_cli("--pawn-prefab")
            .with_help("  --pawn-prefab <prefab>   prefab a player spawns as when the game mode names none\n");
        section.add_count("players", &gameplay_settings::players, 1u, max_players)
            .with_env("ALPHAENGINE_PLAYERS")
            .with_cli("--players")
            .with_help("  --players <n>            players the game starts with when its mode does not say "
                       "(default 1)\n");
        section.set_log_resolved(
            [](const gameplay_settings& s)
            {
                LOG_INF("Gameplay settings resolved: game_mode='%s' pawn_prefab='%s' players=%u",
                        s.game_mode.empty() ? "(the default rules)" : s.game_mode.c_str(),
                        s.pawn_prefab.empty() ? "(none)" : s.pawn_prefab.c_str(),
                        s.players);
            });
    }
} // namespace runtime::gameplay
