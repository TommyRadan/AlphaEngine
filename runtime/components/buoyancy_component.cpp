// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/components/buoyancy_component.hpp>

#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>

#include <core/math/mat4.hpp>
#include <core/math/quat.hpp>
#include <runtime/components/rigidbody_component.hpp>
#include <runtime/components/water_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/physics/physics_world.hpp>
#include <runtime/scene.hpp>

namespace
{
    namespace math = core::math;

    // How far the share of the box under water may move from where it was
    // when the body fell asleep before the forces wake it.
    constexpr float sleep_tolerance = 0.01f;

    // An active water of the scene and the node placing it.
    struct water_entry
    {
        const runtime::node* owner{nullptr};
        const runtime::water_component* water{nullptr};
    };
} // namespace

void runtime::buoyancy_component::on_fixed_update(node& owner)
{
    rigidbody_component* body = owner.get_component<rigidbody_component>();
    runtime::scene* owner_scene = owner.scene();
    const engine_services* services = services_of(owner);
    if (body == nullptr || body->type() != physics::body_type::dynamic_body || owner_scene == nullptr ||
        services == nullptr || services->physics == nullptr)
    {
        m_submerged = 0.0f;
        return;
    }

    std::vector<water_entry> waters;
    owner_scene->each<water_component>(
        [&waters](node& water_owner, water_component& water)
        {
            if (water_owner.is_effective_active())
            {
                waters.push_back({&water_owner, &water});
            }
        });
    if (waters.empty())
    {
        m_submerged = 0.0f;
        return;
    }

    // The box goes where the last step left the body, at the node's scale.
    const math::dmat4 node_world = owner.world_matrix();
    const math::mat4 node_axes{node_world};
    const float* m = node_axes.data();
    const math::vec3 scale{math::length(math::vec3{m[0], m[1], m[2]}),
                           math::length(math::vec3{m[4], m[5], m[6]}),
                           math::length(math::vec3{m[8], m[9], m[10]})};
    const math::dvec3 node_position = math::get_translation(node_world);
    // A node further from where the last step left its body than the box is
    // across was moved there by game code since, which takes the body there
    // at the next step.
    const float across = math::length(math::vec3{size.x * scale.x, size.y * scale.y, size.z * scale.z});
    const std::optional<physics::simulated_pose> pose = body->simulated_pose();
    physics::buoyancy_body placed;
    if (pose.has_value() && math::length(pose->position - node_position) <= static_cast<double>(across))
    {
        placed.world = math::translate(pose->position) * math::to_mat4(pose->rotation) * math::scale(scale);
        placed.center_of_mass = pose->center_of_mass;
    }
    else
    {
        placed.world = node_world;
        placed.center_of_mass = node_position;
    }
    placed.linear_velocity = body->linear_velocity();
    placed.angular_velocity = body->angular_velocity();
    placed.mass = body->mass();

    const double time = water_component::clock_of(owner);
    const physics::buoyancy_surface surface = [&waters, time](double x,
                                                              double y) -> std::optional<physics::buoyancy_water>
    {
        std::optional<physics::buoyancy_water> highest;
        for (const water_entry& entry : waters)
        {
            const std::optional<rendering_engine::water_surface_sample> sample =
                entry.water->surface_at(*entry.owner, x, y, time);
            if (sample.has_value() && (!highest.has_value() || sample->height > highest->height))
            {
                highest = physics::buoyancy_water{sample->height, entry.water->density};
            }
        }
        return highest;
    };
    const float submerged =
        physics::buoyancy_forces(placed, center, size, drag, services->physics->gravity(), surface, m_forces);

    // A body asleep stays asleep until the water moves under it.
    if (body->is_sleeping())
    {
        if (std::fabs(submerged - m_submerged) < sleep_tolerance)
        {
            return;
        }
        body->wake_up();
        m_still_steps = 0;
    }
    m_submerged = submerged;

    // The forces keep the body awake until it has stayed still long enough
    // to be at rest, not at the turn of a bob.
    const bool still =
        math::length(placed.linear_velocity) < settle_speed && math::length(placed.angular_velocity) < settle_spin;
    m_still_steps = still ? std::min(m_still_steps + 1, settle_steps) : 0;
    const bool keep_awake = m_still_steps < settle_steps;
    for (const physics::buoyancy_force& force : m_forces)
    {
        body->add_force_at(force.force, force.point, keep_awake);
    }
}
