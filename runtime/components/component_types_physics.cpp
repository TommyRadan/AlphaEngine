// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file component_types_physics.cpp
 * @brief Registers the physics components: bodies, colliders, character
 *        controllers, joints, ragdolls and destructibles (with the engine's
 *        physics).
 *
 * - @c "rigidbody": body type, mass, friction, restitution, damping,
 *   gravity scale and, for a dynamic body, its current velocities; saved
 *   (@c type_builder::saved), so a save game carries a marked body's
 *   velocities.
 * - @c "collider": shape, fitting, dimensions, a convex hull's points, the
 *   offset, the trigger flag, the collision layer and the physics material
 *   as a VFS path (runtime/physics/physics_material.hpp; a material made in
 *   code has no path and is not saved).
 * - @c "character_controller": the capsule's radius and height, the
 *   steepest walkable slope, the step height, how far it keeps to the
 *   floor, its mass, push strength, gravity scale and collision layer. What the
 *   game asks of it (walking, jumping) is not saved.
 * - @c "joint": its kind, the connected node's name, its frame (anchor,
 *   axis, normal, the connected side's anchor), whether the joined bodies
 *   collide, the limits and soft limits that apply to its kind, and its
 *   motor (mode, targets, force, torque and spring); every angle in
 *   degrees. A connected node game code set directly is saved as its name.
 * - @c "ragdoll": the ragdoll asset as a VFS path
 *   (runtime/physics/ragdoll.hpp; one made in code has no path and is not
 *   saved), the mode, whether a powered ragdoll's root is pinned, its
 *   motors' frequency, damping and largest torque, and the collision
 *   layer. A blend under way and the bodies' poses are not saved.
 * - @c "destructible": the fracture asset as a VFS path (a
 *   @c .fracture.json; one made in code has no path and is not saved), the
 *   impulse that breaks it, its pieces' density, lifetime and burst speed.
 *   Whether it broke is not saved: a broken node is a disabled one.
 */

#include <runtime/components/component_types_areas.hpp>

#include <algorithm>
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <core/os/os.hpp>
#include <runtime/components/character_controller_component.hpp>
#include <runtime/components/collider_component.hpp>
#include <runtime/components/destructible_component.hpp>
#include <runtime/components/joint_component.hpp>
#include <runtime/components/ragdoll_component.hpp>
#include <runtime/components/rigidbody_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/reflection.hpp>
#include <runtime/scene_assets.hpp>

namespace
{
    namespace physics = runtime::physics;

    using runtime::collider_component;
    using runtime::rigidbody_component;

    bool is_dynamic(const rigidbody_component& body)
    {
        return body.type() == physics::body_type::dynamic_body;
    }

    bool set_body_type(rigidbody_component& body, physics::body_type type)
    {
        if (type != physics::body_type::static_body && type != physics::body_type::kinematic_body &&
            type != physics::body_type::dynamic_body)
        {
            return false;
        }
        body.set_type(type);
        return true;
    }

    void register_rigidbody(runtime::type_registry& registry)
    {
        registry.register_component<rigidbody_component>("rigidbody")
            .field("type", &rigidbody_component::type, set_body_type)
            .enumerators({{"static", static_cast<int64_t>(physics::body_type::static_body)},
                          {"kinematic", static_cast<int64_t>(physics::body_type::kinematic_body)},
                          {"dynamic", static_cast<int64_t>(physics::body_type::dynamic_body)}})
            .field("mass", &rigidbody_component::mass, &rigidbody_component::set_mass)
            .field("friction", &rigidbody_component::friction, &rigidbody_component::set_friction)
            .field("restitution", &rigidbody_component::restitution, &rigidbody_component::set_restitution)
            .field("linear_damping", &rigidbody_component::linear_damping, &rigidbody_component::set_linear_damping)
            .field("angular_damping", &rigidbody_component::angular_damping, &rigidbody_component::set_angular_damping)
            .field("gravity_scale", &rigidbody_component::gravity_scale, &rigidbody_component::set_gravity_scale)
            .field("linear_velocity", &rigidbody_component::linear_velocity, &rigidbody_component::set_linear_velocity)
            .when(is_dynamic)
            .field(
                "angular_velocity", &rigidbody_component::angular_velocity, &rigidbody_component::set_angular_velocity)
            .when(is_dynamic)
            .saved();
    }

