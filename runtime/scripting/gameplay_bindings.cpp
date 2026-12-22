// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file gameplay_bindings.cpp
 * @brief The gameplay framework from Lua: the @c gameplay table, the player
 *        handle, the pawn's component methods, the @c pawn and
 *        @c spawn_point node shortcuts (runtime/scripting/lua_behavior.hpp
 *        lists the API), and the rules of a game mode written in Lua
 *        (runtime/scripting/script_game_rules.hpp).
 *
 * A player handle holds the player's number and finds the player again on
 * every use, so it is an error to use once the player is gone (a mode that
 * starts with fewer players).
 */

#define LOG_CATEGORY "script"

#include <runtime/scripting/lua_state.hpp>
#include <runtime/scripting/script_game_rules.hpp>

#include <exception>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <core/log.hpp>
#include <core/math/easing.hpp>
#include <core/math/quat.hpp>
#include <core/math/vec2.hpp>
#include <core/math/vec3.hpp>
#include <runtime/components/behavior_component.hpp>
#include <runtime/components/pawn_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/gameplay/game_framework.hpp>
#include <runtime/node.hpp>
#include <runtime/reflection.hpp>
#include <runtime/scripting/lua_behavior.hpp>
#include <runtime/scripting/script_host.hpp>

namespace
{
    namespace math = core::math;
    namespace gameplay = runtime::gameplay;
    using runtime::scripting::blackboard_ref;
    using runtime::scripting::component_ref;
    using runtime::scripting::function_member;
    using runtime::scripting::make_node_ref;
    using runtime::scripting::node_ref;
    using runtime::scripting::raise;

    // The registry key of the table of per-type component methods (runtime/scripting/component_bindings.cpp).
    constexpr const char* k_methods_key = "alphaengine.component_methods";

    // sol2 keys a usertype's metatables by its type's demangled name, which an anonymous namespace leaves the same in
    // every translation unit, so each handle type here has a name no other binding file uses (world_bindings.cpp has
    // a player_ref of its own, the input's).

    /** @brief A player as a script holds it: its number, the player found again on every use. */
    struct gameplay_player_ref
    {
        int index{0};
    };

    /** @brief The game's state as a script holds it; there is one, the running game's. */
    struct gameplay_state_ref
    {
    };

    gameplay::game_framework& framework_of(const runtime::script_host::state& host)
    {
        if (host.services == nullptr || host.services->gameplay == nullptr)
        {
            raise("the gameplay framework is not running");
        }
        return *host.services->gameplay;
    }

    gameplay::player_controller& resolve(gameplay::game_framework& game, const gameplay_player_ref& self)
    {
        gameplay::player_controller* player = game.player(self.index);
        if (player == nullptr)
        {
            raise("player " + std::to_string(self.index) + " is gone");
        }
        return *player;
    }

    sol::optional<node_ref> optional_node(runtime::node* target)
    {
        if (target == nullptr)
        {
            return sol::nullopt;
        }
        return make_node_ref(*target);
    }

    sol::optional<gameplay_player_ref> optional_player(const gameplay::player_controller* player)
    {
        if (player == nullptr)
        {
            return sol::nullopt;
        }
        return gameplay_player_ref{player->index()};
    }

    // A node given as an optional argument: nil (or nothing) for none, a node handle, else an error.
    runtime::node* optional_node_argument(const sol::object& value, const char* what)
    {
        if (!value.valid() || value.get_type() == sol::type::lua_nil || value.get_type() == sol::type::none)
        {
            return nullptr;
        }
        if (!value.is<node_ref>())
        {
            raise(std::string{what} + " is a node or nil, not a " +
                  std::string{sol::type_name(value.lua_state(), value.get_type())});
        }
        return &value.as<node_ref>().resolve();
    }

