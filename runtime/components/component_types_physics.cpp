// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file component_types_physics.cpp
 * @brief Registers the physics components: bodies, colliders, character
 *        controllers, joints, ragdolls, destructibles, vehicles, soft
 *        bodies and what floats (with the engine's physics).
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
 *   motors' frequency, damping and largest torque, the collision layer and
 *   the profile it plays, when it plays one. A blend under way, the hits'
 *   weakening, where its balance stands and the bodies' poses are not
 *   saved.
 * - @c "destructible": the fracture asset as a VFS path (a
 *   @c .fracture.json; one made in code has no path and is not saved), the
 *   impulse that breaks it, its pieces' density, lifetime and burst speed.
 *   Whether it broke is not saved: a broken node is a disabled one.
 * - @c "vehicle": its axles, by count and then entry (@c axle_count, then
 *   @c axle_1 .. @c axle_n, each a @c "vehicle_axle" object: the wheels'
 *   place, size and child nodes, the suspension, the steering, the brakes,
 *   whether it is driven and its anti-roll bar), the engine, the gearbox
 *   (@c gear_count, then each forward gear's ratio, @c gear_1 .. @c gear_n),
 *   the differentials and how the wheels feel the ground; the counts are the
 *   type's own fields and the entries the fields an object carries beyond
 *   them, so a reader knows the entries once it has read the counts. Every
 *   angle is in degrees. What the game asks of it (its input) and how it
 *   drives are not saved.
 * - @c "soft_body": the side pinned to the node, the mass, the stretch,
 *   shear and bend compliances and the kind of bend, the pressure, the
 *   solver iterations, the damping, friction, restitution, gravity factor
 *   and particle radius, whether it is double-sided and may sleep, the
 *   wind (its velocity, drag and turbulence), the collision layer and, for
 *   cloth on a character, the joint it is skinned to, how far its free side
 *   swings and its back stop. The particles' positions are not saved.
 * - @c "buoyancy": the box that stands for its node's body in the water
 *   (its size and centre) and the water's drag on it.
 */

#include <runtime/components/component_types_areas.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include <core/os/os.hpp>
#include <runtime/components/buoyancy_component.hpp>
#include <runtime/components/character_controller_component.hpp>
#include <runtime/components/collider_component.hpp>
#include <runtime/components/destructible_component.hpp>
#include <runtime/components/joint_component.hpp>
#include <runtime/components/ragdoll_component.hpp>
#include <runtime/components/rigidbody_component.hpp>
#include <runtime/components/soft_body_component.hpp>
#include <runtime/components/vehicle_component.hpp>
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
        // After the mode, which drops a profile, and before the motors, which a profile drives with.
        ragdoll
            .field("profile",
                   &ragdoll_component::profile,
                   [](ragdoll_component& r, const std::string& name) { r.set_profile(name); })
            .when([](const ragdoll_component& r) { return !r.profile().empty(); });
        const auto powered = [](const ragdoll_component& r)
        { return r.mode() == ragdoll_mode::powered || !r.profile().empty(); };
        ragdoll.field("pinned", &ragdoll_component::pinned, &ragdoll_component::set_pinned)
            .when([](const ragdoll_component& r) { return r.mode() == ragdoll_mode::powered; });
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

    using runtime::vehicle_component;

    // The most axles and forward gears a saved vehicle has.
    constexpr std::int64_t k_max_axles = 16;
    constexpr std::int64_t k_max_gears = 16;

    // A field of the settings at @p member, read and written through a
    // copy of the settings.
    template<typename V>
    runtime::type_builder<vehicle_component>&
    add_setting(runtime::type_builder<vehicle_component>& type, std::string name, V physics::vehicle_settings::*member)
    {
        return type.field(
            std::move(name),
            [member](const vehicle_component& vehicle) { return vehicle.settings().*member; },
            [member](vehicle_component& vehicle, const V& value)
            {
                physics::vehicle_settings settings = vehicle.settings();
                settings.*member = value;
                vehicle.set_settings(settings);
            });
    }

    const runtime::type_info* axle_type()
    {
        return runtime::default_type_registry().find("vehicle_axle");
    }

    // The field @c axle_<index + 1>: axle @p index as a @c "vehicle_axle" object.
    runtime::field_info axle_field(std::size_t index)
    {
        runtime::field_info field;
        field.name = "axle_" + std::to_string(index + 1);
        field.kind = runtime::field_kind::object;
        field.get = [index](const void* object) -> runtime::field_value
        {
            const auto& vehicle = *static_cast<const vehicle_component*>(object);
            const runtime::type_info* type = axle_type();
            if (type == nullptr || index >= vehicle.settings().axles.size())
            {
                return runtime::field_value{std::in_place_type<runtime::object_value>};
            }
            return runtime::field_value{std::in_place_type<runtime::object_value>,
                                        type->snapshot(&vehicle.settings().axles[index])};
        };
        field.set = [index](void* object, const runtime::field_value& value, const runtime::engine_services* services)
        {
            auto& vehicle = *static_cast<vehicle_component*>(object);
            const auto* axle = std::get_if<runtime::object_value>(&value);
            const runtime::type_info* type = axle_type();
            if (axle == nullptr || type == nullptr || axle->type != "vehicle_axle" ||
                index >= vehicle.settings().axles.size())
            {
                return false;
            }
            physics::vehicle_settings settings = vehicle.settings();
            if (!type->apply(&settings.axles[index], *axle, services))
            {
                return false;
            }
            vehicle.set_settings(settings);
            return true;
        };
        return field;
    }

    // The field @c gear_<index + 1>: forward gear @p index's ratio.
    runtime::field_info gear_field(std::size_t index)
    {
        runtime::field_info field;
        field.name = "gear_" + std::to_string(index + 1);
        field.kind = runtime::field_kind::number;
        field.get = [index](const void* object) -> runtime::field_value
        {
            const auto& ratios = static_cast<const vehicle_component*>(object)->settings().gear_ratios;
            return runtime::field_value{std::in_place_type<float>, index < ratios.size() ? ratios[index] : 0.0f};
        };
        field.set = [index](void* object, const runtime::field_value& value, const runtime::engine_services*)
        {
            auto& vehicle = *static_cast<vehicle_component*>(object);
            float ratio = 0.0f;
            if (const float* number = std::get_if<float>(&value))
            {
                ratio = *number;
            }
            else if (const std::int64_t* whole = std::get_if<std::int64_t>(&value))
            {
                ratio = static_cast<float>(*whole);
            }
            else
            {
                return false;
            }
            if (index >= vehicle.settings().gear_ratios.size())
            {
                return false;
            }
            physics::vehicle_settings settings = vehicle.settings();
            settings.gear_ratios[index] = ratio;
            vehicle.set_settings(settings);
            return true;
        };
        return field;
    }

    std::vector<runtime::field_info> list_fields(const vehicle_component& vehicle)
    {
        std::vector<runtime::field_info> fields;
        const physics::vehicle_settings& settings = vehicle.settings();
        for (std::size_t index = 0; index < settings.gear_ratios.size(); ++index)
        {
            fields.push_back(gear_field(index));
        }
        for (std::size_t index = 0; index < settings.axles.size(); ++index)
        {
            fields.push_back(axle_field(index));
        }
        return fields;
    }

    // Resizes the axles to @p count, the ones added a default axle; false out of range.
    bool set_axle_count(vehicle_component& vehicle, std::int64_t count)
    {
        if (count < 0 || count > k_max_axles)
        {
            return false;
        }
        physics::vehicle_settings settings = vehicle.settings();
        settings.axles.resize(static_cast<std::size_t>(count));
        vehicle.set_settings(settings);
        return true;
    }

    // Resizes the forward gears to @p count, a gear added at the ratio of the
    // last one before it (1 for the first); false out of range.
    bool set_gear_count(vehicle_component& vehicle, std::int64_t count)
    {
        if (count < 1 || count > k_max_gears)
        {
            return false;
        }
        physics::vehicle_settings settings = vehicle.settings();
        const float fill = settings.gear_ratios.empty() ? 1.0f : settings.gear_ratios.back();
        settings.gear_ratios.resize(static_cast<std::size_t>(count), fill);
        vehicle.set_settings(settings);
        return true;
    }

    void register_vehicle(runtime::type_registry& registry)
    {
        using physics::vehicle_axle;
        using physics::vehicle_settings;

        registry.register_object<vehicle_axle>("vehicle_axle")
            .field("position", &vehicle_axle::position)
            .field("wheel_radius", &vehicle_axle::wheel_radius)
            .field("wheel_width", &vehicle_axle::wheel_width)
            .field("suspension_min_length", &vehicle_axle::suspension_min_length)
            .field("suspension_max_length", &vehicle_axle::suspension_max_length)
            .field("suspension_frequency", &vehicle_axle::suspension_frequency)
            .field("suspension_damping", &vehicle_axle::suspension_damping)
            .field("max_steer_angle", &vehicle_axle::max_steer_angle)
            .field("driven", &vehicle_axle::driven)
            .field("max_brake_torque", &vehicle_axle::max_brake_torque)
            .field("max_handbrake_torque", &vehicle_axle::max_handbrake_torque)
            .field("anti_roll_bar", &vehicle_axle::anti_roll_bar)
            .field("left_wheel", &vehicle_axle::left_wheel)
            .field("right_wheel", &vehicle_axle::right_wheel);

        auto vehicle = registry.register_component<vehicle_component>("vehicle");
        vehicle.field(
            "axle_count",
            [](const vehicle_component& v) { return static_cast<std::int64_t>(v.settings().axles.size()); },
            set_axle_count);
        add_setting(vehicle, "max_engine_torque", &vehicle_settings::max_engine_torque);
        add_setting(vehicle, "min_rpm", &vehicle_settings::min_rpm);
        add_setting(vehicle, "max_rpm", &vehicle_settings::max_rpm);
        add_setting(vehicle, "transmission", &vehicle_settings::transmission)
            .enumerators({{"automatic", static_cast<std::int64_t>(physics::transmission_mode::automatic)},
                          {"manual", static_cast<std::int64_t>(physics::transmission_mode::manual)}});
        vehicle.field(
            "gear_count",
            [](const vehicle_component& v) { return static_cast<std::int64_t>(v.settings().gear_ratios.size()); },
            set_gear_count);
        add_setting(vehicle, "reverse_gear_ratio", &vehicle_settings::reverse_gear_ratio);
        add_setting(vehicle, "shift_up_rpm", &vehicle_settings::shift_up_rpm);
        add_setting(vehicle, "shift_down_rpm", &vehicle_settings::shift_down_rpm);
        add_setting(vehicle, "shift_time", &vehicle_settings::shift_time);
        add_setting(vehicle, "clutch_release_time", &vehicle_settings::clutch_release_time);
        add_setting(vehicle, "clutch_strength", &vehicle_settings::clutch_strength);
        add_setting(vehicle, "differential_ratio", &vehicle_settings::differential_ratio);
        add_setting(vehicle, "limited_slip_ratio", &vehicle_settings::limited_slip_ratio);
        add_setting(vehicle, "max_pitch_roll_angle", &vehicle_settings::max_pitch_roll_angle);
        add_setting(vehicle, "wheel_cast", &vehicle_settings::cast)
            .enumerators({{"ray", static_cast<std::int64_t>(physics::wheel_cast::ray)},
                          {"sphere", static_cast<std::int64_t>(physics::wheel_cast::sphere)},
                          {"cylinder", static_cast<std::int64_t>(physics::wheel_cast::cylinder)}});
        vehicle.instance_fields(list_fields);
    }
    using runtime::soft_body_component;

    // A soft body field over the member @p member of its settings.
    template<typename V>
    runtime::type_builder<soft_body_component>& soft_body_field(runtime::type_builder<soft_body_component>& builder,
                                                                const char* name,
                                                                V physics::soft_body_settings::*member)
    {
        return builder.field(
            name,
            [member](const soft_body_component& body) { return body.settings().*member; },
            [member](soft_body_component& body, V value)
            {
                physics::soft_body_settings settings = body.settings();
                settings.*member = value;
                body.set_settings(settings);
            });
    }

    void register_soft_body(runtime::type_registry& registry)
    {
        using physics::soft_body_bend;
        using physics::soft_body_pin;
        auto body = registry.register_component<soft_body_component>("soft_body");
        body.field(
                "pin",
                [](const soft_body_component& b) { return b.pin(); },
                [](soft_body_component& b, soft_body_pin pin)
                {
                    if (pin < soft_body_pin::none || pin > soft_body_pin::max_z)
                    {
                        return false;
                    }
                    b.set_pin(pin);
                    return true;
                })
            .enumerators({{"none", static_cast<int64_t>(soft_body_pin::none)},
                          {"min_x", static_cast<int64_t>(soft_body_pin::min_x)},
                          {"max_x", static_cast<int64_t>(soft_body_pin::max_x)},
                          {"min_y", static_cast<int64_t>(soft_body_pin::min_y)},
                          {"max_y", static_cast<int64_t>(soft_body_pin::max_y)},
                          {"min_z", static_cast<int64_t>(soft_body_pin::min_z)},
                          {"max_z", static_cast<int64_t>(soft_body_pin::max_z)}});
        soft_body_field(body, "mass", &physics::soft_body_settings::mass);
        soft_body_field(body, "stretch_compliance", &physics::soft_body_settings::stretch_compliance);
        soft_body_field(body, "shear_compliance", &physics::soft_body_settings::shear_compliance);
        soft_body_field(body, "bend_compliance", &physics::soft_body_settings::bend_compliance);
        body.field(
                "bend",
                [](const soft_body_component& b) { return b.settings().bend; },
                [](soft_body_component& b, soft_body_bend bend)
                {
                    if (bend < soft_body_bend::none || bend > soft_body_bend::dihedral)
                    {
                        return false;
                    }
                    physics::soft_body_settings settings = b.settings();
                    settings.bend = bend;
                    b.set_settings(settings);
                    return true;
                })
            .enumerators({{"none", static_cast<int64_t>(soft_body_bend::none)},
                          {"distance", static_cast<int64_t>(soft_body_bend::distance)},
                          {"dihedral", static_cast<int64_t>(soft_body_bend::dihedral)}});
        soft_body_field(body, "pressure", &physics::soft_body_settings::pressure);
        soft_body_field(body, "iterations", &physics::soft_body_settings::iterations);
        soft_body_field(body, "linear_damping", &physics::soft_body_settings::linear_damping);
        soft_body_field(body, "friction", &physics::soft_body_settings::friction);
        soft_body_field(body, "restitution", &physics::soft_body_settings::restitution);
        soft_body_field(body, "gravity_factor", &physics::soft_body_settings::gravity_factor);
        soft_body_field(body, "vertex_radius", &physics::soft_body_settings::vertex_radius);
        soft_body_field(body, "double_sided", &physics::soft_body_settings::double_sided);
        soft_body_field(body, "allow_sleeping", &physics::soft_body_settings::allow_sleeping);
        soft_body_field(body, "wind", &physics::soft_body_settings::wind);
        soft_body_field(body, "wind_share", &physics::soft_body_settings::wind_share);
        soft_body_field(body, "wind_drag", &physics::soft_body_settings::wind_drag);
        soft_body_field(body, "wind_turbulence", &physics::soft_body_settings::wind_turbulence);
        soft_body_field(body, "layer", &physics::soft_body_settings::layer);
        body.field("skin_joint", &soft_body_component::skin_joint, &soft_body_component::set_skin_joint);
        const auto skinned = [](const soft_body_component& b) { return !b.skin_joint().empty(); };
        body.field("skin_max_distance",
                   &soft_body_component::skin_max_distance,
                   &soft_body_component::set_skin_max_distance)
            .when(skinned);
        soft_body_field(body, "back_stop_distance", &physics::soft_body_settings::back_stop_distance).when(skinned);
        soft_body_field(body, "back_stop_radius", &physics::soft_body_settings::back_stop_radius).when(skinned);
    }

    void register_buoyancy(runtime::type_registry& registry)
    {
        using component = runtime::buoyancy_component;
        registry.register_component<component>("buoyancy")
            .field("size", &component::size)
            .field("center", &component::center)
            .field("drag", &component::drag);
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
    register_vehicle(registry);
    register_soft_body(registry);
    register_buoyancy(registry);
}
