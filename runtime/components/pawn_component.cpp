// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/components/pawn_component.hpp>

#include <algorithm>
#include <cmath>
#include <optional>

#include <alpha/config.hpp>
#include <core/math/constants.hpp>
#include <core/math/math.hpp>
#include <core/math/quat.hpp>
#include <core/math/vec3.hpp>
#include <core/time.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/gameplay/camera_manager.hpp>
#include <runtime/gameplay/game_framework.hpp>
#include <runtime/node.hpp>
#if ALPHA_WITH_PHYSICS
#include <runtime/components/character_controller_component.hpp>
#endif

namespace
{
    namespace math = core::math;

    // A direction shorter than this has no heading to walk or turn along.
    constexpr float k_min_direction = 1e-4f;

    // The fixed step's length when the pawn's scene has no clock (a unit test's).
    constexpr double k_default_step = 1.0 / 60.0;

    // The ground-plane forward and right of the gameplay camera's view, or none without one.
    std::optional<math::vec3> view_forward(const runtime::engine_services* services)
    {
        if (services == nullptr || services->gameplay == nullptr)
        {
            return std::nullopt;
        }
        const std::optional<runtime::gameplay::camera_view>& view = services->gameplay->cameras().view();
        if (!view.has_value() || services->gameplay->cameras().view_target() == nullptr)
        {
            return std::nullopt;
        }
        math::vec3 forward = view->rotation * math::world_forward;
        forward = forward - (math::world_up * math::dot(forward, math::world_up));
        if (math::length(forward) < k_min_direction)
        {
            return std::nullopt;
        }
        return math::normalize(forward);
    }
} // namespace

const runtime::pawn_component::action_state* runtime::pawn_component::find_action(std::string_view name) const noexcept
{
    const auto found = std::find_if(
        m_actions.begin(), m_actions.end(), [name](const action_state& held) { return held.name == name; });
    return found != m_actions.end() ? &*found : nullptr;
}

bool runtime::pawn_component::action_down(std::string_view name) const noexcept
{
    const action_state* state = find_action(name);
    return state != nullptr && state->down;
}

bool runtime::pawn_component::action_pressed(std::string_view name) const noexcept
{
    const action_state* state = find_action(name);
    return state != nullptr && state->pressed;
}

bool runtime::pawn_component::action_released(std::string_view name) const noexcept
{
    const action_state* state = find_action(name);
    return state != nullptr && state->released;
}

void runtime::pawn_component::set_action(std::string_view name, bool down, bool pressed, bool released)
{
    auto found = std::find_if(
        m_actions.begin(), m_actions.end(), [name](const action_state& held) { return held.name == name; });
    if (found == m_actions.end())
    {
        m_actions.push_back(action_state{std::string{name}, down, pressed, released});
        return;
    }
    found->down = down;
    found->pressed = pressed;
    found->released = released;
}

void runtime::pawn_component::clear_input() noexcept
{
    m_move = {};
    m_look = {};
    for (action_state& state : m_actions)
    {
        state.down = false;
        state.pressed = false;
        state.released = false;
    }
}

void runtime::pawn_component::on_attach(node&)
{
    clear_input();
}

void runtime::pawn_component::on_fixed_update(node& owner)
{
    if (!(move_speed > 0.0f))
    {
        return;
    }
    const engine_services* services = services_of(owner);

    math::vec3 forward = math::world_forward;
    if (view_relative)
    {
        forward = view_forward(services).value_or(math::world_forward);
    }
    const math::vec3 right = math::cross(forward, math::world_up);
    math::vec2 input = m_move;
    if (math::length(input) > 1.0f)
    {
        input = math::normalize(input);
    }
    const math::vec3 velocity = ((forward * input.y) + (right * input.x)) * move_speed;
    const double step =
        services != nullptr && services->time != nullptr ? services->time->fixed_delta_time() : k_default_step;

#if ALPHA_WITH_PHYSICS
    if (character_controller_component* character = owner.get_component<character_controller_component>())
    {
        character->move(velocity);
        if (jump_speed > 0.0f && action_pressed(jump_action) && character->is_grounded())
        {
            character->jump(jump_speed);
        }
    }
    else
#endif
    {
        if (math::length(velocity) > 0.0f)
        {
            owner.transform.set_position(owner.transform.get_position() + (velocity * static_cast<float>(step)));
        }
    }

    if (turn_rate > 0.0f && math::length(velocity) > k_min_direction)
    {
        const math::quat current = owner.transform.get_quaternion();
        const math::quat facing = math::quat_look_at(velocity, math::world_up);
        const float cosine = std::min(std::fabs(math::dot(current, facing)), 1.0f);
        const float angle = 2.0f * std::acos(cosine);
        const float turn = (turn_rate * math::pi / 180.0f) * static_cast<float>(step);
        if (angle > 0.0f)
        {
            owner.transform.set_quaternion(math::slerp(current, facing, angle <= turn ? 1.0f : turn / angle));
        }
    }
}