    // A string given as an optional argument: nil (or nothing) for none, a string, else an error.
    std::string optional_string_argument(const sol::object& value, const char* what)
    {
        if (!value.valid() || value.get_type() == sol::type::lua_nil || value.get_type() == sol::type::none)
        {
            return {};
        }
        if (value.get_type() != sol::type::string)
        {
            raise(std::string{what} + " is a string or nil, not a " +
                  std::string{sol::type_name(value.lua_state(), value.get_type())});
        }
        return value.as<std::string>();
    }

    runtime::pawn_component& resolve_pawn(const component_ref& self)
    {
        runtime::node& owner = self.owner.resolve();
        auto* pawn = owner.get_component<runtime::pawn_component>();
        if (pawn == nullptr)
        {
            raise("the node's pawn component is gone");
        }
        return *pawn;
    }

    // @p value as a vec2: a vec2, or two numbers.
    math::vec2 vec2_argument(const sol::object& value, const sol::object& second, const char* what)
    {
        if (value.is<math::vec2>())
        {
            return value.as<math::vec2>();
        }
        if (value.get_type() == sol::type::number && second.get_type() == sol::type::number)
        {
            return math::vec2{value.as<float>(), second.as<float>()};
        }
        raise(std::string{what} + " takes a vec2, or two numbers");
    }

    sol::table input_table(sol::state_view lua, const gameplay::input_map& map)
    {
        sol::table table = lua.create_table();
        table["move_x"] = map.move_x;
        table["move_y"] = map.move_y;
        table["look_x"] = map.look_x;
        table["look_y"] = map.look_y;
        table["actions"] = sol::as_table(map.actions);
        return table;
    }

    // @p map with the names @p table gives replacing its own.
    gameplay::input_map with_input(gameplay::input_map map, const sol::table& table)
    {
        const auto text = [&table](const char* key, std::string& out)
        {
            const sol::object value = table.raw_get<sol::object>(key);
            if (value.get_type() == sol::type::lua_nil)
            {
                return;
            }
            if (value.get_type() != sol::type::string)
            {
                raise(std::string{"a player's input names its '"} + key + "' by a string");
            }
            out = value.as<std::string>();
        };
        for (const auto& [key, value] : table)
        {
            const std::string name = key.get_type() == sol::type::string ? key.as<std::string>() : std::string{};
            if (name != "move_x" && name != "move_y" && name != "look_x" && name != "look_y" && name != "actions")
            {
                raise("a player's input has no '" + name + "'; it names move_x, move_y, look_x, look_y and actions");
            }
        }
        text("move_x", map.move_x);
        text("move_y", map.move_y);
        text("look_x", map.look_x);
        text("look_y", map.look_y);
        const sol::object actions = table.raw_get<sol::object>("actions");
        if (actions.get_type() == sol::type::table)
        {
            map.actions.clear();
            for (const auto& [index, action] : actions.as<sol::table>())
            {
                if (action.get_type() != sol::type::string)
                {
                    raise("a player's input names its actions by strings");
                }
                map.actions.push_back(action.as<std::string>());
            }
        }
        else if (actions.get_type() != sol::type::lua_nil)
        {
            raise("a player's input names its actions in a list of strings");
        }
        return map;
    }

    sol::object view_table(sol::state_view lua, const std::optional<gameplay::camera_view>& view)
    {
        if (!view.has_value())
        {
            return sol::make_object(lua, sol::lua_nil);
        }
        sol::table table = lua.create_table();
        table["position"] = view->position;
        table["rotation"] = view->rotation;
        table["field_of_view"] = view->field_of_view;
        table["near_clip"] = view->near_clip;
        table["far_clip"] = view->far_clip;
        table["infinite_far"] = view->infinite_far;
        return table;
    }

