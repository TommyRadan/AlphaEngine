// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "gameplay"

#include <runtime/gameplay/game_framework.hpp>

#include <algorithm>
#include <utility>

#include <core/input.hpp>
#include <core/log.hpp>
#include <core/math/mat4.hpp>
#include <core/math/quat.hpp>
#include <core/math/vec3.hpp>
#include <core/string_id.hpp>
#include <runtime/behavior.hpp>
#include <runtime/components/behavior_component.hpp>
#include <runtime/components/game_mode_component.hpp>
#include <runtime/components/pawn_component.hpp>
#include <runtime/components/spawn_point_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/reflection.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>

namespace
{
    namespace math = core::math;
    using runtime::node;

    // The name of the node the project's game mode runs on, in the persistent scene.
    constexpr const char* k_project_mode_name = "game_mode";

    // An axis of a matrix shorter than this is taken as degenerate.
    constexpr float k_degenerate_axis = 1e-6f;

    std::string label(const node& target)
    {
        return target.name().empty() ? std::string{"<unnamed>"} : std::string{target.name().view()};
    }

    math::vec3 column(const math::mat4& matrix, int index)
    {
        return math::vec3{matrix.m[index * 4], matrix.m[(index * 4) + 1], matrix.m[(index * 4) + 2]};
    }

    // The rotation of @p matrix's normalised axes; identity for a degenerate one.
    math::quat rotation_of(const math::mat4& matrix)
    {
        const math::vec3 x_axis = column(matrix, 0);
        const math::vec3 y_axis = column(matrix, 1);
        const math::vec3 z_axis = column(matrix, 2);
        const float x_length = math::length(x_axis);
        const float y_length = math::length(y_axis);
        const float z_length = math::length(z_axis);
        if (x_length <= k_degenerate_axis || y_length <= k_degenerate_axis || z_length <= k_degenerate_axis)
        {
            return math::quat{};
        }
        return math::quat_from_basis(x_axis / x_length, y_axis / y_length, z_axis / z_length);
    }

    // The node's first behaviour that is a game's rules, or nullptr.
    runtime::gameplay::game_rules* native_rules(node& mode)
    {
        const auto* holder = mode.get_component<runtime::behavior_component>();
        if (holder == nullptr)
        {
            return nullptr;
        }
        for (std::size_t index = 0; index < holder->size(); ++index)
        {
            if (auto* rules = dynamic_cast<runtime::gameplay::game_rules*>(holder->at(index)))
            {
                return rules;
            }
        }
        return nullptr;
    }

    // Calls @p visit(node&, C&) on every C on an active node of every loaded scene but the tools', in the
    // scenes' walk order.
    template<typename C, typename Visit>
    void each_in_game(runtime::scene_manager& scenes, Visit&& visit)
    {
        for (std::size_t index = 0; index < scenes.scene_count(); ++index)
        {
            runtime::scene& target = scenes.scene_at(index);
            if (scenes.is_tool_scene(target))
            {
                continue;
            }
            target.each_visited<C>(visit);
        }
    }
} // namespace

runtime::gameplay::game_framework::game_framework() = default;

runtime::gameplay::game_framework::~game_framework() = default;

void runtime::gameplay::game_framework::init(const engine_services& services, const gameplay_settings& settings)
{
    m_services = &services;
    m_settings = settings;
    m_started = false;
    m_project_mode_tried = false;
}

void runtime::gameplay::game_framework::quit()
{
    if (m_started)
    {
        rules().on_game_end(*this);
        m_started = false;
    }
    for (const std::unique_ptr<player_controller>& player : m_players)
    {
        release(*player, false);
    }
    m_players.clear();
    m_cameras.reset();
    m_mode_node.reset();
    m_script_rules.reset();
    m_services = nullptr;
}

void runtime::gameplay::game_framework::set_script_rules(script_rules_factory factory)
{
    m_script_factory = std::move(factory);
}