    // A member of the collider's settings, read and written through them.
    template<typename V>
    runtime::type_builder<collider_component>& add_collider_field(runtime::type_builder<collider_component>& type,
                                                                  std::string name,
                                                                  V physics::collider_settings::*member)
    {
        return type.field(
            std::move(name),
            [member](const collider_component& collider) { return collider.settings().*member; },
            [member](collider_component& collider, const V& value)
            {
                physics::collider_settings settings = collider.settings();
                settings.*member = value;
                collider.set_settings(settings);
            });
    }

    bool set_collider_shape(collider_component& collider, physics::collider_shape shape)
    {
        if (shape != physics::collider_shape::box && shape != physics::collider_shape::sphere &&
            shape != physics::collider_shape::capsule && shape != physics::collider_shape::convex_hull &&
            shape != physics::collider_shape::heightfield)
        {
            return false;
        }
        physics::collider_settings settings = collider.settings();
        settings.shape = shape;
        collider.set_settings(settings);
        return true;
    }

    std::string physics_material_reference(const std::shared_ptr<const physics::physics_material>& material)
    {
        return material != nullptr && !material->key.empty() ? runtime::file_reference(material->key) : std::string{};
    }

    std::optional<std::shared_ptr<const physics::physics_material>>
    load_physics_material(const std::string& reference, const runtime::engine_services* /*services*/)
    {
        if (reference.empty())
        {
            return std::shared_ptr<const physics::physics_material>{};
        }
        std::shared_ptr<const physics::physics_material> material =
            physics::load_material(core::os::utf8_path(reference));
        if (material == nullptr)
        {
            return std::nullopt;
        }
        return material;
    }

    void register_collider(runtime::type_registry& registry)
    {
        using physics::collider_settings;
        using physics::collider_shape;
        auto collider = registry.register_component<collider_component>("collider");
        collider.field("shape", &collider_component::shape, set_collider_shape)
            .enumerators({{"box", static_cast<int64_t>(collider_shape::box)},
                          {"sphere", static_cast<int64_t>(collider_shape::sphere)},
                          {"capsule", static_cast<int64_t>(collider_shape::capsule)},
                          {"convex_hull", static_cast<int64_t>(collider_shape::convex_hull)},
                          {"heightfield", static_cast<int64_t>(collider_shape::heightfield)}});
        add_collider_field(collider, "fit_to_mesh", &collider_settings::fit_to_mesh)
            .when([](const collider_component& c) { return c.shape() != collider_shape::heightfield; });
        add_collider_field(collider, "half_extents", &collider_settings::half_extents)
            .when([](const collider_component& c) { return c.shape() == collider_shape::box; });
        add_collider_field(collider, "radius", &collider_settings::radius)
            .when([](const collider_component& c)
                  { return c.shape() == collider_shape::sphere || c.shape() == collider_shape::capsule; });
        add_collider_field(collider, "half_height", &collider_settings::half_height)
            .when([](const collider_component& c) { return c.shape() == collider_shape::capsule; });
        add_collider_field(collider, "center", &collider_settings::center)
            .when([](const collider_component& c)
                  { return c.shape() != collider_shape::convex_hull && c.shape() != collider_shape::heightfield; });
        add_collider_field(collider, "points", &collider_settings::points)
            .when([](const collider_component& c) { return c.shape() == collider_shape::convex_hull; });
        add_collider_field(collider, "trigger", &collider_settings::is_trigger);
        collider.field("layer", &collider_component::layer, &collider_component::set_layer);
        collider
            .field("material",
                   &collider_component::material,
                   &collider_component::set_material,
                   physics_material_reference,
                   load_physics_material)
            .asset("physics_material");
    }