    void bind_player_type(runtime::script_host::state& host, sol::table& types)
    {
        runtime::script_host::state* owner = &host;
        sol::usertype<gameplay_player_ref> type =
            types.new_usertype<gameplay_player_ref>("player", sol::no_constructor);
        lua_State* lua = type.lua_state();
        type["index"] = sol::readonly_property([](const gameplay_player_ref& self) { return self.index; });
        type["pawn"] = function_member(lua,
                                       [owner](const gameplay_player_ref& self)
                                       { return optional_node(resolve(framework_of(*owner), self).pawn()); });
        type["possess"] = function_member(lua,
                                          [owner](const gameplay_player_ref& self, const node_ref& pawn)
                                          {
                                              gameplay::game_framework& game = framework_of(*owner);
                                              return game.possess(resolve(game, self), pawn.resolve());
                                          });
        type["unpossess"] = function_member(lua,
                                            [owner](const gameplay_player_ref& self)
                                            {
                                                gameplay::game_framework& game = framework_of(*owner);
                                                game.unpossess(resolve(game, self));
                                            });
        type["spawn"] = function_member(
            lua,
            [owner](const gameplay_player_ref& self, const sol::object& point, const sol::object& prefab)
            {
                gameplay::game_framework& game = framework_of(*owner);
                return optional_node(game.spawn(resolve(game, self),
                                                optional_node_argument(point, "a spawn's point"),
                                                optional_string_argument(prefab, "a spawn's prefab")));
            });
        type["input"] = function_member(lua,
                                        [owner](const gameplay_player_ref& self, sol::this_state state)
                                        {
                                            gameplay::game_framework& game = framework_of(*owner);
                                            return input_table(state, resolve(game, self).input());
                                        });
        type["set_input"] = function_member(lua,
                                            [owner](const gameplay_player_ref& self, const sol::table& names)
                                            {
                                                gameplay::game_framework& game = framework_of(*owner);
                                                gameplay::player_controller& player = resolve(game, self);
                                                player.set_input(with_input(player.input(), names));
                                            });
        type[sol::meta_function::equal_to] = [](const gameplay_player_ref& a, const gameplay_player_ref& b)
        { return a.index == b.index; };
        type[sol::meta_function::to_string] = [](const gameplay_player_ref& self)
        { return "player " + std::to_string(self.index); };
    }

    void bind_state_type(runtime::script_host::state& host, sol::table& types)
    {
        runtime::script_host::state* owner = &host;
        sol::usertype<gameplay_state_ref> type =
            types.new_usertype<gameplay_state_ref>("game_state", sol::no_constructor);
        type["phase"] = sol::property([owner](const gameplay_state_ref&) { return framework_of(*owner).state().phase; },
                                      [owner](gameplay_state_ref&, const std::string& phase)
                                      { framework_of(*owner).state().phase = phase; });
        type["elapsed"] =
            sol::readonly_property([owner](const gameplay_state_ref&) { return framework_of(*owner).state().elapsed; });
        type["values"] =
            sol::readonly_property([owner](const gameplay_state_ref&)
                                   { return blackboard_ref{framework_of(*owner).state().values.weak_self()}; });
    }

    void bind_pawn_methods(sol::state& lua, runtime::script_host::state& host)
    {
        runtime::script_host::state* owner = &host;
        sol::table pawn = lua.create_table();
        pawn["move"] = [](const component_ref& self) { return resolve_pawn(self).move(); };
        pawn["set_move"] = [](const component_ref& self, const sol::object& value, const sol::object& second)
        { resolve_pawn(self).set_move(vec2_argument(value, second, "set_move")); };
        pawn["look"] = [](const component_ref& self) { return resolve_pawn(self).look(); };
        pawn["set_look"] = [](const component_ref& self, const sol::object& value, const sol::object& second)
        { resolve_pawn(self).set_look(vec2_argument(value, second, "set_look")); };
        pawn["action_down"] = [](const component_ref& self, const std::string& name)
        { return resolve_pawn(self).action_down(name); };
        pawn["action_pressed"] = [](const component_ref& self, const std::string& name)
        { return resolve_pawn(self).action_pressed(name); };
        pawn["action_released"] = [](const component_ref& self, const std::string& name)
        { return resolve_pawn(self).action_released(name); };
        pawn["set_action"] = [](const component_ref& self,
                                const std::string& name,
                                bool down,
                                sol::optional<bool> pressed,
                                sol::optional<bool> released)
        { resolve_pawn(self).set_action(name, down, pressed.value_or(false), released.value_or(false)); };
        pawn["player"] = [owner](const component_ref& self)
        { return optional_player(framework_of(*owner).controller_of(self.owner.resolve())); };
        sol::table methods = lua.registry()[k_methods_key];
        methods["pawn"] = pawn;
    }