runtime::gameplay::game_rules& runtime::gameplay::game_framework::rules()
{
    if (node* mode = m_mode_node.get())
    {
        if (game_rules* native = native_rules(*mode))
        {
            return *native;
        }
        if (m_script_rules != nullptr)
        {
            return *m_script_rules;
        }
    }
    return m_default_rules;
}

std::string runtime::gameplay::game_framework::pawn_prefab() const
{
    if (node* mode = m_mode_node.get())
    {
        if (const auto* component = mode->get_component<game_mode_component>();
            component != nullptr && !component->pawn_prefab.empty())
        {
            return component->pawn_prefab;
        }
    }
    return m_settings.pawn_prefab;
}

runtime::gameplay::player_controller* runtime::gameplay::game_framework::player(int index) noexcept
{
    if (index < 0 || static_cast<std::size_t>(index) >= m_players.size())
    {
        return nullptr;
    }
    return m_players[static_cast<std::size_t>(index)].get();
}

runtime::gameplay::player_controller* runtime::gameplay::game_framework::add_player()
{
    if (m_players.size() >= max_players)
    {
        LOG_WRN("gameplay: a game has at most %u players; no player is added", max_players);
        return nullptr;
    }
    m_players.push_back(std::make_unique<player_controller>(*this, static_cast<int>(m_players.size())));
    return m_players.back().get();
}

runtime::gameplay::player_controller* runtime::gameplay::game_framework::controller_of(const node& pawn) noexcept
{
    for (const std::unique_ptr<player_controller>& player : m_players)
    {
        if (player->pawn() == &pawn)
        {
            return player.get();
        }
    }
    return nullptr;
}

bool runtime::gameplay::game_framework::possess(player_controller& player, node& pawn)
{
    if (pawn.get_component<pawn_component>() == nullptr)
    {
        LOG_WRN("gameplay: node '%s' has no pawn component; player %d does not possess it",
                label(pawn).c_str(),
                player.index());
        return false;
    }
    if (player.pawn() == &pawn)
    {
        return true;
    }
    if (!rules().can_possess(*this, player, pawn))
    {
        return false;
    }
    // A pawn has one controller, and a controller one pawn.
    if (player_controller* previous = controller_of(pawn))
    {
        release(*previous, true);
    }
    release(player, true);
    player.m_pawn = pawn.handle();
    rules().on_possessed(*this, player, pawn);
    return true;
}

void runtime::gameplay::game_framework::unpossess(player_controller& player)
{
    release(player, true);
}

void runtime::gameplay::game_framework::release(player_controller& player, bool notify)
{
    node* pawn = player.pawn();
    player.m_pawn.reset();
    if (pawn == nullptr)
    {
        return;
    }
    if (auto* component = pawn->get_component<pawn_component>())
    {
        component->clear_input();
    }
    if (notify)
    {
        rules().on_unpossessed(*this, player, *pawn);
    }
}

void runtime::gameplay::game_framework::start_players()
{
    if (m_services == nullptr || m_services->scenes == nullptr)
    {
        return;
    }
    std::vector<std::pair<node*, int>> marked;
    each_in_game<pawn_component>(*m_services->scenes,
                                 [&marked](node& owner, pawn_component& pawn)
                                 {
                                     if (pawn.auto_possess >= 0)
                                     {
                                         marked.emplace_back(&owner, pawn.auto_possess);
                                     }
                                 });
    for (const auto& [pawn, index] : marked)
    {
        player_controller* target = player(index);
        if (target != nullptr && target->pawn() == nullptr && controller_of(*pawn) == nullptr)
        {
            possess(*target, *pawn);
        }
    }
    if (pawn_prefab().empty())
    {
        return;
    }
    for (std::size_t index = 0; index < m_players.size(); ++index)
    {
        player_controller& target = *m_players[index];
        if (target.pawn() == nullptr)
        {
            spawn(target);
        }
    }
}