    void register_character_controller(runtime::type_registry& registry)
    {
        using runtime::character_controller_component;
        using character = character_controller_component;
        registry.register_component<character>("character_controller")
            .field("radius", &character::radius, &character::set_radius)
            .field("height", &character::height, &character::set_height)
            .field("max_slope_angle", &character::max_slope_angle, &character::set_max_slope_angle)
            .field("step_height", &character::step_height, &character::set_step_height)
            .field("stick_to_floor", &character::stick_to_floor, &character::set_stick_to_floor)
            .field("mass", &character::mass, &character::set_mass)
            .field("push_strength", &character::push_strength, &character::set_push_strength)
            .field("gravity_scale", &character::gravity_scale, &character::set_gravity_scale)
            .field("layer", &character::layer, &character::set_layer);
    }

    using runtime::joint_component;

    template<typename V>
    runtime::type_builder<joint_component>&
    add_joint_field(runtime::type_builder<joint_component>& type, std::string name, V physics::joint_settings::*member)
    {
        return type.field(
            std::move(name),
            [member](const joint_component& joint) { return joint.settings().*member; },
            [member](joint_component& joint, const V& value)
            {
                physics::joint_settings settings = joint.settings();
                settings.*member = value;
                joint.set_settings(settings);
            });
    }

    // A predicate for .when(): the joint is of one of @p types.
    auto joint_of(std::initializer_list<physics::joint_type> types)
    {
        return [kinds = std::vector<physics::joint_type>(types)](const joint_component& joint)
        { return std::find(kinds.begin(), kinds.end(), joint.type()) != kinds.end(); };
    }

    bool set_joint_type(joint_component& joint, physics::joint_type type)
    {
        if (type != physics::joint_type::fixed && type != physics::joint_type::hinge &&
            type != physics::joint_type::slider && type != physics::joint_type::distance &&
            type != physics::joint_type::cone && type != physics::joint_type::six_dof)
        {
            return false;
        }
        joint.set_type(type);
        return true;
    }

    bool set_joint_motor(joint_component& joint, physics::motor_mode mode)
    {
        if (mode != physics::motor_mode::off && mode != physics::motor_mode::velocity &&
            mode != physics::motor_mode::position)
        {
            return false;
        }
        joint.set_motor(mode, joint.motor_target());
        return true;
    }