    void bind_node_shortcuts(sol::table& types)
    {
        sol::usertype<node_ref> node_type = types["node"];
        lua_State* lua = node_type.lua_state();
        const auto shortcut = [](const char* type_name)
        {
            return [type_name](const node_ref& self) -> sol::optional<component_ref>
            {
                const runtime::type_info* type = runtime::default_type_registry().find(type_name);
                runtime::node& target = self.resolve();
                if (type == nullptr || type->find(target) == nullptr)
                {
                    return sol::nullopt;
                }
                return component_ref{self, type};
            };
        };
        node_type["pawn"] = function_member(lua, shortcut("pawn"));
        node_type["spawn_point"] = function_member(lua, shortcut("spawn_point"));
    }

    // A game mode written in Lua (runtime/scripting/script_game_rules.hpp).
    class script_rules final : public gameplay::game_rules
    {
    public:
        script_rules(const runtime::engine_services& services, runtime::node& mode)
            : m_services(&services), m_mode(mode.handle())
        {
        }

        void on_game_start(gameplay::game_framework& game) override
        {
            if (std::optional<hook> found = find("on_game_start"))
            {
                call(*found, {});
                return;
            }
            game_rules::on_game_start(game);
        }

        void on_game_end(gameplay::game_framework& game) override
        {
            if (std::optional<hook> found = find("on_game_end"))
            {
                call(*found, {});
                return;
            }
            game_rules::on_game_end(game);
        }

        runtime::node* choose_spawn_point(gameplay::game_framework& game,
                                          gameplay::player_controller& player,
                                          std::span<runtime::node* const> candidates) override
        {
            if (std::optional<hook> found = find("choose_spawn_point"))
            {
                sol::state_view lua{found->host->lua};
                sol::table list = lua.create_table();
                for (runtime::node* candidate : candidates)
                {
                    list.add(make_node_ref(*candidate));
                }
                if (std::optional<runtime::node*> chosen =
                        node_result(call(*found, {sol::make_object(lua, gameplay_player_ref{player.index()}), list})))
                {
                    return *chosen;
                }
            }
            return game_rules::choose_spawn_point(game, player, candidates);
        }

        runtime::node* make_pawn(gameplay::game_framework& game,
                                 gameplay::player_controller& player,
                                 runtime::node& spawn_point,
                                 std::string_view prefab) override
        {
            if (std::optional<hook> found = find("make_pawn"))
            {
                sol::state_view lua{found->host->lua};
                const sol::object prefab_value =
                    prefab.empty() ? sol::make_object(lua, sol::lua_nil) : sol::make_object(lua, std::string{prefab});
                if (std::optional<runtime::node*> made =
                        node_result(call(*found,
                                         {sol::make_object(lua, gameplay_player_ref{player.index()}),
                                          sol::make_object(lua, make_node_ref(spawn_point)),
                                          prefab_value})))
                {
                    return *made;
                }
            }
            return game_rules::make_pawn(game, player, spawn_point, prefab);
        }

        bool
        can_possess(gameplay::game_framework& game, gameplay::player_controller& player, runtime::node& pawn) override
        {
            if (std::optional<hook> found = find("can_possess"))
            {
                const std::optional<sol::object> answer = call(*found, player_and_pawn(*found, player, pawn));
                if (answer.has_value() && answer->get_type() == sol::type::boolean)
                {
                    return answer->as<bool>();
                }
            }
            return game_rules::can_possess(game, player, pawn);
        }

        void
        on_possessed(gameplay::game_framework& game, gameplay::player_controller& player, runtime::node& pawn) override
        {
            if (std::optional<hook> found = find("on_possessed"))
            {
                call(*found, player_and_pawn(*found, player, pawn));
                return;
            }
            game_rules::on_possessed(game, player, pawn);
        }