std::vector<runtime::node*> runtime::gameplay::game_framework::spawn_points(std::string_view tag)
{
    std::vector<node*> points;
    if (m_services == nullptr || m_services->scenes == nullptr)
    {
        return points;
    }
    each_in_game<spawn_point_component>(*m_services->scenes,
                                        [&points, tag](node& owner, spawn_point_component& point)
                                        {
                                            if (point.enabled && (tag.empty() || point.tag == tag))
                                            {
                                                points.push_back(&owner);
                                            }
                                        });
    return points;
}

runtime::node*
runtime::gameplay::game_framework::spawn(player_controller& player, node* spawn_point, std::string_view prefab)
{
    node* point = spawn_point;
    if (point == nullptr)
    {
        std::vector<node*> candidates = spawn_points();
        std::erase_if(candidates,
                      [&player](node* candidate)
                      {
                          const auto* admits = candidate->get_component<spawn_point_component>();
                          return admits->player >= 0 && admits->player != player.index();
                      });
        if (candidates.empty())
        {
            LOG_WRN("gameplay: no spawn point admits player %d; it does not spawn", player.index());
            return nullptr;
        }
        point = rules().choose_spawn_point(*this, player, candidates);
        if (point == nullptr)
        {
            return nullptr;
        }
    }

    const std::string chosen_prefab = prefab.empty() ? pawn_prefab() : std::string{prefab};
    const math::mat4 point_world = point->world_matrix();
    node* pawn = rules().make_pawn(*this, player, *point, chosen_prefab);
    if (pawn == nullptr)
    {
        return nullptr;
    }
    if (auto* used = point->get_component<spawn_point_component>())
    {
        used->last_used = ++m_spawns;
    }

    // The point's world pose, as the pawn's local pose under its parent.
    math::quat rotation = rotation_of(point_world);
    if (node* parent = pawn->parent())
    {
        rotation = math::inverse(rotation_of(parent->world_matrix())) * rotation;
    }
    pawn->transform.set_quaternion(rotation);
    pawn->set_world_position(column(point_world, 3));
    if (pawn->get_component<pawn_component>() == nullptr)
    {
        pawn->add_component(pawn_component{});
    }
    if (!possess(player, *pawn))
    {
        return pawn;
    }
    rules().on_player_spawned(*this, player, *pawn);
    return pawn;
}

void runtime::gameplay::game_framework::update(double seconds)
{
    if (m_services == nullptr || m_services->scenes == nullptr)
    {
        return;
    }
    node* chosen = find_mode_node();
    if (chosen == nullptr && !m_project_mode_tried)
    {
        m_project_mode_tried = true;
        chosen = make_project_mode();
    }
    const node_handle next = chosen != nullptr ? chosen->handle() : node_handle{};
    if (!m_started || !(next == m_mode_node))
    {
        start_mode(chosen);
    }
    m_state.elapsed += std::max(seconds, 0.0);
}

void runtime::gameplay::game_framework::feed_input()
{
    if (m_services == nullptr || m_services->input == nullptr)
    {
        return;
    }
    const core::input& input = *m_services->input;
    for (const std::unique_ptr<player_controller>& player : m_players)
    {
        node* pawn = player->pawn();
        auto* component = pawn != nullptr ? pawn->get_component<pawn_component>() : nullptr;
        if (component == nullptr)
        {
            continue;
        }
        const int index = player->index();
        const input_map& map = player->input();
        const auto axis = [&input, index](const std::string& name)
        { return name.empty() ? 0.0f : input.get_axis(index, name); };
        component->set_move(core::math::vec2{axis(map.move_x), axis(map.move_y)});
        component->set_look(core::math::vec2{axis(map.look_x), axis(map.look_y)});
        for (const std::string& action : map.actions)
        {
            if (!action.empty())
            {
                component->set_action(action,
                                      input.is_action_down(index, action),
                                      input.was_action_pressed(index, action),
                                      input.was_action_released(index, action));
            }
        }
    }
}