    void register_joint(runtime::type_registry& registry)
    {
        using physics::joint_settings;
        using physics::joint_type;
        using physics::motor_mode;
        auto joint = registry.register_component<joint_component>("joint");
        joint.field("type", &joint_component::type, set_joint_type)
            .enumerators({{"fixed", static_cast<int64_t>(joint_type::fixed)},
                          {"hinge", static_cast<int64_t>(joint_type::hinge)},
                          {"slider", static_cast<int64_t>(joint_type::slider)},
                          {"distance", static_cast<int64_t>(joint_type::distance)},
                          {"cone", static_cast<int64_t>(joint_type::cone)},
                          {"six_dof", static_cast<int64_t>(joint_type::six_dof)}});
        add_joint_field(joint, "connected", &joint_settings::connected);
        add_joint_field(joint, "anchor", &joint_settings::anchor);
        add_joint_field(joint, "axis", &joint_settings::axis)
            .when(joint_of(
                {joint_type::fixed, joint_type::hinge, joint_type::slider, joint_type::cone, joint_type::six_dof}));
        add_joint_field(joint, "normal", &joint_settings::normal)
            .when(joint_of(
                {joint_type::fixed, joint_type::hinge, joint_type::slider, joint_type::cone, joint_type::six_dof}));
        add_joint_field(joint, "auto_connected_anchor", &joint_settings::auto_connected_anchor);
        add_joint_field(joint, "connected_anchor", &joint_settings::connected_anchor)
            .when([](const joint_component& j) { return !j.settings().auto_connected_anchor; });
        add_joint_field(joint, "collide_connected", &joint_settings::collide_connected);

        const auto limited = joint_of({joint_type::hinge, joint_type::slider});
        add_joint_field(joint, "limits_enabled", &joint_settings::limits_enabled).when(limited);
        add_joint_field(joint, "limit_min", &joint_settings::limit_min).when(limited);
        add_joint_field(joint, "limit_max", &joint_settings::limit_max).when(limited);

        const auto distance = joint_of({joint_type::distance});
        add_joint_field(joint, "min_distance", &joint_settings::min_distance).when(distance);
        add_joint_field(joint, "max_distance", &joint_settings::max_distance).when(distance);

        const auto cone = joint_of({joint_type::cone});
        add_joint_field(joint, "cone_angle_y", &joint_settings::cone_angle_y).when(cone);
        add_joint_field(joint, "cone_angle_z", &joint_settings::cone_angle_z).when(cone);
        add_joint_field(joint, "twist_min", &joint_settings::twist_min).when(cone);
        add_joint_field(joint, "twist_max", &joint_settings::twist_max).when(cone);

        const auto six_dof = joint_of({joint_type::six_dof});
        add_joint_field(joint, "linear_min", &joint_settings::linear_min).when(six_dof);
        add_joint_field(joint, "linear_max", &joint_settings::linear_max).when(six_dof);
        add_joint_field(joint, "angular_min", &joint_settings::angular_min).when(six_dof);
        add_joint_field(joint, "angular_max", &joint_settings::angular_max).when(six_dof);
        add_joint_field(joint, "free_axes", &joint_settings::free_axes).when(six_dof);

        const auto springy =
            joint_of({joint_type::hinge, joint_type::slider, joint_type::distance, joint_type::six_dof});
        add_joint_field(joint, "limit_spring_frequency", &joint_settings::limit_spring_frequency).when(springy);
        add_joint_field(joint, "limit_spring_damping", &joint_settings::limit_spring_damping).when(springy);

        const auto driven = joint_of({joint_type::hinge, joint_type::slider, joint_type::cone, joint_type::six_dof});
        const auto turning = joint_of({joint_type::cone, joint_type::six_dof});
        joint.field("motor", &joint_component::motor, set_joint_motor)
            .enumerators({{"off", static_cast<int64_t>(motor_mode::off)},
                          {"velocity", static_cast<int64_t>(motor_mode::velocity)},
                          {"position", static_cast<int64_t>(motor_mode::position)}})
            .when(driven);
        add_joint_field(joint, "motor_target", &joint_settings::motor_target).when(limited);
        add_joint_field(joint, "motor_target_rotation", &joint_settings::motor_target_rotation).when(turning);
        add_joint_field(joint, "motor_target_angular_velocity", &joint_settings::motor_target_angular_velocity)
            .when(turning);
        add_joint_field(joint, "motor_target_position", &joint_settings::motor_target_position).when(six_dof);
        add_joint_field(joint, "motor_target_velocity", &joint_settings::motor_target_velocity).when(six_dof);
        add_joint_field(joint, "motor_max_force", &joint_settings::motor_max_force)
            .when(joint_of({joint_type::slider, joint_type::six_dof}));
        add_joint_field(joint, "motor_max_torque", &joint_settings::motor_max_torque)
            .when(joint_of({joint_type::hinge, joint_type::cone, joint_type::six_dof}));
        add_joint_field(joint, "motor_frequency", &joint_settings::motor_frequency).when(driven);
        add_joint_field(joint, "motor_damping", &joint_settings::motor_damping).when(driven);
    }

    using runtime::ragdoll_component;

    std::string ragdoll_reference(const std::shared_ptr<const physics::ragdoll_asset>& ragdoll)
    {
        return ragdoll != nullptr && !ragdoll->key.empty() ? runtime::file_reference(ragdoll->key) : std::string{};
    }