        void on_unpossessed(gameplay::game_framework& game,
                            gameplay::player_controller& player,
                            runtime::node& pawn) override
        {
            if (std::optional<hook> found = find("on_unpossessed"))
            {
                call(*found, player_and_pawn(*found, player, pawn));
                return;
            }
            game_rules::on_unpossessed(game, player, pawn);
        }

        void on_player_spawned(gameplay::game_framework& game,
                               gameplay::player_controller& player,
                               runtime::node& pawn) override
        {
            if (std::optional<hook> found = find("on_player_spawned"))
            {
                call(*found, player_and_pawn(*found, player, pawn));
                return;
            }
            game_rules::on_player_spawned(game, player, pawn);
        }

    private:
        // A hook a script defines: the host, the behaviour, its self and the hook's function.
        struct hook
        {
            runtime::script_host::state* host;
            runtime::lua_behavior* logic;
            sol::table self;
            sol::object function;
            const char* name;
        };

        // The hook @p name of the mode node's first scripted behaviour, when it runs a loaded script that defines it.
        std::optional<hook> find(const char* name) const
        {
            runtime::node* mode = m_mode.get();
            if (mode == nullptr || m_services->scripts == nullptr)
            {
                return std::nullopt;
            }
            runtime::script_host::state* host = m_services->scripts->get_state();
            const auto* holder = mode->get_component<runtime::behavior_component>();
            if (host == nullptr || holder == nullptr)
            {
                return std::nullopt;
            }
            runtime::lua_behavior* logic = nullptr;
            for (std::size_t index = 0; index < holder->size() && logic == nullptr; ++index)
            {
                logic = dynamic_cast<runtime::lua_behavior*>(holder->at(index));
            }
            if (logic == nullptr || !logic->is_loaded() || logic->has_failed())
            {
                return std::nullopt;
            }
            const sol::object self = runtime::script_host::state::self_of(*logic);
            if (self.get_type() != sol::type::table)
            {
                return std::nullopt;
            }
            sol::table table = self.as<sol::table>();
            const sol::object function = table[name];
            if (function.get_type() != sol::type::function)
            {
                return std::nullopt;
            }
            // self.node, as the behaviour's own hooks see it, even before its first hook has run.
            if (table.raw_get<sol::object>("node").get_type() == sol::type::lua_nil)
            {
                table.raw_set("node", make_node_ref(*mode));
            }
            return hook{host, logic, table, function, name};
        }

        // Calls @p found with its self and @p args; its first result, or none when it failed (which stops it).
        static std::optional<sol::object> call(const hook& found, std::vector<sol::object> args)
        {
            args.insert(args.begin(), found.self);
            runtime::script_host::state& host = *found.host;
            runtime::lua_behavior* previous = host.running;
            host.running = found.logic;
            std::string error;
            sol::object result;
            bool succeeded = false;
            try
            {
                succeeded = host.call_function(found.function, args, error, &result);
            }
            catch (const std::exception& exception)
            {
                error = exception.what();
            }
            host.running = previous;
            if (!succeeded)
            {
                runtime::script_host::state::fail(*found.logic, found.name, error);
                return std::nullopt;
            }
            return result;
        }

        static std::vector<sol::object>
        player_and_pawn(const hook& found, const gameplay::player_controller& player, runtime::node& pawn)
        {
            sol::state_view lua{found.host->lua};
            return {sol::make_object(lua, gameplay_player_ref{player.index()}),
                    sol::make_object(lua, make_node_ref(pawn))};
        }

        // A hook's node result: the node (null once destroyed), or none for nil, a failed call or another value.
        static std::optional<runtime::node*> node_result(const std::optional<sol::object>& result)
        {
            if (!result.has_value() || !result->valid() || result->get_type() == sol::type::lua_nil)
            {
                return std::nullopt;
            }
            if (!result->is<node_ref>())
            {
                LOG_WRN("gameplay: a game mode script's hook returned a %s, not a node; the default rules stand in",
                        sol::type_name(result->lua_state(), result->get_type()).c_str());
                return std::nullopt;
            }
            return result->as<node_ref>().get();
        }