void runtime::gameplay::game_framework::update_camera(double seconds)
{
    if (m_services == nullptr || m_services->scenes == nullptr)
    {
        return;
    }
    m_cameras.update(seconds, m_services->scenes->persistent_scene());
}

runtime::node* runtime::gameplay::game_framework::find_mode_node()
{
    scene_manager& scenes = *m_services->scenes;
    for (std::size_t index = scenes.scene_count(); index-- > 0;)
    {
        scene& target = scenes.scene_at(index);
        if (scenes.is_tool_scene(target))
        {
            continue;
        }
        node* found = nullptr;
        target.each_visited<game_mode_component>(
            [&found](node& owner, game_mode_component&)
            {
                if (found == nullptr)
                {
                    found = &owner;
                }
            });
        if (found != nullptr)
        {
            return found;
        }
    }
    return nullptr;
}

runtime::node* runtime::gameplay::game_framework::make_project_mode()
{
    const std::string& mode = m_settings.game_mode;
    if (mode.empty())
    {
        return nullptr;
    }
    const bool scripted = mode.ends_with(".lua");
    const type_info* type = default_type_registry().find(scripted ? std::string_view{"lua_behavior"} : mode);
    if (type == nullptr || !type->create_behavior)
    {
        LOG_ERR("gameplay: the game mode '%s' is %s; the default rules run",
                mode.c_str(),
                scripted ? "a script, and this build runs no scripts" : "not a registered behaviour");
        return nullptr;
    }
    std::unique_ptr<behavior> logic = type->create_behavior(m_services);
    if (logic == nullptr)
    {
        LOG_ERR("gameplay: the game mode '%s' could not be made; the default rules run", mode.c_str());
        return nullptr;
    }
    if (scripted)
    {
        const field_info* script = type->find_field("script");
        if (script == nullptr || !script->set(dynamic_cast<void*>(logic.get()), field_value{mode}, m_services))
        {
            LOG_ERR("gameplay: the game mode script '%s' did not load; the default rules run", mode.c_str());
            return nullptr;
        }
    }
    else if (dynamic_cast<game_rules*>(logic.get()) == nullptr)
    {
        LOG_ERR("gameplay: the behaviour '%s' is not a game mode; the default rules run", mode.c_str());
        return nullptr;
    }
    node& made = m_services->scenes->persistent_scene().create_node(core::string_id{k_project_mode_name});
    made.add_component(game_mode_component{});
    made.add_component(behavior_component{std::move(logic)});
    return &made;
}

void runtime::gameplay::game_framework::start_mode(node* mode)
{
    if (m_started)
    {
        rules().on_game_end(*this);
    }
    for (const std::unique_ptr<player_controller>& player : m_players)
    {
        release(*player, false);
    }

    m_mode_node = mode != nullptr ? mode->handle() : node_handle{};
    m_script_rules.reset();
    if (mode != nullptr && native_rules(*mode) == nullptr && m_script_factory)
    {
        m_script_rules = m_script_factory(*mode);
    }

    m_state.phase.clear();
    m_state.elapsed = 0.0;
    m_state.values.clear();

    const unsigned int wanted = wanted_players();
    if (m_players.size() > wanted)
    {
        m_players.resize(wanted);
    }
    while (m_players.size() < wanted)
    {
        add_player();
    }

    m_started = true;
    if (mode != nullptr)
    {
        LOG_INF(
            "gameplay: the game mode on node '%s' starts with %zu player(s)", label(*mode).c_str(), m_players.size());
    }
    else
    {
        LOG_INF("gameplay: the default rules start with %zu player(s)", m_players.size());
    }
    rules().on_game_start(*this);
}

unsigned int runtime::gameplay::game_framework::wanted_players()
{
    unsigned int wanted = m_settings.players;
    if (node* mode = m_mode_node.get())
    {
        if (const auto* component = mode->get_component<game_mode_component>();
            component != nullptr && component->players > 0)
        {
            wanted = static_cast<unsigned int>(component->players);
        }
    }
    return std::clamp(wanted, 1u, max_players);
}