    std::optional<std::shared_ptr<const physics::ragdoll_asset>>
    load_ragdoll_reference(const std::string& reference, const runtime::engine_services* /*services*/)
    {
        if (reference.empty())
        {
            return std::shared_ptr<const physics::ragdoll_asset>{};
        }
        std::shared_ptr<const physics::ragdoll_asset> ragdoll = physics::load_ragdoll(core::os::utf8_path(reference));
        if (ragdoll == nullptr)
        {
            return std::nullopt;
        }
        return ragdoll;
    }

    bool set_ragdoll_mode(ragdoll_component& ragdoll, physics::ragdoll_mode mode)
    {
        if (mode != physics::ragdoll_mode::kinematic && mode != physics::ragdoll_mode::simulated &&
            mode != physics::ragdoll_mode::powered)
        {
            return false;
        }
        ragdoll.set_mode(mode);
        return true;
    }

    void register_ragdoll(runtime::type_registry& registry)
    {
        using physics::ragdoll_mode;
        auto ragdoll = registry.register_component<ragdoll_component>("ragdoll");
        ragdoll
            .field("ragdoll",
                   &ragdoll_component::ragdoll,
                   &ragdoll_component::set_ragdoll,
                   ragdoll_reference,
                   load_ragdoll_reference)
            .asset("ragdoll");
        ragdoll.field("mode", &ragdoll_component::mode, set_ragdoll_mode)
            .enumerators({{"kinematic", static_cast<int64_t>(ragdoll_mode::kinematic)},
                          {"simulated", static_cast<int64_t>(ragdoll_mode::simulated)},
                          {"powered", static_cast<int64_t>(ragdoll_mode::powered)}});
        const auto powered = [](const ragdoll_component& r) { return r.mode() == ragdoll_mode::powered; };
        ragdoll.field("pinned", &ragdoll_component::pinned, &ragdoll_component::set_pinned).when(powered);
        ragdoll.field("motor_frequency", &ragdoll_component::motor_frequency, &ragdoll_component::set_motor_frequency)
            .when(powered);
        ragdoll.field("motor_damping", &ragdoll_component::motor_damping, &ragdoll_component::set_motor_damping)
            .when(powered);
        ragdoll
            .field("motor_max_torque", &ragdoll_component::motor_max_torque, &ragdoll_component::set_motor_max_torque)
            .when(powered);
        ragdoll.field("layer", &ragdoll_component::layer, &ragdoll_component::set_layer);
    }

    using runtime::destructible_component;

    std::string fracture_reference(const std::shared_ptr<const runtime::fracture_asset>& fracture)
    {
        return fracture != nullptr ? fracture->path : std::string{};
    }

    std::optional<std::shared_ptr<const runtime::fracture_asset>>
    load_fracture_reference(const std::string& reference, const runtime::engine_services* services)
    {
        if (reference.empty())
        {
            return std::shared_ptr<const runtime::fracture_asset>{};
        }
        std::shared_ptr<const runtime::fracture_asset> fracture = runtime::load_fracture(reference, services);
        if (fracture == nullptr)
        {
            return std::nullopt;
        }
        return fracture;
    }

    void register_destructible(runtime::type_registry& registry)
    {
        auto destructible = registry.register_component<destructible_component>("destructible");
        destructible
            .field("fracture",
                   &destructible_component::fracture,
                   &destructible_component::set_fracture,
                   fracture_reference,
                   load_fracture_reference)
            .asset("fracture");
        destructible.field(
            "break_impulse", &destructible_component::break_impulse, &destructible_component::set_break_impulse);
        destructible.field("density", &destructible_component::density, &destructible_component::set_density);
        destructible.field(
            "debris_lifetime", &destructible_component::debris_lifetime, &destructible_component::set_debris_lifetime);
        destructible.field(
            "burst_speed", &destructible_component::burst_speed, &destructible_component::set_burst_speed);
    }
} // namespace

void runtime::register_physics_body_component_types(type_registry& registry)
{
    register_rigidbody(registry);
    register_collider(registry);
    register_character_controller(registry);
}

void runtime::register_physics_joint_component_types(type_registry& registry)
{
    register_joint(registry);
    register_ragdoll(registry);
    register_destructible(registry);
}