        const runtime::engine_services* m_services;
        runtime::node_handle m_mode;
    };
} // namespace

std::unique_ptr<runtime::gameplay::game_rules> runtime::scripting::make_script_rules(const engine_services& services,
                                                                                     node& mode_node)
{
    return std::make_unique<script_rules>(services, mode_node);
}

void runtime::scripting::bind_gameplay(script_host::state& host)
{
    script_host::state* owner = &host;
    sol::table types = host.lua.registry()["alphaengine.script_types"];
    bind_player_type(host, types);
    bind_state_type(host, types);
    bind_pawn_methods(host.lua, host);
    bind_node_shortcuts(types);

    sol::table table = host.lua.create_named_table("gameplay");
    table["started"] = [owner]() { return framework_of(*owner).started(); };
    table["mode"] = [owner]() { return optional_node(framework_of(*owner).mode_node()); };
    table["state"] = [owner]()
    {
        static_cast<void>(framework_of(*owner));
        return gameplay_state_ref{};
    };
    table["player_count"] = [owner]() { return static_cast<int>(framework_of(*owner).player_count()); };
    table["player"] = [owner](int index) { return optional_player(framework_of(*owner).player(index)); };
    table["players"] = [owner]()
    {
        gameplay::game_framework& game = framework_of(*owner);
        std::vector<gameplay_player_ref> players;
        for (std::size_t index = 0; index < game.player_count(); ++index)
        {
            players.push_back(gameplay_player_ref{static_cast<int>(index)});
        }
        return sol::as_table(std::move(players));
    };
    table["add_player"] = [owner]() { return optional_player(framework_of(*owner).add_player()); };
    table["controller_of"] = [owner](const node_ref& pawn)
    { return optional_player(framework_of(*owner).controller_of(pawn.resolve())); };
    table["start_players"] = [owner]() { framework_of(*owner).start_players(); };
    table["spawn_points"] = [owner](const sol::optional<std::string>& tag)
    {
        std::vector<node_ref> points;
        for (runtime::node* point : framework_of(*owner).spawn_points(tag.value_or(std::string{})))
        {
            points.push_back(make_node_ref(*point));
        }
        return sol::as_table(std::move(points));
    };
    table["spawn"] = [owner](const gameplay_player_ref& player, const sol::object& point, const sol::object& prefab)
    {
        gameplay::game_framework& game = framework_of(*owner);
        return optional_node(game.spawn(resolve(game, player),
                                        optional_node_argument(point, "a spawn's point"),
                                        optional_string_argument(prefab, "a spawn's prefab")));
    };

    table["view_target"] = [owner]() { return optional_node(framework_of(*owner).cameras().view_target()); };
    table["set_view_target"] =
        [owner](const sol::object& target, sol::optional<double> seconds, const sol::optional<std::string>& curve)
    {
        gameplay::blend_settings blend;
        blend.seconds = static_cast<float>(seconds.value_or(0.0));
        if (curve.has_value())
        {
            const std::optional<math::easing> named = math::easing_from_name(*curve);
            if (!named.has_value())
            {
                raise("gameplay.set_view_target: no easing curve is named '" + *curve + "'");
            }
            blend.curve = *named;
        }
        framework_of(*owner).cameras().set_view_target(optional_node_argument(target, "a view target"), blend);
    };
    table["blending"] = [owner]() { return framework_of(*owner).cameras().blending(); };
    table["blend_progress"] = [owner]() { return framework_of(*owner).cameras().blend_progress(); };
    table["blend_alpha"] = [owner]() { return framework_of(*owner).cameras().blend_alpha(); };
    table["view"] = [owner](sol::this_state state) { return view_table(state, framework_of(*owner).cameras().view()); };
    table["camera"] = [owner]() { return optional_node(framework_of(*owner).cameras().output_camera()); };
}
