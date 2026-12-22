// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file world_bindings.cpp
 * @brief Nodes, scenes, the built-in components, @c input and @c log as
 *        Lua values (runtime/scripting/lua_behavior.hpp lists the API).
 *
 * Nothing here hands Lua a pointer. A node is a @ref node_ref over its
 * @ref runtime::node_handle, a scene a @ref scene_ref over its root's, and a component
 * a handle over its node that looks the component up on every use, so a
 * script can keep any of them past the object's life and only ever gets an
 * error for it. Structural changes a script asks for from inside a scene
 * walk go through the scene's deferred commands, as native code's must.
 */

#define LOG_CATEGORY "script"

#include <runtime/scripting/lua_state.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include <core/input.hpp>
#include <core/log.hpp>
#include <core/math/math.hpp>
#include <core/os/os.hpp>
#include <core/time.hpp>
#include <rendering_engine/camera/camera.hpp>
#include <rendering_engine/camera/lens_settings.hpp>
#include <rendering_engine/camera/perspective_camera.hpp>
#include <rendering_engine/lighting/directional_light.hpp>
#include <rendering_engine/lighting/disc_light.hpp>
#include <rendering_engine/lighting/light.hpp>
#include <rendering_engine/lighting/point_light.hpp>
#include <rendering_engine/lighting/rect_light.hpp>
#include <rendering_engine/lighting/spot_light.hpp>
#include <rendering_engine/lighting/tube_light.hpp>
#include <rendering_engine/render_proxies.hpp>
#include <rendering_engine/render_texture.hpp>
#include <runtime/components/behavior_component.hpp>
#include <runtime/components/camera_component.hpp>
#include <runtime/components/decal_component.hpp>
#include <runtime/components/fluid_component.hpp>
#include <runtime/components/foliage_component.hpp>
#include <runtime/components/hair_component.hpp>
#include <runtime/components/irradiance_volume_component.hpp>
#include <runtime/components/light_component.hpp>
#include <runtime/components/reflection_probe_component.hpp>
#include <runtime/components/terrain_component.hpp>
#include <runtime/components/volume_component.hpp>
#include <runtime/components/water_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/engine_settings.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>

#include <alpha/config.hpp>
#if ALPHA_WITH_AUDIO
#include <assets/sound_container.hpp>
#include <core/audio/audio_graph_voice.hpp>
#include <runtime/components/audio_event_component.hpp>
#include <runtime/components/audio_source_component.hpp>
#include <runtime/scene_assets.hpp>
#include <runtime/sound_player.hpp>
#endif
#if ALPHA_WITH_PHYSICS
#include <runtime/components/buoyancy_component.hpp>
#include <runtime/components/character_controller_component.hpp>
#include <runtime/components/destructible_component.hpp>
#include <runtime/components/joint_component.hpp>
#include <runtime/components/ragdoll_component.hpp>
#include <runtime/components/rigidbody_component.hpp>
#include <runtime/components/soft_body_component.hpp>
#endif

namespace
{
    namespace math = core::math;
    using runtime::scripting::make_node_ref;
    using runtime::scripting::node_ref;
    using runtime::scripting::raise;
    using runtime::scripting::render_texture_handle;
    using runtime::scripting::scene_ref;

    std::string label(const runtime::node& target)
    {
        return target.name().empty() ? std::string{"<unnamed>"} : std::string{target.name().view()};
    }

    sol::optional<node_ref> optional_ref(runtime::node* target)
    {
        if (target == nullptr)
        {
            return sol::nullopt;
        }
        return make_node_ref(*target);
    }

    // True while @p scene is being walked, so a structural change must wait.
    bool walking(const runtime::scene* scene)
    {
        return scene != nullptr && scene->is_traversing();
    }

    void set_active(runtime::node& target, bool active)
    {
        runtime::scene* scene = target.scene();
        if (walking(scene))
        {
            scene->defer_set_active(target, active);
        }
        else
        {
            target.set_active(active);
        }
    }

    // Moves @p target under @p parent, or under its scene's root when
    // @p parent is null.
    void set_parent(runtime::node& target, runtime::node* parent)
    {
        runtime::scene* scene = target.scene();
        if (parent == nullptr)
        {
            if (scene == nullptr)
            {
                raise("node '" + label(target) + "' belongs to no scene, so it has no scene root to move under");
            }
            parent = &scene->root;
        }
        if (target.parent() == parent)
        {
            return;
        }
        runtime::scene* parent_scene = parent->scene();
        if (walking(scene) || walking(parent_scene))
        {
            (scene != nullptr ? scene : parent_scene)->defer_reparent(target, parent);
        }
        else
        {
            parent->add(target);
        }
    }

    // The @c C component of @p owner's node; an error when the node is gone
    // or no longer has one.
    template<typename C>
    C& component_of(const node_ref& owner, const char* what)
    {
        runtime::node& target = owner.resolve();
        C* found = target.get_component<C>();
        if (found == nullptr)
        {
            raise("node '" + label(target) + "' has no " + what + " any more");
        }
        return *found;
    }

    struct light_ref
    {
        node_ref owner;

        rendering_engine::light& resolve() const
        {
            rendering_engine::light* light = component_of<runtime::light_component>(owner, "light").get();
            if (light == nullptr)
            {
                raise("node '" + label(owner.resolve()) + "' has an empty light component");
            }
            return *light;
        }

        runtime::light_component& component() const
        {
            return component_of<runtime::light_component>(owner, "light");
        }

        // Shapes the point or spot light by the IES profile at @p path; ""
        // clears it, and an error when it does not load.
        void set_ies_profile(const std::string& path) const
        {
            const rendering_engine::light_type type = resolve().type();
            if (type != rendering_engine::light_type::point && type != rendering_engine::light_type::spot)
            {
                raise("only a point or spot light has an ies_profile");
            }
            runtime::node& target = owner.resolve();
            if (!component().set_ies_profile(path, runtime::services_of(target)))
            {
                raise("the light of node '" + label(target) + "' could not load the IES profile '" + path +
                      "' (the log has the reason)");
            }
        }

        // Shapes the spot, point or directional light by the light function
        // graph at @p path; "" clears it, and an error when it does not
        // register.
        void set_light_function(const std::string& path) const
        {
            const rendering_engine::light_type type = resolve().type();
            if (type != rendering_engine::light_type::point && type != rendering_engine::light_type::spot &&
                type != rendering_engine::light_type::directional)
            {
                raise("only a spot, point or directional light has a light_function");
            }
            runtime::node& target = owner.resolve();
            if (!component().set_light_function(path, runtime::services_of(target)))
            {
                raise("the light of node '" + label(target) + "' could not take the light function '" + path +
                      "' (the log has the reason)");
            }
        }
    };

    const char* light_kind(const rendering_engine::light& light)
    {
        switch (light.type())
        {
        case rendering_engine::light_type::ambient:
            return "ambient";
        case rendering_engine::light_type::directional:
            return "directional";
        case rendering_engine::light_type::point:
            return "point";
        case rendering_engine::light_type::spot:
            return "spot";
        case rendering_engine::light_type::rect:
            return "rect";
        case rendering_engine::light_type::disc:
            return "disc";
        case rendering_engine::light_type::tube:
            return "tube";
        }
        return "unknown";
    }

    [[noreturn]] void no_such_light_field(const rendering_engine::light& light, const char* field)
    {
        raise(std::string{"a "} + light_kind(light) + " light has no " + field);
    }

    bool& cast_shadow_of(rendering_engine::light& light)
    {
        switch (light.type())
        {
        case rendering_engine::light_type::directional:
            return static_cast<rendering_engine::directional_light&>(light).cast_shadow;
        case rendering_engine::light_type::point:
            return static_cast<rendering_engine::point_light&>(light).cast_shadow;
        case rendering_engine::light_type::spot:
            return static_cast<rendering_engine::spot_light&>(light).cast_shadow;
        case rendering_engine::light_type::rect:
            return static_cast<rendering_engine::rect_light&>(light).cast_shadow;
        case rendering_engine::light_type::disc:
            return static_cast<rendering_engine::disc_light&>(light).cast_shadow;
        case rendering_engine::light_type::tube:
            return static_cast<rendering_engine::tube_light&>(light).cast_shadow;
        default:
            no_such_light_field(light, "cast_shadow");
        }
    }

    float& range_of(rendering_engine::light& light)
    {
        switch (light.type())
        {
        case rendering_engine::light_type::point:
            return static_cast<rendering_engine::point_light&>(light).range;
        case rendering_engine::light_type::spot:
            return static_cast<rendering_engine::spot_light&>(light).range;
        case rendering_engine::light_type::rect:
            return static_cast<rendering_engine::rect_light&>(light).range;
        case rendering_engine::light_type::disc:
            return static_cast<rendering_engine::disc_light&>(light).range;
        case rendering_engine::light_type::tube:
            return static_cast<rendering_engine::tube_light&>(light).range;
        default:
            no_such_light_field(light, "range");
        }
    }

    template<typename Light>
    Light& light_of(rendering_engine::light& light, rendering_engine::light_type type, const char* field)
    {
        if (light.type() != type)
        {
            no_such_light_field(light, field);
        }
        return static_cast<Light&>(light);
    }

    float& radius_of(rendering_engine::light& light)
    {
        if (light.type() == rendering_engine::light_type::disc)
        {
            return static_cast<rendering_engine::disc_light&>(light).radius;
        }
        return light_of<rendering_engine::tube_light>(light, rendering_engine::light_type::tube, "radius").radius;
    }

    bool& two_sided_of(rendering_engine::light& light)
    {
        if (light.type() == rendering_engine::light_type::disc)
        {
            return static_cast<rendering_engine::disc_light&>(light).two_sided;
        }
        return light_of<rendering_engine::rect_light>(light, rendering_engine::light_type::rect, "two_sided").two_sided;
    }

    rendering_engine::spot_light& spot_of(rendering_engine::light& light, const char* field)
    {
        if (light.type() != rendering_engine::light_type::spot)
        {
            no_such_light_field(light, field);
        }
        return static_cast<rendering_engine::spot_light&>(light);
    }

    struct decal_ref
    {
        node_ref owner;

        runtime::decal_component& resolve() const
        {
            return component_of<runtime::decal_component>(owner, "decal");
        }

        rendering_engine::decal_settings& settings() const
        {
            return resolve().settings();
        }

        // Loads @p path as the decal's @p which map through the node's
        // scene's asset cache; an error when it does not load.
        void set_map(runtime::decal_component::map which, const std::string& path) const
        {
            runtime::node& target = owner.resolve();
            const runtime::engine_services* services = runtime::services_of(target);
            if (!resolve().set_map(which, path, services != nullptr ? services->assets : nullptr))
            {
                raise("the decal of node '" + label(target) + "' could not load the map '" + path +
                      "' (the log has the reason)");
            }
        }
    };

    struct volume_ref
    {
        node_ref owner;

        runtime::volume_component& resolve() const
        {
            return component_of<runtime::volume_component>(owner, "volume");
        }

        rendering_engine::volume_settings& settings() const
        {
            return resolve().settings();
        }
    };

    struct fluid_ref
    {
        node_ref owner;

        runtime::fluid_component& resolve() const
        {
            return component_of<runtime::fluid_component>(owner, "fluid");
        }

        rendering_engine::fluid_source& source(int index) const
        {
            if (index < 1 || index > static_cast<int>(rendering_engine::max_fluid_sources))
            {
                raise("a fluid's source is numbered 1 to " + std::to_string(rendering_engine::max_fluid_sources) +
                      ", not " + std::to_string(index));
            }
            return resolve().settings().sources[static_cast<std::size_t>(index - 1)];
        }
    };

    struct hair_ref
    {
        node_ref owner;

        runtime::hair_component& resolve() const
        {
            return component_of<runtime::hair_component>(owner, "hair");
        }
    };

    struct terrain_ref
    {
        node_ref owner;

        runtime::terrain_component& resolve() const
        {
            return component_of<runtime::terrain_component>(owner, "terrain");
        }

        // Reads the heightmap (or, with @p splat, the splat map) @p reference
        // names through the node's scene's services; an error when it does
        // not read.
        void set_map(bool splat, const std::string& reference) const
        {
            runtime::node& target = owner.resolve();
            const runtime::engine_services* services = runtime::services_of(target);
            const bool read =
                splat ? resolve().set_splat_map(reference, services) : resolve().set_heightmap(reference, services);
            if (!read)
            {
                raise("the terrain of node '" + label(target) + "' could not read the " +
                      (splat ? "splat map '" : "heightmap '") + reference + "' (the log has the reason)");
            }
        }
    };

    struct foliage_ref
    {
        node_ref owner;

        runtime::foliage_component& resolve() const
        {
            return component_of<runtime::foliage_component>(owner, "foliage");
        }

        // Reads the layer's description (or, with @p plants, its plants)
        // @p reference names through the node's scene's services; an error
        // when it does not read.
        void set_file(bool plants, const std::string& reference) const
        {
            runtime::node& target = owner.resolve();
            const runtime::engine_services* services = runtime::services_of(target);
            const bool read =
                plants ? resolve().set_instances(reference, services) : resolve().set_layer(reference, services);
            if (!read)
            {
                raise("the foliage of node '" + label(target) + "' could not read the " +
                      (plants ? "plants '" : "layer '") + reference + "' (the log has the reason)");
            }
        }

        // The index of the layer's type named @p name; an error when it has
        // none.
        uint32_t type_named(const std::string& name) const
        {
            const std::vector<assets::foliage_layer_type>& types = resolve().layer().types;
            for (std::size_t i = 0; i < types.size(); ++i)
            {
                if (types[i].name == name)
                {
                    return static_cast<uint32_t>(i);
                }
            }
            raise("the foliage of node '" + label(owner.resolve()) + "' has no type '" + name + "'");
        }
    };

    struct water_ref
    {
        node_ref owner;

        runtime::water_component& resolve() const
        {
            return component_of<runtime::water_component>(owner, "water");
        }

        // The wave at the 1-based @p index, an error past the last.
        rendering_engine::gerstner_wave& wave(int index) const
        {
            if (index < 1 || index > static_cast<int>(rendering_engine::water_max_waves))
            {
                raise("the water of node '" + label(owner.resolve()) + "' has waves 1 to " +
                      std::to_string(rendering_engine::water_max_waves) + ", not " + std::to_string(index));
            }
            return resolve().waves[static_cast<std::size_t>(index - 1)];
        }
    };

    struct reflection_probe_ref
    {
        node_ref owner;

        runtime::reflection_probe_component& resolve() const
        {
            return component_of<runtime::reflection_probe_component>(owner, "reflection_probe");
        }
    };

    struct irradiance_volume_ref
    {
        node_ref owner;

        runtime::irradiance_volume_component& resolve() const
        {
            return component_of<runtime::irradiance_volume_component>(owner, "irradiance_volume");
        }
    };

    struct camera_ref
    {
        node_ref owner;

        rendering_engine::camera& resolve() const
        {
            rendering_engine::camera* camera = component_of<runtime::camera_component>(owner, "camera").get();
            if (camera == nullptr)
            {
                raise("node '" + label(owner.resolve()) + "' has an empty camera component");
            }
            return *camera;
        }

        rendering_engine::perspective_camera& perspective(const char* field) const
        {
            auto* camera = dynamic_cast<rendering_engine::perspective_camera*>(&resolve());
            if (camera == nullptr)
            {
                raise(std::string{"only a perspective camera has a "} + field);
            }
            return *camera;
        }
    };

    // A setting of a perspective camera's lens, written through
    // camera::set_lens, which holds it to its range.
    template<typename T>
    auto lens_property(const char* field, T rendering_engine::lens_settings::*member)
    {
        return sol::property([field, member](const camera_ref& self) { return self.perspective(field).lens().*member; },
                             [field, member](const camera_ref& self, T value)
                             {
                                 rendering_engine::perspective_camera& camera = self.perspective(field);
                                 rendering_engine::lens_settings lens = camera.lens();
                                 lens.*member = value;
                                 camera.set_lens(lens);
                             });
    }

    // A lens or film effect of any camera, written through camera::set_lens,
    // which holds it to its range.
    auto film_property(float rendering_engine::lens_settings::*member)
    {
        return sol::property([member](const camera_ref& self) { return self.resolve().lens().*member; },
                             [member](const camera_ref& self, float value)
                             {
                                 rendering_engine::camera& camera = self.resolve();
                                 rendering_engine::lens_settings lens = camera.lens();
                                 lens.*member = value;
                                 camera.set_lens(lens);
                             });
    }

#if ALPHA_WITH_PHYSICS
    struct rigidbody_ref
    {
        node_ref owner;

        runtime::rigidbody_component& resolve() const
        {
            return component_of<runtime::rigidbody_component>(owner, "rigidbody");
        }
    };

    struct buoyancy_ref
    {
        node_ref owner;

        runtime::buoyancy_component& resolve() const
        {
            return component_of<runtime::buoyancy_component>(owner, "buoyancy");
        }
    };

    struct character_controller_ref
    {
        node_ref owner;

        runtime::character_controller_component& resolve() const
        {
            return component_of<runtime::character_controller_component>(owner, "character controller");
        }
    };

    struct joint_ref
    {
        node_ref owner;

        runtime::joint_component& resolve() const
        {
            return component_of<runtime::joint_component>(owner, "joint");
        }
    };

    struct ragdoll_ref
    {
        node_ref owner;

        runtime::ragdoll_component& resolve() const
        {
            return component_of<runtime::ragdoll_component>(owner, "ragdoll");
        }
    };

    struct destructible_ref
    {
        node_ref owner;

        runtime::destructible_component& resolve() const
        {
            return component_of<runtime::destructible_component>(owner, "destructible");
        }
    };

    struct soft_body_ref
    {
        node_ref owner;

        runtime::soft_body_component& resolve() const
        {
            return component_of<runtime::soft_body_component>(owner, "soft_body");
        }
    };

    const char* ground_state_name(runtime::physics::ground_state state)
    {
        switch (state)
        {
        case runtime::physics::ground_state::on_ground:
            return "on_ground";
        case runtime::physics::ground_state::on_steep_ground:
            return "on_steep_ground";
        case runtime::physics::ground_state::not_supported:
            return "not_supported";
        case runtime::physics::ground_state::in_air:
            break;
        }
        return "in_air";
    }
#endif

#if ALPHA_WITH_AUDIO
    struct audio_source_ref
    {
        node_ref owner;

        runtime::audio_source_component& resolve() const
        {
            return component_of<runtime::audio_source_component>(owner, "audio source");
        }
    };

    struct audio_event_ref
    {
        node_ref owner;

        runtime::audio_event_component& resolve() const
        {
            return component_of<runtime::audio_event_component>(owner, "audio event");
        }
    };
#endif

    // A handle of type @p Ref to @p owner's @c C component, or nil when the
    // node has none.
    template<typename C, typename Ref>
    sol::optional<Ref> component_ref(const node_ref& owner)
    {
        if (!owner.resolve().has_component<C>())
        {
            return sol::nullopt;
        }
        return Ref{owner};
    }

    void bind_light(sol::table& types)
    {
        sol::usertype<light_ref> type = types.new_usertype<light_ref>("light", sol::no_constructor);
        type["kind"] =
            sol::readonly_property([](const light_ref& self) { return std::string{light_kind(self.resolve())}; });
        type["color"] =
            sol::property([](const light_ref& self) { return self.resolve().color; },
                          [](const light_ref& self, const math::vec3& color) { self.resolve().color = color; });
        type["intensity"] =
            sol::property([](const light_ref& self) { return self.resolve().intensity; },
                          [](const light_ref& self, float intensity) { self.resolve().intensity = intensity; });
        type["cast_shadow"] =
            sol::property([](const light_ref& self) { return cast_shadow_of(self.resolve()); },
                          [](const light_ref& self, bool cast) { cast_shadow_of(self.resolve()) = cast; });
        type["range"] = sol::property([](const light_ref& self) { return range_of(self.resolve()); },
                                      [](const light_ref& self, float range) { range_of(self.resolve()) = range; });
        type["inner_angle"] = sol::property(
            [](const light_ref& self) { return spot_of(self.resolve(), "inner_angle").inner_angle; },
            [](const light_ref& self, float angle) { spot_of(self.resolve(), "inner_angle").inner_angle = angle; });
        type["outer_angle"] = sol::property(
            [](const light_ref& self) { return spot_of(self.resolve(), "outer_angle").outer_angle; },
            [](const light_ref& self, float angle) { spot_of(self.resolve(), "outer_angle").outer_angle = angle; });
        constexpr auto rect = rendering_engine::light_type::rect;
        constexpr auto tube = rendering_engine::light_type::tube;
        type["width"] =
            sol::property([](const light_ref& self)
                          { return light_of<rendering_engine::rect_light>(self.resolve(), rect, "width").width; },
                          [](const light_ref& self, float width)
                          { light_of<rendering_engine::rect_light>(self.resolve(), rect, "width").width = width; });
        type["height"] =
            sol::property([](const light_ref& self)
                          { return light_of<rendering_engine::rect_light>(self.resolve(), rect, "height").height; },
                          [](const light_ref& self, float height)
                          { light_of<rendering_engine::rect_light>(self.resolve(), rect, "height").height = height; });
        type["radius"] = sol::property([](const light_ref& self) { return radius_of(self.resolve()); },
                                       [](const light_ref& self, float radius) { radius_of(self.resolve()) = radius; });
        type["length"] =
            sol::property([](const light_ref& self)
                          { return light_of<rendering_engine::tube_light>(self.resolve(), tube, "length").length; },
                          [](const light_ref& self, float length)
                          { light_of<rendering_engine::tube_light>(self.resolve(), tube, "length").length = length; });
        type["two_sided"] =
            sol::property([](const light_ref& self) { return two_sided_of(self.resolve()); },
                          [](const light_ref& self, bool two_sided) { two_sided_of(self.resolve()) = two_sided; });
        // A point or spot light's IES profile, by the path it was loaded
        // from; assigning one loads it, and "" clears it.
        type["ies_profile"] =
            sol::property([](const light_ref& self) { return self.component().ies_profile_path(); },
                          [](const light_ref& self, const std::string& path) { self.set_ies_profile(path); });
        // A spot, point or directional light's light function, by the path
        // of its graph, and a directional light's tile size in metres.
        type["light_function"] =
            sol::property([](const light_ref& self) { return self.component().light_function_path(); },
                          [](const light_ref& self, const std::string& path) { self.set_light_function(path); });
        type["light_function_size"] =
            sol::property([](const light_ref& self) { return self.component().light_function_size(); },
                          [](const light_ref& self, float size) { self.component().set_light_function_size(size); });
    }

    void bind_hair(sol::table& types)
    {
        sol::usertype<hair_ref> type = types.new_usertype<hair_ref>("hair", sol::no_constructor);
        type["play"] = [](const hair_ref& self) { self.resolve().play(); };
        type["pause"] = [](const hair_ref& self) { self.resolve().pause(); };
        type["reset"] = [](const hair_ref& self) { self.resolve().reset(); };
        type["playing"] = sol::property([](const hair_ref& self) { return self.resolve().playing(); },
                                        [](const hair_ref& self, bool value) { self.resolve().set_playing(value); });
        type["steps"] =
            sol::property([](const hair_ref& self) { return static_cast<double>(self.resolve().steps_run()); });
        type["strands"] = sol::property(
            [](const hair_ref& self)
            {
                const auto& strands = self.resolve().strands();
                return strands != nullptr ? static_cast<double>(strands->strands.render.count()) : 0.0;
            });
        type["guides"] = sol::property(
            [](const hair_ref& self)
            {
                const auto& strands = self.resolve().strands();
                return strands != nullptr ? static_cast<double>(strands->strands.guides.count()) : 0.0;
            });
        type["enabled"] = sol::property([](const hair_ref& self) { return self.resolve().enabled; },
                                        [](const hair_ref& self, bool value) { self.resolve().enabled = value; });
        type["wind"] =
            sol::property([](const hair_ref& self) { return self.resolve().wind; },
                          [](const hair_ref& self, const math::vec3& value) { self.resolve().wind = value; });
        type["gravity"] =
            sol::property([](const hair_ref& self) { return self.resolve().gravity; },
                          [](const hair_ref& self, const math::vec3& value) { self.resolve().gravity = value; });
        type["color"] =
            sol::property([](const hair_ref& self) { return self.resolve().color; },
                          [](const hair_ref& self, const math::vec3& value) { self.resolve().color = value; });
        type["roughness"] = sol::property([](const hair_ref& self) { return self.resolve().roughness; },
                                          [](const hair_ref& self, float value) { self.resolve().roughness = value; });
        type["damping"] = sol::property([](const hair_ref& self) { return self.resolve().damping; },
                                        [](const hair_ref& self, float value) { self.resolve().damping = value; });
        type["root_stiffness"] =
            sol::property([](const hair_ref& self) { return self.resolve().root_stiffness; },
                          [](const hair_ref& self, float value) { self.resolve().root_stiffness = value; });
        type["tip_stiffness"] =
            sol::property([](const hair_ref& self) { return self.resolve().tip_stiffness; },
                          [](const hair_ref& self, float value) { self.resolve().tip_stiffness = value; });
    }

    void bind_fluid(sol::table& types)
    {
        sol::usertype<fluid_ref> type = types.new_usertype<fluid_ref>("fluid", sol::no_constructor);
        type["play"] = [](const fluid_ref& self) { self.resolve().play(); };
        type["pause"] = [](const fluid_ref& self) { self.resolve().pause(); };
        type["reset"] = [](const fluid_ref& self) { self.resolve().reset(); };
        type["playing"] = sol::property([](const fluid_ref& self) { return self.resolve().playing(); },
                                        [](const fluid_ref& self, bool value) { self.resolve().set_playing(value); });
        type["steps"] =
            sol::property([](const fluid_ref& self) { return static_cast<double>(self.resolve().steps_run()); });
        type["enabled"] = sol::property([](const fluid_ref& self) { return self.resolve().enabled; },
                                        [](const fluid_ref& self, bool value) { self.resolve().enabled = value; });
        type["density_scale"] =
            sol::property([](const fluid_ref& self) { return self.resolve().look().density_scale; },
                          [](const fluid_ref& self, float value) { self.resolve().look().density_scale = value; });
        type["albedo"] =
            sol::property([](const fluid_ref& self) { return self.resolve().look().albedo; },
                          [](const fluid_ref& self, const math::vec3& value) { self.resolve().look().albedo = value; });
        type["emission_strength"] =
            sol::property([](const fluid_ref& self) { return self.resolve().look().emission_strength; },
                          [](const fluid_ref& self, float value) { self.resolve().look().emission_strength = value; });
        type["buoyancy"] =
            sol::property([](const fluid_ref& self) { return self.resolve().settings().buoyancy; },
                          [](const fluid_ref& self, float value) { self.resolve().settings().buoyancy = value; });
        type["vorticity"] =
            sol::property([](const fluid_ref& self) { return self.resolve().settings().vorticity; },
                          [](const fluid_ref& self, float value) { self.resolve().settings().vorticity = value; });
        type["cooling"] =
            sol::property([](const fluid_ref& self) { return self.resolve().settings().cooling; },
                          [](const fluid_ref& self, float value) { self.resolve().settings().cooling = value; });
        type["source_rates"] = [](const fluid_ref& self, int index)
        {
            const rendering_engine::fluid_source& source = self.source(index);
            return std::make_tuple(source.density_rate, source.temperature_rate);
        };
        type["set_source_rates"] = [](const fluid_ref& self, int index, float density_rate, float temperature_rate)
        {
            rendering_engine::fluid_source& source = self.source(index);
            source.density_rate = density_rate;
            source.temperature_rate = temperature_rate;
        };
    }

    void bind_volume(sol::table& types)
    {
        sol::usertype<volume_ref> type = types.new_usertype<volume_ref>("volume", sol::no_constructor);
        type["volume"] = sol::property([](const volume_ref& self) { return self.resolve().volume_path(); },
                                       [](const volume_ref& self, const std::string& path)
                                       {
                                           if (!self.resolve().set_volume(path))
                                           {
                                               raise("the volume of node '" + label(self.owner.resolve()) +
                                                     "' could not load '" + path + "' (the log has the reason)");
                                           }
                                       });
        type["density_scale"] =
            sol::property([](const volume_ref& self) { return self.settings().density_scale; },
                          [](const volume_ref& self, float value) { self.settings().density_scale = value; });
        type["albedo"] =
            sol::property([](const volume_ref& self) { return self.settings().albedo; },
                          [](const volume_ref& self, const math::vec3& value) { self.settings().albedo = value; });
        type["emission_strength"] =
            sol::property([](const volume_ref& self) { return self.settings().emission_strength; },
                          [](const volume_ref& self, float value) { self.settings().emission_strength = value; });
        type["temperature_scale"] =
            sol::property([](const volume_ref& self) { return self.settings().temperature_scale; },
                          [](const volume_ref& self, float value) { self.settings().temperature_scale = value; });
        type["temperature_offset"] =
            sol::property([](const volume_ref& self) { return self.settings().temperature_offset; },
                          [](const volume_ref& self, float value) { self.settings().temperature_offset = value; });
        type["enabled"] = sol::property([](const volume_ref& self) { return self.settings().enabled; },
                                        [](const volume_ref& self, bool value) { self.settings().enabled = value; });
    }

    void bind_decal(sol::table& types)
    {
        using map = runtime::decal_component::map;
        sol::usertype<decal_ref> type = types.new_usertype<decal_ref>("decal", sol::no_constructor);
        type["size"] =
            sol::property([](const decal_ref& self) { return self.settings().size; },
                          [](const decal_ref& self, const math::vec3& size) { self.settings().size = size; });
        type["color"] =
            sol::property([](const decal_ref& self) { return self.settings().color; },
                          [](const decal_ref& self, const math::vec4& color) { self.settings().color = color; });
        type["albedo_strength"] =
            sol::property([](const decal_ref& self) { return self.settings().albedo_strength; },
                          [](const decal_ref& self, float value) { self.settings().albedo_strength = value; });
        type["normal_strength"] =
            sol::property([](const decal_ref& self) { return self.settings().normal_strength; },
                          [](const decal_ref& self, float value) { self.settings().normal_strength = value; });
        type["surface_strength"] =
            sol::property([](const decal_ref& self) { return self.settings().surface_strength; },
                          [](const decal_ref& self, float value) { self.settings().surface_strength = value; });
        type["roughness"] =
            sol::property([](const decal_ref& self) { return self.settings().roughness; },
                          [](const decal_ref& self, float value) { self.settings().roughness = value; });
        type["metalness"] =
            sol::property([](const decal_ref& self) { return self.settings().metalness; },
                          [](const decal_ref& self, float value) { self.settings().metalness = value; });
        type["sort_order"] =
            sol::property([](const decal_ref& self) { return self.settings().sort_order; },
                          [](const decal_ref& self, int32_t value) { self.settings().sort_order = value; });
        type["angle_fade_start"] =
            sol::property([](const decal_ref& self) { return self.settings().angle_fade_start; },
                          [](const decal_ref& self, float value) { self.settings().angle_fade_start = value; });
        type["angle_fade_end"] =
            sol::property([](const decal_ref& self) { return self.settings().angle_fade_end; },
                          [](const decal_ref& self, float value) { self.settings().angle_fade_end = value; });
        type["fade_distance_start"] =
            sol::property([](const decal_ref& self) { return self.settings().fade_distance_start; },
                          [](const decal_ref& self, float value) { self.settings().fade_distance_start = value; });
        type["fade_distance_end"] =
            sol::property([](const decal_ref& self) { return self.settings().fade_distance_end; },
                          [](const decal_ref& self, float value) { self.settings().fade_distance_end = value; });
        type["enabled"] = sol::property([](const decal_ref& self) { return self.settings().enabled; },
                                        [](const decal_ref& self, bool value) { self.settings().enabled = value; });
        // The maps, by the path they were loaded from; assigning one loads it
        // through the scene's asset cache, and "" clears it.
        type["albedo_map"] =
            sol::property([](const decal_ref& self) { return self.resolve().map_path(map::albedo); },
                          [](const decal_ref& self, const std::string& path) { self.set_map(map::albedo, path); });
        type["normal_map"] =
            sol::property([](const decal_ref& self) { return self.resolve().map_path(map::normal); },
                          [](const decal_ref& self, const std::string& path) { self.set_map(map::normal, path); });
        type["surface_map"] =
            sol::property([](const decal_ref& self) { return self.resolve().map_path(map::surface); },
                          [](const decal_ref& self, const std::string& path) { self.set_map(map::surface, path); });
    }

    void bind_camera(sol::table& types)
    {
        sol::usertype<camera_ref> type = types.new_usertype<camera_ref>("camera", sol::no_constructor);
        type["priority"] =
            sol::property([](const camera_ref& self) { return self.resolve().get_priority(); },
                          [](const camera_ref& self, int priority) { self.resolve().set_priority(priority); });
        type["main"] = sol::property([](const camera_ref& self) { return self.resolve().is_main(); },
                                     [](const camera_ref& self, bool main) { self.resolve().set_main(main); });
        type["field_of_view"] = sol::property(
            [](const camera_ref& self) { return self.perspective("field_of_view").get_field_of_view(); },
            [](const camera_ref& self, float value) { self.perspective("field_of_view").set_field_of_view(value); });
        type["near_clip"] = sol::property(
            [](const camera_ref& self) { return self.perspective("near_clip").get_near_clip(); },
            [](const camera_ref& self, float value) { self.perspective("near_clip").set_near_clip(value); });
        type["far_clip"] = sol::property(
            [](const camera_ref& self) { return self.perspective("far_clip").get_far_clip(); },
            [](const camera_ref& self, float value) { self.perspective("far_clip").set_far_clip(value); });
        type["infinite_far"] = sol::property(
            [](const camera_ref& self) { return self.perspective("infinite_far").has_infinite_far(); },
            [](const camera_ref& self, bool value) { self.perspective("infinite_far").set_infinite_far(value); });
        // The lens (rendering_engine::lens_settings), whose depth of field
        // the renderer draws while depth_of_field is on.
        using lens = rendering_engine::lens_settings;
        type["depth_of_field"] = lens_property("depth_of_field", &lens::depth_of_field);
        type["focus_distance"] = lens_property("focus_distance", &lens::focus_distance);
        type["aperture"] = lens_property("aperture", &lens::aperture);
        type["focal_length"] = lens_property("focal_length", &lens::focal_length);
        type["blade_count"] = lens_property("blade_count", &lens::blade_count);
        type["blade_rotation"] = lens_property("blade_rotation", &lens::blade_rotation);
        // The lens and film effects, which a camera of either projection
        // has (see rendering_engine::lens_flare_active and
        // rendering_engine::film_effects_active).
        type["lens_flare"] = film_property(&lens::lens_flare);
        type["chromatic_aberration"] = film_property(&lens::chromatic_aberration);
        type["vignette"] = film_property(&lens::vignette);
        type["film_grain"] = film_property(&lens::film_grain);
        type["sharpen"] = film_property(&lens::sharpen);
        type["enabled"] =
            sol::property([](const camera_ref& self) { return self.resolve().is_enabled(); },
                          [](const camera_ref& self, bool enabled) { self.resolve().set_enabled(enabled); });
        // The part of its target the camera draws: x, y, width and height as fractions of the target.
        type["viewport"] = sol::property(
            [](const camera_ref& self)
            {
                const rendering_engine::camera_viewport& viewport = self.resolve().viewport();
                return math::vec4{viewport.x, viewport.y, viewport.width, viewport.height};
            },
            [](const camera_ref& self, const math::vec4& viewport) {
                self.resolve().set_viewport(
                    rendering_engine::camera_viewport{viewport.x, viewport.y, viewport.z, viewport.w});
            });
        // What the camera renders into: a render texture, or nil for the window.
        type["target"] = sol::property(
            [](const camera_ref& self) -> sol::optional<render_texture_handle>
            {
                const std::shared_ptr<rendering_engine::render_texture>& target = self.resolve().target();
                if (target == nullptr)
                {
                    return sol::nullopt;
                }
                return render_texture_handle{target};
            },
            [](const camera_ref& self, const sol::object& target)
            {
                if (target.get_type() == sol::type::lua_nil)
                {
                    self.resolve().set_target(nullptr);
                    return;
                }
                if (!target.is<render_texture_handle>())
                {
                    raise("a camera's target is a render texture (render.create_texture), or nil for the window");
                }
                self.resolve().set_target(target.as<const render_texture_handle&>().texture);
            });
        // A camera cut (runtime::camera_component::cut): the next frame
        // blends in nothing from before it.
        type["cut"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const camera_ref& self) { component_of<runtime::camera_component>(self.owner, "camera").cut(); });
    }

    void bind_reflection_probe(sol::table& types)
    {
        using probe = runtime::reflection_probe_component;
        sol::usertype<reflection_probe_ref> type =
            types.new_usertype<reflection_probe_ref>("reflection_probe", sol::no_constructor);
        type["size"] = sol::property([](const reflection_probe_ref& self) { return self.resolve().size(); },
                                     [](const reflection_probe_ref& self, const math::vec3& size)
                                     { self.resolve().set_size(size); });
        type["blend_distance"] = sol::property(
            [](const reflection_probe_ref& self) { return self.resolve().blend_distance(); },
            [](const reflection_probe_ref& self, float value) { self.resolve().set_blend_distance(value); });
        type["intensity"] =
            sol::property([](const reflection_probe_ref& self) { return self.resolve().intensity(); },
                          [](const reflection_probe_ref& self, float value) { self.resolve().set_intensity(value); });
        type["priority"] =
            sol::property([](const reflection_probe_ref& self) { return self.resolve().priority(); },
                          [](const reflection_probe_ref& self, int value) { self.resolve().set_priority(value); });
        // The baked capture's path, or "" for a probe captured at run time;
        // assigning a path loads it, an error when it does not load.
        type["baked_capture"] = sol::property(
            [](const reflection_probe_ref& self)
            {
                const probe& component = self.resolve();
                return component.baked_capture() != nullptr ? component.baked_capture()->path : std::string{};
            },
            [](const reflection_probe_ref& self, const std::string& path)
            {
                if (path.empty())
                {
                    self.resolve().set_baked_capture(nullptr);
                    return;
                }
                runtime::node& target = self.owner.resolve();
                std::shared_ptr<const runtime::reflection_capture_asset> capture =
                    runtime::load_reflection_capture(path, runtime::services_of(target));
                if (capture == nullptr)
                {
                    raise("the reflection probe of node '" + label(target) + "' could not load the capture '" + path +
                          "' (the log has the reason)");
                }
                self.resolve().set_baked_capture(std::move(capture));
            });
        // Has the probe captured again (runtime::reflection_probe_component::capture).
        type["capture"] = runtime::scripting::function_member(
            type.lua_state(), [](const reflection_probe_ref& self) { self.resolve().capture(); });
        // Writes the probe's current capture to a .probe.ktx2 file: true, or
        // false and the reason (before the probe is first captured, say).
        type["save_capture"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const reflection_probe_ref& self,
               const std::string& path) -> std::tuple<bool, sol::optional<std::string>>
            {
                std::string error;
                if (self.resolve().save_capture(self.owner.resolve(), path, error))
                {
                    return {true, sol::nullopt};
                }
                return {false, error};
            });
    }

    void bind_terrain(sol::table& types)
    {
        sol::usertype<terrain_ref> type = types.new_usertype<terrain_ref>("terrain", sol::no_constructor);
        type["size"] = sol::property([](const terrain_ref& self) { return self.resolve().size; },
                                     [](const terrain_ref& self, float value) { self.resolve().size = value; });
        type["height_scale"] =
            sol::property([](const terrain_ref& self) { return self.resolve().height_scale; },
                          [](const terrain_ref& self, float value) { self.resolve().height_scale = value; });
        type["lod_distance"] =
            sol::property([](const terrain_ref& self) { return self.resolve().lod_distance; },
                          [](const terrain_ref& self, float value) { self.resolve().lod_distance = value; });
        type["casts_shadow"] =
            sol::property([](const terrain_ref& self) { return self.resolve().casts_shadow; },
                          [](const terrain_ref& self, bool value) { self.resolve().casts_shadow = value; });
        // The maps, by the reference they were read from; assigning one
        // reads it, and "" clears it.
        type["heightmap"] = sol::property([](const terrain_ref& self) { return self.resolve().heightmap_reference(); },
                                          [](const terrain_ref& self, const std::string& reference)
                                          { self.set_map(false, reference); });
        type["splat_map"] =
            sol::property([](const terrain_ref& self) { return self.resolve().splat_map_reference(); },
                          [](const terrain_ref& self, const std::string& reference) { self.set_map(true, reference); });
        type["resolution"] =
            sol::readonly_property([](const terrain_ref& self) { return self.resolve().heightmap().resolution; });
        type["has_holes"] = sol::readonly_property([](const terrain_ref& self) { return self.resolve().has_holes(); });
        type["tile_count"] =
            sol::readonly_property([](const terrain_ref& self) { return self.resolve().tile_count(); });
        // The surface's height in the world under the world point (x, y), or
        // nil off the terrain or in a hole.
        type["height_at"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const terrain_ref& self, float x, float y) -> sol::optional<float>
            {
                const std::optional<float> height = self.resolve().height_at(self.owner.resolve(), x, y);
                return height.has_value() ? sol::optional<float>{*height} : sol::nullopt;
            });
        type["normal_at"] =
            runtime::scripting::function_member(type.lua_state(),
                                                [](const terrain_ref& self, float x, float y)
                                                { return self.resolve().normal_at(self.owner.resolve(), x, y); });
    }

    void bind_foliage(sol::table& types)
    {
        sol::usertype<foliage_ref> type = types.new_usertype<foliage_ref>("foliage", sol::no_constructor);
        // The description and the plants, by the reference each was read
        // from; assigning one reads it, and "" clears it (the plants then
        // scattered by the description's rules again).
        type["layer"] = sol::property([](const foliage_ref& self) { return self.resolve().layer_reference(); },
                                      [](const foliage_ref& self, const std::string& reference)
                                      { self.set_file(false, reference); });
        type["instances"] = sol::property([](const foliage_ref& self) { return self.resolve().instances_reference(); },
                                          [](const foliage_ref& self, const std::string& reference)
                                          { self.set_file(true, reference); });
        type["instance_count"] =
            sol::readonly_property([](const foliage_ref& self) { return self.resolve().instances().size(); });
        type["wind_direction"] = sol::property([](const foliage_ref& self) { return self.resolve().wind.direction; },
                                               [](const foliage_ref& self, const math::vec2& value)
                                               { self.resolve().wind.direction = value; });
        type["wind_strength"] =
            sol::property([](const foliage_ref& self) { return self.resolve().wind.strength; },
                          [](const foliage_ref& self, float value) { self.resolve().wind.strength = value; });
        type["wind_frequency"] =
            sol::property([](const foliage_ref& self) { return self.resolve().wind.frequency; },
                          [](const foliage_ref& self, float value) { self.resolve().wind.frequency = value; });
        // Scatters the description's rules again, over the node's terrain
        // or the description's area, and returns how many plants it placed.
        type["scatter"] = runtime::scripting::function_member(
            type.lua_state(), [](const foliage_ref& self) { return self.resolve().scatter(self.owner.resolve()); });
        // Paints plants of the type named @p name over the disc of @p radius
        // around (@p x, @p y) of the node's space, and returns how many it
        // placed; erases the plants within a disc, of the type named
        // @p name alone when given, and returns how many it removed.
        type["paint"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const foliage_ref& self, float x, float y, float radius, const std::string& name)
            { return self.resolve().paint(self.owner.resolve(), math::vec2{x, y}, radius, self.type_named(name)); });
        type["erase"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const foliage_ref& self, float x, float y, float radius, sol::optional<std::string> name)
            {
                const std::optional<uint32_t> only =
                    name.has_value() ? std::optional<uint32_t>{self.type_named(*name)} : std::nullopt;
                return self.resolve().erase(math::vec2{x, y}, radius, only);
            });
        // Writes the plants to the file they are saved by; an error when it
        // cannot.
        type["save"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const foliage_ref& self)
            {
                runtime::node& target = self.owner.resolve();
                std::string error;
                if (!self.resolve().save(runtime::services_of(target), &error))
                {
                    raise("the foliage of node '" + label(target) + "' could not be saved: " + error);
                }
            });
        // What the last frame drew: the plants, the cells drawn and culled
        // by distance and their plants, and the draws.
        type["stats"] =
            runtime::scripting::function_member(type.lua_state(),
                                                [](const foliage_ref& self, sol::this_state state)
                                                {
                                                    const rendering_engine::foliage_draw_stats& drawn =
                                                        self.resolve().stats();
                                                    sol::state_view lua{state};
                                                    sol::table stats = lua.create_table();
                                                    stats["instances"] = drawn.instances;
                                                    stats["cells_drawn"] = drawn.selection.cells_drawn;
                                                    stats["cells_culled"] = drawn.selection.cells_culled;
                                                    stats["instances_drawn"] = drawn.selection.instances_drawn;
                                                    stats["instances_culled"] = drawn.selection.instances_culled;
                                                    stats["draws"] = drawn.draws;
                                                    return stats;
                                                });
    }

    void bind_water(sol::table& types)
    {
        using rendering_engine::water_body;
        sol::usertype<water_ref> type = types.new_usertype<water_ref>("water", sol::no_constructor);
        // "lake" or "ocean".
        type["body"] =
            sol::property([](const water_ref& self)
                          { return std::string{self.resolve().body == water_body::ocean ? "ocean" : "lake"}; },
                          [](const water_ref& self, const std::string& value)
                          {
                              if (value != "lake" && value != "ocean")
                              {
                                  raise("a water body is \"lake\" or \"ocean\", not \"" + value + "\"");
                              }
                              self.resolve().body = value == "ocean" ? water_body::ocean : water_body::lake;
                          });
        type["size"] =
            sol::property([](const water_ref& self) { return self.resolve().size; },
                          [](const water_ref& self, const math::vec2& value) { self.resolve().size = value; });
        type["cell_size"] = sol::property([](const water_ref& self) { return self.resolve().cell_size; },
                                          [](const water_ref& self, float value) { self.resolve().cell_size = value; });
        type["color"] =
            sol::property([](const water_ref& self) { return self.resolve().look.body; },
                          [](const water_ref& self, const math::vec4& value) { self.resolve().look.body = value; });
        type["roughness"] =
            sol::property([](const water_ref& self) { return self.resolve().look.roughness; },
                          [](const water_ref& self, float value) { self.resolve().look.roughness = value; });
        type["absorption"] = sol::property([](const water_ref& self) { return self.resolve().look.absorption; },
                                           [](const water_ref& self, const math::vec3& value)
                                           { self.resolve().look.absorption = value; });
        type["refraction"] =
            sol::property([](const water_ref& self) { return self.resolve().look.refraction; },
                          [](const water_ref& self, float value) { self.resolve().look.refraction = value; });
        type["foam_width"] =
            sol::property([](const water_ref& self) { return self.resolve().look.foam_width; },
                          [](const water_ref& self, float value) { self.resolve().look.foam_width = value; });
        type["foam_strength"] =
            sol::property([](const water_ref& self) { return self.resolve().look.foam_strength; },
                          [](const water_ref& self, float value) { self.resolve().look.foam_strength = value; });
        type["density"] = sol::property([](const water_ref& self) { return self.resolve().density; },
                                        [](const water_ref& self, float value) { self.resolve().density = value; });
        // The 1-based wave's direction (degrees), wavelength, amplitude and
        // steepness, and setting them.
        type["wave"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const water_ref& self, int index)
            {
                const rendering_engine::gerstner_wave& wave = self.wave(index);
                return std::make_tuple(wave.direction, wave.wavelength, wave.amplitude, wave.steepness);
            });
        type["set_wave"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const water_ref& self, int index, float direction, float wavelength, float amplitude, float steepness)
            { self.wave(index) = rendering_engine::gerstner_wave{direction, wavelength, amplitude, steepness}; });
        // The surface's height in the world over the world point (x, y) at
        // the simulation's clock, or nil off a lake.
        type["height_at"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const water_ref& self, double x, double y) -> sol::optional<float>
            {
                const std::optional<float> height = self.resolve().height_at(self.owner.resolve(), x, y);
                return height.has_value() ? sol::optional<float>{*height} : sol::nullopt;
            });
        // The surface's unit normal there, or nil off a lake.
        type["normal_at"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const water_ref& self, double x, double y) -> sol::optional<math::vec3>
            {
                const std::optional<rendering_engine::water_surface_sample> sample =
                    self.resolve().surface_at(self.owner.resolve(), x, y);
                return sample.has_value() ? sol::optional<math::vec3>{sample->normal} : sol::nullopt;
            });
    }

    void bind_irradiance_volume(sol::table& types)
    {
        sol::usertype<irradiance_volume_ref> type =
            types.new_usertype<irradiance_volume_ref>("irradiance_volume", sol::no_constructor);
        type["size"] = sol::property([](const irradiance_volume_ref& self) { return self.resolve().size(); },
                                     [](const irradiance_volume_ref& self, const math::vec3& size)
                                     { self.resolve().set_size(size); });
        type["spacing"] =
            sol::property([](const irradiance_volume_ref& self) { return self.resolve().spacing(); },
                          [](const irradiance_volume_ref& self, float value) { self.resolve().set_spacing(value); });
        type["dynamic"] =
            sol::property([](const irradiance_volume_ref& self) { return self.resolve().dynamic(); },
                          [](const irradiance_volume_ref& self, bool value) { self.resolve().set_dynamic(value); });
        // The baked volume's path, or "" before it is baked; assigning a
        // path loads it, an error when it does not load.
        type["baked"] = sol::property(
            [](const irradiance_volume_ref& self)
            {
                const runtime::irradiance_volume_component& component = self.resolve();
                return component.baked() != nullptr ? component.baked()->path : std::string{};
            },
            [](const irradiance_volume_ref& self, const std::string& path)
            {
                if (path.empty())
                {
                    self.resolve().set_baked(nullptr);
                    return;
                }
                runtime::node& target = self.owner.resolve();
                std::shared_ptr<const runtime::irradiance_volume_asset> baked =
                    runtime::load_irradiance_volume(path, runtime::services_of(target));
                if (baked == nullptr)
                {
                    raise("the irradiance volume of node '" + label(target) + "' could not load '" + path +
                          "' (the log has the reason)");
                }
                self.resolve().set_baked(std::move(baked));
            });
    }

#if ALPHA_WITH_PHYSICS
    void bind_buoyancy(sol::table& types)
    {
        sol::usertype<buoyancy_ref> type = types.new_usertype<buoyancy_ref>("buoyancy", sol::no_constructor);
        type["size"] =
            sol::property([](const buoyancy_ref& self) { return self.resolve().size; },
                          [](const buoyancy_ref& self, const math::vec3& value) { self.resolve().size = value; });
        type["center"] =
            sol::property([](const buoyancy_ref& self) { return self.resolve().center; },
                          [](const buoyancy_ref& self, const math::vec3& value) { self.resolve().center = value; });
        type["drag"] = sol::property([](const buoyancy_ref& self) { return self.resolve().drag; },
                                     [](const buoyancy_ref& self, float value) { self.resolve().drag = value; });
        type["submerged"] = sol::readonly_property([](const buoyancy_ref& self) { return self.resolve().submerged(); });
    }

    void bind_rigidbody(sol::table& types)
    {
        sol::usertype<rigidbody_ref> type = types.new_usertype<rigidbody_ref>("rigidbody", sol::no_constructor);
        type["mass"] = sol::property([](const rigidbody_ref& self) { return self.resolve().mass(); },
                                     [](const rigidbody_ref& self, float mass) { self.resolve().set_mass(mass); });
        type["linear_velocity"] =
            sol::property([](const rigidbody_ref& self) { return self.resolve().linear_velocity(); },
                          [](const rigidbody_ref& self, const math::vec3& velocity)
                          { self.resolve().set_linear_velocity(velocity); });
        type["angular_velocity"] =
            sol::property([](const rigidbody_ref& self) { return self.resolve().angular_velocity(); },
                          [](const rigidbody_ref& self, const math::vec3& velocity)
                          { self.resolve().set_angular_velocity(velocity); });
        type["sleeping"] =
            sol::readonly_property([](const rigidbody_ref& self) { return self.resolve().is_sleeping(); });
        type["add_force"] = runtime::scripting::function_member(type.lua_state(),
                                                                [](const rigidbody_ref& self, const math::vec3& force)
                                                                { self.resolve().add_force(force); });
        type["add_force_at"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const rigidbody_ref& self, const math::vec3& force, const math::dvec3& point)
            { self.resolve().add_force_at(force, point); });
        type["add_torque"] = runtime::scripting::function_member(type.lua_state(),
                                                                 [](const rigidbody_ref& self, const math::vec3& torque)
                                                                 { self.resolve().add_torque(torque); });
        type["add_impulse"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const rigidbody_ref& self, const math::vec3& impulse) { self.resolve().add_impulse(impulse); });
        type["add_impulse_at"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const rigidbody_ref& self, const math::vec3& impulse, const math::dvec3& point)
            { self.resolve().add_impulse_at(impulse, point); });
        type["add_angular_impulse"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const rigidbody_ref& self, const math::vec3& impulse) { self.resolve().add_angular_impulse(impulse); });
        type["wake_up"] = runtime::scripting::function_member(
            type.lua_state(), [](const rigidbody_ref& self) { self.resolve().wake_up(); });
    }

    // A float setting of the character controller as a read-write property.
    template<typename Get, typename Set>
    auto character_setting(Get get, Set set)
    {
        return sol::property([get](const character_controller_ref& self) { return (self.resolve().*get)(); },
                             [set](const character_controller_ref& self, float value)
                             { (self.resolve().*set)(value); });
    }

    constexpr std::array<std::pair<const char*, runtime::physics::joint_type>, 6> k_joint_types{{
        {"fixed", runtime::physics::joint_type::fixed},
        {"hinge", runtime::physics::joint_type::hinge},
        {"slider", runtime::physics::joint_type::slider},
        {"distance", runtime::physics::joint_type::distance},
        {"cone", runtime::physics::joint_type::cone},
        {"six_dof", runtime::physics::joint_type::six_dof},
    }};

    constexpr std::array<std::pair<const char*, runtime::physics::motor_mode>, 3> k_motor_modes{{
        {"off", runtime::physics::motor_mode::off},
        {"velocity", runtime::physics::motor_mode::velocity},
        {"position", runtime::physics::motor_mode::position},
    }};

    constexpr std::array<std::pair<const char*, runtime::physics::ragdoll_mode>, 3> k_ragdoll_modes{{
        {"kinematic", runtime::physics::ragdoll_mode::kinematic},
        {"simulated", runtime::physics::ragdoll_mode::simulated},
        {"powered", runtime::physics::ragdoll_mode::powered},
    }};

    // The name of @p value in @p names, or of its first entry.
    template<typename E, std::size_t N>
    std::string name_of(const std::array<std::pair<const char*, E>, N>& names, E value)
    {
        for (const auto& [name, entry] : names)
        {
            if (entry == value)
            {
                return name;
            }
        }
        return names[0].first;
    }

    // The value named @p name in @p names; an error naming @p what otherwise.
    template<typename E, std::size_t N>
    E value_of(const std::array<std::pair<const char*, E>, N>& names, const std::string& name, const char* what)
    {
        for (const auto& [entry_name, entry] : names)
        {
            if (name == entry_name)
            {
                return entry;
            }
        }
        raise(std::string{"unknown "} + what + " '" + name + "'");
    }

    // A field of the joint's settings as a read-write property.
    template<typename V>
    auto joint_setting(V runtime::physics::joint_settings::*member)
    {
        return sol::property([member](const joint_ref& self) { return self.resolve().settings().*member; },
                             [member](const joint_ref& self, const V& value)
                             {
                                 runtime::joint_component& joint = self.resolve();
                                 runtime::physics::joint_settings settings = joint.settings();
                                 settings.*member = value;
                                 joint.set_settings(settings);
                             });
    }

    void bind_joint(sol::table& types)
    {
        using runtime::physics::joint_settings;
        sol::usertype<joint_ref> type = types.new_usertype<joint_ref>("joint", sol::no_constructor);
        type["type"] =
            sol::property([](const joint_ref& self) { return name_of(k_joint_types, self.resolve().type()); },
                          [](const joint_ref& self, const std::string& name)
                          { self.resolve().set_type(value_of(k_joint_types, name, "joint type")); });
        type["connected"] = sol::property(
            [](const joint_ref& self) -> sol::optional<node_ref>
            {
                runtime::joint_component& joint = self.resolve();
                if (runtime::node* direct = joint.connected_node())
                {
                    return make_node_ref(*direct);
                }
                return sol::nullopt;
            },
            [](const joint_ref& self, sol::optional<node_ref> target)
            { self.resolve().set_connected_node(target ? &target->resolve() : nullptr); });
        type["connected_name"] = sol::property([](const joint_ref& self) { return self.resolve().connected(); },
                                               [](const joint_ref& self, std::string name)
                                               { self.resolve().set_connected(std::move(name)); });
        type["anchor"] = joint_setting(&joint_settings::anchor);
        type["axis"] = joint_setting(&joint_settings::axis);
        type["normal"] = joint_setting(&joint_settings::normal);
        type["connected_anchor"] = joint_setting(&joint_settings::connected_anchor);
        type["auto_connected_anchor"] = joint_setting(&joint_settings::auto_connected_anchor);
        type["collide_connected"] = joint_setting(&joint_settings::collide_connected);
        type["limits_enabled"] = joint_setting(&joint_settings::limits_enabled);
        type["limit_min"] = joint_setting(&joint_settings::limit_min);
        type["limit_max"] = joint_setting(&joint_settings::limit_max);
        type["min_distance"] = joint_setting(&joint_settings::min_distance);
        type["max_distance"] = joint_setting(&joint_settings::max_distance);
        type["cone_angle_y"] = joint_setting(&joint_settings::cone_angle_y);
        type["cone_angle_z"] = joint_setting(&joint_settings::cone_angle_z);
        type["twist_min"] = joint_setting(&joint_settings::twist_min);
        type["twist_max"] = joint_setting(&joint_settings::twist_max);
        type["motor"] =
            sol::property([](const joint_ref& self) { return name_of(k_motor_modes, self.resolve().motor()); },
                          [](const joint_ref& self, const std::string& name)
                          {
                              runtime::joint_component& joint = self.resolve();
                              joint.set_motor(value_of(k_motor_modes, name, "motor mode"), joint.motor_target());
                          });
        type["motor_target"] = joint_setting(&joint_settings::motor_target);
        type["motor_target_rotation"] = joint_setting(&joint_settings::motor_target_rotation);
        type["motor_target_angular_velocity"] = joint_setting(&joint_settings::motor_target_angular_velocity);
        type["motor_target_position"] = joint_setting(&joint_settings::motor_target_position);
        type["motor_target_velocity"] = joint_setting(&joint_settings::motor_target_velocity);
        type["motor_max_force"] = joint_setting(&joint_settings::motor_max_force);
        type["motor_max_torque"] = joint_setting(&joint_settings::motor_max_torque);
        type["simulated"] = sol::readonly_property([](const joint_ref& self) { return self.resolve().is_simulated(); });
        type["position"] = sol::readonly_property([](const joint_ref& self) { return self.resolve().position(); });
        type["rotation"] = sol::readonly_property([](const joint_ref& self) { return self.resolve().rotation(); });
        type["set_limits"] = runtime::scripting::function_member(
            type.lua_state(), [](const joint_ref& self, float min, float max) { self.resolve().set_limits(min, max); });
        type["set_motor"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const joint_ref& self, const std::string& mode, sol::optional<float> target)
            {
                runtime::joint_component& joint = self.resolve();
                joint.set_motor(value_of(k_motor_modes, mode, "motor mode"), target.value_or(joint.motor_target()));
            });
    }

    // A float setting of the ragdoll as a read-write property.
    template<typename Get, typename Set>
    auto ragdoll_setting(Get get, Set set)
    {
        return sol::property([get](const ragdoll_ref& self) { return (self.resolve().*get)(); },
                             [set](const ragdoll_ref& self, float value) { (self.resolve().*set)(value); });
    }

    void bind_ragdoll(sol::table& types)
    {
        using ragdoll = runtime::ragdoll_component;
        sol::usertype<ragdoll_ref> type = types.new_usertype<ragdoll_ref>("ragdoll", sol::no_constructor);
        type["mode"] =
            sol::property([](const ragdoll_ref& self) { return name_of(k_ragdoll_modes, self.resolve().mode()); },
                          [](const ragdoll_ref& self, const std::string& name)
                          { self.resolve().set_mode(value_of(k_ragdoll_modes, name, "ragdoll mode")); });
        type["pinned"] = sol::property([](const ragdoll_ref& self) { return self.resolve().pinned(); },
                                       [](const ragdoll_ref& self, bool pinned) { self.resolve().set_pinned(pinned); });
        type["motor_frequency"] = ragdoll_setting(&ragdoll::motor_frequency, &ragdoll::set_motor_frequency);
        type["motor_damping"] = ragdoll_setting(&ragdoll::motor_damping, &ragdoll::set_motor_damping);
        type["motor_max_torque"] = ragdoll_setting(&ragdoll::motor_max_torque, &ragdoll::set_motor_max_torque);
        type["layer"] = sol::property([](const ragdoll_ref& self) { return self.resolve().layer(); },
                                      [](const ragdoll_ref& self, double layer)
                                      {
                                          if (!(layer >= 0.0) || layer > 31.0 || std::floor(layer) != layer)
                                          {
                                              raise("a ragdoll's layer is an integer from 0 to 31");
                                          }
                                          self.resolve().set_layer(static_cast<std::uint32_t>(layer));
                                      });
        type["simulated"] =
            sol::readonly_property([](const ragdoll_ref& self) { return self.resolve().is_simulated(); });
        type["sleeping"] = sol::readonly_property([](const ragdoll_ref& self) { return self.resolve().is_sleeping(); });
        type["speed"] = sol::readonly_property([](const ragdoll_ref& self) { return self.resolve().speed(); });
        type["blend"] = sol::readonly_property([](const ragdoll_ref& self) { return self.resolve().blend(); });
        type["set_mode"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const ragdoll_ref& self, const std::string& mode, sol::optional<float> blend_seconds) {
                self.resolve().set_mode(value_of(k_ragdoll_modes, mode, "ragdoll mode"), blend_seconds.value_or(0.0f));
            });
        type["recover"] =
            runtime::scripting::function_member(type.lua_state(),
                                                [](const ragdoll_ref& self, sol::optional<float> blend_seconds)
                                                { return self.resolve().recover(blend_seconds.value_or(0.0f)); });
        type["add_impulse"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const ragdoll_ref& self, const math::vec3& impulse, sol::optional<math::dvec3> point)
            {
                if (point)
                {
                    self.resolve().add_impulse_at(impulse, *point);
                }
                else
                {
                    self.resolve().add_impulse(impulse);
                }
            });
        type["set_velocity"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const ragdoll_ref& self, const math::vec3& velocity) { self.resolve().set_velocity(velocity); });
        type["part_position"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const ragdoll_ref& self, const std::string& joint) -> sol::optional<math::dvec3>
            {
                const std::optional<math::dvec3> position = self.resolve().part_position(joint);
                return position ? sol::optional<math::dvec3>{*position} : sol::nullopt;
            });
        type["profile"] = sol::readonly_property([](const ragdoll_ref& self) { return self.resolve().profile(); });
        type["set_profile"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const ragdoll_ref& self, const std::string& name, sol::optional<float> blend_seconds)
            { return self.resolve().set_profile(name, blend_seconds.value_or(0.0f)); });
        type["hit"] =
            runtime::scripting::function_member(type.lua_state(),
                                                [](const ragdoll_ref& self,
                                                   const math::dvec3& point,
                                                   const math::vec3& impulse,
                                                   const sol::optional<sol::table>& options)
                                                {
                                                    runtime::ragdoll_hit_reaction reaction;
                                                    if (options)
                                                    {
                                                        reaction.drop = options->get_or("drop", reaction.drop);
                                                        reaction.spread = options->get_or("spread", reaction.spread);
                                                        reaction.recovery_seconds =
                                                            options->get_or("recovery", reaction.recovery_seconds);
                                                    }
                                                    self.resolve().hit(point, impulse, reaction);
                                                });
        type["part_strength"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const ragdoll_ref& self, const std::string& joint) -> sol::optional<float>
            {
                const std::optional<float> strength = self.resolve().part_strength(joint);
                return strength ? sol::optional<float>{*strength} : sol::nullopt;
            });
        type["part_offset"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const ragdoll_ref& self, const std::string& joint) -> sol::optional<float>
            {
                const std::optional<float> offset = self.resolve().part_offset(joint);
                return offset ? sol::optional<float>{*offset} : sol::nullopt;
            });
        type["balance"] =
            sol::property([](const ragdoll_ref& self) { return self.resolve().balance_enabled(); },
                          [](const ragdoll_ref& self, bool enabled) { self.resolve().set_balance_enabled(enabled); });
        type["balance_state"] = sol::readonly_property(
            [](const ragdoll_ref& self) -> std::string
            {
                switch (self.resolve().balance_state())
                {
                case runtime::ragdoll_balance_state::fallen:
                    return "fallen";
                case runtime::ragdoll_balance_state::getting_up:
                    return "getting_up";
                case runtime::ragdoll_balance_state::standing:
                    break;
                }
                return "standing";
            });
    }

    constexpr std::array<std::pair<const char*, runtime::physics::soft_body_pin>, 7> k_soft_body_pins{{
        {"none", runtime::physics::soft_body_pin::none},
        {"min_x", runtime::physics::soft_body_pin::min_x},
        {"max_x", runtime::physics::soft_body_pin::max_x},
        {"min_y", runtime::physics::soft_body_pin::min_y},
        {"max_y", runtime::physics::soft_body_pin::max_y},
        {"min_z", runtime::physics::soft_body_pin::min_z},
        {"max_z", runtime::physics::soft_body_pin::max_z},
    }};

    // A float setting of the soft body as a read-write property.
    auto soft_body_setting(float runtime::physics::soft_body_settings::*member)
    {
        return sol::property([member](const soft_body_ref& self) { return self.resolve().settings().*member; },
                             [member](const soft_body_ref& self, float value)
                             {
                                 runtime::physics::soft_body_settings settings = self.resolve().settings();
                                 settings.*member = value;
                                 self.resolve().set_settings(settings);
                             });
    }

    void bind_soft_body(sol::table& types)
    {
        using settings = runtime::physics::soft_body_settings;
        sol::usertype<soft_body_ref> type = types.new_usertype<soft_body_ref>("soft_body", sol::no_constructor);
        type["pin"] =
            sol::property([](const soft_body_ref& self) { return name_of(k_soft_body_pins, self.resolve().pin()); },
                          [](const soft_body_ref& self, const std::string& name)
                          { self.resolve().set_pin(value_of(k_soft_body_pins, name, "soft body pin")); });
        type["wind"] =
            sol::property([](const soft_body_ref& self) { return self.resolve().wind(); },
                          [](const soft_body_ref& self, const math::vec3& wind) { self.resolve().set_wind(wind); });
        type["wind_share"] = soft_body_setting(&settings::wind_share);
        type["wind_drag"] = soft_body_setting(&settings::wind_drag);
        type["wind_turbulence"] = soft_body_setting(&settings::wind_turbulence);
        type["pressure"] = soft_body_setting(&settings::pressure);
        type["gravity_factor"] = soft_body_setting(&settings::gravity_factor);
        type["linear_damping"] = soft_body_setting(&settings::linear_damping);
        type["skin_joint"] = sol::property([](const soft_body_ref& self) { return self.resolve().skin_joint(); },
                                           [](const soft_body_ref& self, const std::string& joint)
                                           { self.resolve().set_skin_joint(joint); });
        type["skin_max_distance"] = sol::property(
            [](const soft_body_ref& self) { return self.resolve().skin_max_distance(); },
            [](const soft_body_ref& self, float distance) { self.resolve().set_skin_max_distance(distance); });
        type["skinned"] = sol::readonly_property([](const soft_body_ref& self) { return self.resolve().is_skinned(); });
        type["simulated"] =
            sol::readonly_property([](const soft_body_ref& self) { return self.resolve().is_simulated(); });
        type["sleeping"] =
            sol::readonly_property([](const soft_body_ref& self) { return self.resolve().is_sleeping(); });
        type["particle_count"] =
            sol::readonly_property([](const soft_body_ref& self) { return self.resolve().particle_count(); });
        type["add_velocity"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const soft_body_ref& self, const math::vec3& velocity) { self.resolve().add_velocity(velocity); });
        type["wake"] = runtime::scripting::function_member(type.lua_state(),
                                                           [](const soft_body_ref& self) { self.resolve().wake(); });
        type["rebuild"] = runtime::scripting::function_member(
            type.lua_state(), [](const soft_body_ref& self) { self.resolve().rebuild(); });
        type["particle_position"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const soft_body_ref& self, std::size_t index) -> sol::optional<math::dvec3>
            {
                const runtime::soft_body_component& body = self.resolve();
                if (index < 1 || index > body.particle_count() || !body.is_simulated())
                {
                    return sol::nullopt;
                }
                return body.particle_position(index - 1);
            });
    }

    void bind_character_controller(sol::table& types)
    {
        using character = runtime::character_controller_component;
        sol::usertype<character_controller_ref> type =
            types.new_usertype<character_controller_ref>("character_controller", sol::no_constructor);
        type["radius"] = character_setting(&character::radius, &character::set_radius);
        type["height"] = character_setting(&character::height, &character::set_height);
        type["max_slope_angle"] = character_setting(&character::max_slope_angle, &character::set_max_slope_angle);
        type["step_height"] = character_setting(&character::step_height, &character::set_step_height);
        type["gravity_scale"] = character_setting(&character::gravity_scale, &character::set_gravity_scale);
        type["move_velocity"] = sol::property(
            [](const character_controller_ref& self) { return self.resolve().move_velocity(); },
            [](const character_controller_ref& self, const math::vec3& velocity) { self.resolve().move(velocity); });
        type["velocity"] = sol::property([](const character_controller_ref& self) { return self.resolve().velocity(); },
                                         [](const character_controller_ref& self, const math::vec3& velocity)
                                         { self.resolve().set_velocity(velocity); });
        type["grounded"] =
            sol::readonly_property([](const character_controller_ref& self) { return self.resolve().is_grounded(); });
        type["ground_state"] =
            sol::readonly_property([](const character_controller_ref& self)
                                   { return std::string{ground_state_name(self.resolve().ground_state())}; });
        type["ground_normal"] =
            sol::readonly_property([](const character_controller_ref& self) { return self.resolve().ground_normal(); });
        type["ground_velocity"] = sol::readonly_property([](const character_controller_ref& self)
                                                         { return self.resolve().ground_velocity(); });
        type["ground_node"] = sol::readonly_property(
            [](const character_controller_ref& self) -> sol::optional<node_ref>
            {
                runtime::node* ground = self.resolve().ground_node();
                if (ground == nullptr)
                {
                    return sol::nullopt;
                }
                return make_node_ref(*ground);
            });
        type["move"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const character_controller_ref& self, const math::vec3& velocity) { self.resolve().move(velocity); });
        type["jump"] = runtime::scripting::function_member(
            type.lua_state(), [](const character_controller_ref& self, float speed) { self.resolve().jump(speed); });
    }

    // A float setting of the destructible as a read-write property.
    template<typename Get, typename Set>
    auto destructible_setting(Get get, Set set)
    {
        return sol::property([get](const destructible_ref& self) { return (self.resolve().*get)(); },
                             [set](const destructible_ref& self, float value) { (self.resolve().*set)(value); });
    }

    void bind_destructible(sol::table& types)
    {
        using destructible = runtime::destructible_component;
        sol::usertype<destructible_ref> type =
            types.new_usertype<destructible_ref>("destructible", sol::no_constructor);
        type["break_impulse"] = destructible_setting(&destructible::break_impulse, &destructible::set_break_impulse);
        type["density"] = destructible_setting(&destructible::density, &destructible::set_density);
        type["debris_lifetime"] =
            destructible_setting(&destructible::debris_lifetime, &destructible::set_debris_lifetime);
        type["burst_speed"] = destructible_setting(&destructible::burst_speed, &destructible::set_burst_speed);
        type["broken"] =
            sol::readonly_property([](const destructible_ref& self) { return self.resolve().is_broken(); });
        type["pieces"] = sol::readonly_property(
            [](const destructible_ref& self)
            {
                const auto& fracture = self.resolve().fracture();
                return fracture != nullptr ? fracture->mesh.pieces.size() : std::size_t{0};
            });
        type["break_at"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const destructible_ref& self, const math::dvec3& point, sol::optional<math::vec3> impulse)
            {
                runtime::node& owner = self.owner.resolve();
                return self.resolve().break_apart(owner, point, impulse.value_or(math::vec3{}));
            });
        type["restore"] = runtime::scripting::function_member(
            type.lua_state(), [](const destructible_ref& self) { self.resolve().restore(self.owner.resolve()); });
    }
#endif

#if ALPHA_WITH_AUDIO
    // Sets @p source's occlusion fields to its settings with @p edit applied.
    template<typename Edit>
    void edit_occlusion(runtime::audio_source_component& source, Edit edit)
    {
        runtime::audio_source_component::config settings = source.configuration();
        edit(settings);
        source.set_occlusion(settings.occlusion,
                             settings.occlusion_gain_db,
                             settings.occlusion_cutoff,
                             settings.occlusion_radius,
                             settings.occlusion_layers,
                             settings.occlusion_time);
    }

    // Binds the occlusion setting @p Field of an audio source's config as the property @p name of @p type.
    template<auto Field>
    void bind_occlusion_field(sol::usertype<audio_source_ref>& type, const char* name)
    {
        using value_type =
            std::remove_cvref_t<decltype(std::declval<runtime::audio_source_component::config>().*Field)>;
        type[name] =
            sol::property([](const audio_source_ref& self) { return self.resolve().configuration().*Field; },
                          [](const audio_source_ref& self, value_type value) {
                              edit_occlusion(self.resolve(),
                                             [value](runtime::audio_source_component::config& c) { c.*Field = value; });
                          });
    }

    // Binds the audio source's shaping field @p Field (its Doppler factor, cone, spread or air absorption) as the
    // property @p name, which a script changes live.
    template<auto Field>
    void bind_shape_field(sol::usertype<audio_source_ref>& type, const char* name)
    {
        type[name] = sol::property([](const audio_source_ref& self) { return self.resolve().configuration().*Field; },
                                   [](const audio_source_ref& self, float value)
                                   {
                                       runtime::audio_source_component& source = self.resolve();
                                       runtime::audio_source_component::config settings = source.configuration();
                                       settings.*Field = value;
                                       source.set_doppler(settings.doppler);
                                       source.set_cone(settings.cone_inner_angle,
                                                       settings.cone_outer_angle,
                                                       settings.cone_outer_gain,
                                                       settings.cone_outer_cutoff);
                                       source.set_spread(settings.spread);
                                       source.set_air_absorption(settings.air_absorption_cutoff,
                                                                 settings.air_absorption_distance);
                                   });
    }

    void bind_audio_source(sol::table& types)
    {
        sol::usertype<audio_source_ref> type =
            types.new_usertype<audio_source_ref>("audio_source", sol::no_constructor);
        type["play"] = runtime::scripting::function_member(type.lua_state(),
                                                           [](const audio_source_ref& self) { self.resolve().play(); });
        type["stop"] = runtime::scripting::function_member(type.lua_state(),
                                                           [](const audio_source_ref& self) { self.resolve().stop(); });
        type["playing"] =
            sol::readonly_property([](const audio_source_ref& self) { return self.resolve().is_playing(); });
        type["bus"] =
            sol::property([](const audio_source_ref& self) { return self.resolve().bus(); },
                          [](const audio_source_ref& self, const std::string& bus) { self.resolve().set_bus(bus); });
        type["gain"] = sol::property([](const audio_source_ref& self) { return self.resolve().gain(); },
                                     [](const audio_source_ref& self, float gain) { self.resolve().set_gain(gain); });
        type["priority"] =
            sol::property([](const audio_source_ref& self) { return static_cast<int>(self.resolve().priority()); },
                          [](const audio_source_ref& self, int priority)
                          { self.resolve().set_priority(static_cast<std::uint8_t>(std::clamp(priority, 0, 255))); });
        type["concurrency"] = sol::property([](const audio_source_ref& self) { return self.resolve().concurrency(); },
                                            [](const audio_source_ref& self, const std::string& group)
                                            { self.resolve().set_concurrency(group); });
        type["virtual"] =
            sol::readonly_property([](const audio_source_ref& self) { return self.resolve().is_virtual(); });
        type["sound"] = sol::property(
            [](const audio_source_ref& self)
            {
                const std::shared_ptr<const assets::sound_container>& sound = self.resolve().sound();
                return sound != nullptr ? runtime::file_reference(sound->key) : std::string{};
            },
            [](const audio_source_ref& self, const std::string& reference)
            {
                runtime::audio_source_component& source = self.resolve();
                if (reference.empty())
                {
                    source.set_sound(nullptr);
                    return;
                }
                const runtime::engine_services* services = runtime::services_of(self.owner.resolve());
                std::shared_ptr<const assets::sound_container> sound =
                    services != nullptr && services->sounds != nullptr ? services->sounds->load(reference) : nullptr;
                if (sound == nullptr)
                {
                    raise("'" + reference + "' is no sound container");
                }
                source.set_sound(std::move(sound));
            });
        type["set_parameter"] =
            runtime::scripting::function_member(type.lua_state(),
                                                [](const audio_source_ref& self, const std::string& name, float value)
                                                { self.resolve().set_parameter(name, value); });
        type["parameter"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const audio_source_ref& self, const std::string& name) { return self.resolve().parameter(name); });
        type["set_switch"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const audio_source_ref& self, const std::string& name, const std::string& value)
            { self.resolve().set_switch(name, value); });
        type["graph"] = sol::property(
            [](const audio_source_ref& self)
            {
                const std::shared_ptr<const core::audio_graph_program>& graph = self.resolve().graph();
                return graph != nullptr ? runtime::file_reference(graph->key) : std::string{};
            },
            [](const audio_source_ref& self, const std::string& reference)
            {
                runtime::audio_source_component& source = self.resolve();
                if (reference.empty())
                {
                    source.set_graph(nullptr);
                    return;
                }
                const runtime::engine_services* services = runtime::services_of(self.owner.resolve());
                std::shared_ptr<const core::audio_graph_program> graph =
                    services != nullptr && services->sounds != nullptr ? services->sounds->load_graph(reference)
                                                                       : nullptr;
                if (graph == nullptr)
                {
                    raise("'" + reference + "' is no audio graph");
                }
                source.set_graph(std::move(graph));
            });
        type["trigger"] = runtime::scripting::function_member(type.lua_state(),
                                                              [](const audio_source_ref& self, const std::string& name)
                                                              { self.resolve().trigger(name); });
        type["lfe_send"] =
            sol::property([](const audio_source_ref& self) { return self.resolve().lfe_send(); },
                          [](const audio_source_ref& self, float send) { self.resolve().set_lfe_send(send); });
        type["pitch"] =
            sol::property([](const audio_source_ref& self) { return self.resolve().pitch(); },
                          [](const audio_source_ref& self, float pitch) { self.resolve().set_pitch(pitch); });
        type["wind_gain"] =
            sol::property([](const audio_source_ref& self) { return self.resolve().configuration().wind_gain; },
                          [](const audio_source_ref& self, float share) { self.resolve().set_wind_gain(share); });
        type["wind_parameter"] = sol::property(
            [](const audio_source_ref& self) { return self.resolve().configuration().wind_parameter; },
            [](const audio_source_ref& self, const std::string& name) { self.resolve().set_wind_parameter(name); });
        type["min_distance"] = sol::property(
            [](const audio_source_ref& self) { return self.resolve().configuration().min_distance; },
            [](const audio_source_ref& self, float value)
            {
                runtime::audio_source_component& source = self.resolve();
                source.set_attenuation(value, source.configuration().max_distance, source.configuration().rolloff);
            });
        type["max_distance"] = sol::property(
            [](const audio_source_ref& self) { return self.resolve().configuration().max_distance; },
            [](const audio_source_ref& self, float value)
            {
                runtime::audio_source_component& source = self.resolve();
                source.set_attenuation(source.configuration().min_distance, value, source.configuration().rolloff);
            });
        type["rolloff"] = sol::property(
            [](const audio_source_ref& self) { return self.resolve().configuration().rolloff; },
            [](const audio_source_ref& self, float value)
            {
                runtime::audio_source_component& source = self.resolve();
                source.set_attenuation(source.configuration().min_distance, source.configuration().max_distance, value);
            });
        type["curve"] = sol::property(
            [](const audio_source_ref& self)
            { return std::string{core::to_string(self.resolve().configuration().curve)}; },
            [](const audio_source_ref& self, const std::string& name)
            {
                const std::optional<core::audio_distance_curve> curve = core::audio_distance_curve_from_string(name);
                if (!curve)
                {
                    raise("an audio source's curve is linear, inverse, exponential or custom, not '" + name + "'");
                }
                runtime::audio_source_component& source = self.resolve();
                source.set_distance_curve(*curve, source.configuration().curve_points);
            });
        type["curve_points"] = sol::property(
            [](const audio_source_ref& self, sol::this_state state)
            {
                sol::state_view lua{state};
                sol::table points = lua.create_table();
                for (const core::audio_curve_point& point : self.resolve().configuration().curve_points)
                {
                    points.add(math::vec2{point.distance, point.gain});
                }
                return points;
            },
            [](const audio_source_ref& self, const sol::table& points)
            {
                std::vector<core::audio_curve_point> curve;
                curve.reserve(points.size());
                for (std::size_t index = 1; index <= points.size(); ++index)
                {
                    const sol::optional<math::vec2> point = points[index];
                    if (!point)
                    {
                        raise("an audio source's curve points are vec2s: the distance and the gain");
                    }
                    curve.push_back({point->x, point->y});
                }
                if (curve.size() > core::k_max_audio_curve_points)
                {
                    raise("an audio source's curve has at most " + std::to_string(core::k_max_audio_curve_points) +
                          " points");
                }
                runtime::audio_source_component& source = self.resolve();
                source.set_distance_curve(source.configuration().curve, std::move(curve));
            });
        using config = runtime::audio_source_component::config;
        bind_occlusion_field<&config::occlusion>(type, "occlusion");
        bind_occlusion_field<&config::occlusion_gain_db>(type, "occlusion_gain_db");
        bind_occlusion_field<&config::occlusion_cutoff>(type, "occlusion_cutoff");
        bind_occlusion_field<&config::occlusion_radius>(type, "occlusion_radius");
        bind_occlusion_field<&config::occlusion_layers>(type, "occlusion_layers");
        bind_occlusion_field<&config::occlusion_time>(type, "occlusion_time");
        type["occlusion_amount"] =
            sol::readonly_property([](const audio_source_ref& self) { return self.resolve().occlusion_amount(); });
        bind_shape_field<&config::doppler>(type, "doppler");
        bind_shape_field<&config::cone_inner_angle>(type, "cone_inner_angle");
        bind_shape_field<&config::cone_outer_angle>(type, "cone_outer_angle");
        bind_shape_field<&config::cone_outer_gain>(type, "cone_outer_gain");
        bind_shape_field<&config::cone_outer_cutoff>(type, "cone_outer_cutoff");
        bind_shape_field<&config::spread>(type, "spread");
        bind_shape_field<&config::air_absorption_cutoff>(type, "air_absorption_cutoff");
        bind_shape_field<&config::air_absorption_distance>(type, "air_absorption_distance");
        type["doppler_rate"] =
            sol::readonly_property([](const audio_source_ref& self) { return self.resolve().doppler_rate(); });
        type["velocity"] =
            sol::readonly_property([](const audio_source_ref& self) { return math::vec3{self.resolve().velocity()}; });
        type["set_velocity"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const audio_source_ref& self, const math::vec3& velocity) { self.resolve().set_velocity(velocity); });
        type["clear_velocity"] = runtime::scripting::function_member(
            type.lua_state(), [](const audio_source_ref& self) { self.resolve().clear_velocity(); });
        type["reset_velocity"] = runtime::scripting::function_member(
            type.lua_state(), [](const audio_source_ref& self) { self.resolve().reset_velocity(); });
        type["apparent_position"] =
            sol::readonly_property([](const audio_source_ref& self) { return self.resolve().apparent_position(); });
        type["propagated"] =
            sol::readonly_property([](const audio_source_ref& self) { return self.resolve().is_propagated(); });
        type["propagation_weight"] =
            sol::readonly_property([](const audio_source_ref& self) { return self.resolve().propagation_weight(); });
    }

    void bind_audio_event(sol::table& types)
    {
        sol::usertype<audio_event_ref> type = types.new_usertype<audio_event_ref>("audio_event", sol::no_constructor);
        type["play"] = runtime::scripting::function_member(type.lua_state(),
                                                           [](const audio_event_ref& self) { self.resolve().play(); });
        type["stop"] = runtime::scripting::function_member(type.lua_state(),
                                                           [](const audio_event_ref& self) { self.resolve().stop(); });
        type["set_parameter"] =
            runtime::scripting::function_member(type.lua_state(),
                                                [](const audio_event_ref& self, const std::string& name, float value)
                                                { self.resolve().set_parameter(name, value); });
        type["parameter"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const audio_event_ref& self, const std::string& name) -> sol::optional<float>
            {
                const std::optional<float> value = self.resolve().parameter(name);
                return value.has_value() ? sol::optional<float>{*value} : sol::nullopt;
            });
        type["playing"] =
            sol::readonly_property([](const audio_event_ref& self) { return self.resolve().is_playing(); });
        type["event"] = sol::property([](const audio_event_ref& self) { return self.resolve().event(); },
                                      [](const audio_event_ref& self, const std::string& event)
                                      { self.resolve().set_event(event); });
        type["volume"] =
            sol::property([](const audio_event_ref& self) { return self.resolve().volume(); },
                          [](const audio_event_ref& self, float volume) { self.resolve().set_volume(volume); });
    }
#endif

    // One spelling per script, as lua_behavior keeps it: lexically normal, forward slashes.
    std::string normalise_script_path(const std::string& path)
    {
        const std::u8string text = core::os::utf8_path(path).lexically_normal().generic_u8string();
        return std::string(text.begin(), text.end());
    }

    // Calls @p visit with each scripted behaviour of @p target, in the order they were added, until it returns
    // false.
    template<typename Visit>
    void each_script(runtime::node& target, Visit visit)
    {
        const auto* holder = target.get_component<runtime::behavior_component>();
        if (holder == nullptr)
        {
            return;
        }
        for (std::size_t index = 0; index < holder->size(); ++index)
        {
            const auto* logic = dynamic_cast<const runtime::lua_behavior*>(holder->at(index));
            if (logic != nullptr && !visit(*logic))
            {
                return;
            }
        }
    }

    // Attaches the script at @p path to @p target, after the behaviours it already has, with the declared
    // properties @p properties names set before it attaches; returns its self.
    sol::object add_script(runtime::node& target, const std::string& path, const sol::optional<sol::table>& properties)
    {
        const runtime::engine_services* services = runtime::services_of(target);
        if (services == nullptr || services->scripts == nullptr)
        {
            raise("node '" + label(target) + "' belongs to no scene of an engine, so it cannot run a script");
        }
        auto logic = std::make_unique<runtime::lua_behavior>(services->scripts);
        if (!logic->set_script(path))
        {
            raise("script '" + path + "' did not load (the log has the reason)");
        }
        const runtime::scripting::script_class* script = runtime::script_host::state::script_of(*logic);
        sol::object logic_self = runtime::script_host::state::self_of(*logic);
        if (properties && script != nullptr && logic_self.get_type() == sol::type::table)
        {
            sol::table fields = logic_self.as<sol::table>();
            for (const auto& [key, value] : *properties)
            {
                const std::string name = key.get_type() == sol::type::string ? key.as<std::string>() : std::string{};
                const runtime::scripting::script_property* property = script->find_property(name);
                if (property == nullptr)
                {
                    raise(runtime::scripting::join({"script '", path, "' declares no property '", name, "'"}));
                }
                if (!runtime::scripting::to_field_value(value, *property).has_value())
                {
                    raise(runtime::scripting::join({"property '",
                                                    name,
                                                    "' of script '",
                                                    path,
                                                    "' is a ",
                                                    runtime::field_kind_name(property->kind),
                                                    ", not a ",
                                                    sol::type_name(value.lua_state(), value.get_type())}));
                }
                fields.raw_set(name, runtime::scripting::copy_value(sol::state_view{value.lua_state()}, value));
            }
        }
        runtime::lua_behavior* added = logic.get();
        if (auto* holder = target.get_component<runtime::behavior_component>())
        {
            holder->add(target, std::move(logic));
        }
        else if (target.add_component(runtime::behavior_component{std::move(logic)}) == nullptr)
        {
            raise("node '" + label(target) + "' cannot hold a script");
        }
        return runtime::script_host::state::self_of(*added);
    }

    void bind_node(sol::table& types)
    {
        sol::usertype<node_ref> type = types.new_usertype<node_ref>("node", sol::no_constructor);
        type["valid"] = runtime::scripting::function_member(type.lua_state(),
                                                            [](const node_ref& self) { return self.get() != nullptr; });
        type["name"] = sol::property([](const node_ref& self) { return std::string{self.resolve().name().view()}; },
                                     [](const node_ref& self, const std::string& name)
                                     { self.resolve().set_name(core::string_id{name}); });
        type["active"] = sol::property([](const node_ref& self) { return self.resolve().is_active(); },
                                       [](const node_ref& self, bool active) { set_active(self.resolve(), active); });
        type["active_in_hierarchy"] =
            sol::readonly_property([](const node_ref& self) { return self.resolve().is_effective_active(); });
        type["destroy_pending"] =
            sol::readonly_property([](const node_ref& self) { return self.resolve().is_destroy_pending(); });

        type["position"] = sol::property([](const node_ref& self) { return self.resolve().transform.get_position(); },
                                         [](const node_ref& self, const math::dvec3& position)
                                         { self.resolve().transform.set_position(position); });
        type["rotation"] = sol::property([](const node_ref& self) { return self.resolve().transform.get_quaternion(); },
                                         [](const node_ref& self, const math::quat& rotation)
                                         { self.resolve().transform.set_quaternion(rotation); });
        type["euler"] = sol::property([](const node_ref& self) { return self.resolve().transform.get_rotation(); },
                                      [](const node_ref& self, const math::vec3& euler_radians)
                                      { self.resolve().transform.set_rotation(euler_radians); });
        type["scale"] = sol::property([](const node_ref& self) { return self.resolve().transform.get_scale(); },
                                      [](const node_ref& self, const math::vec3& scale)
                                      { self.resolve().transform.set_scale(scale); });
        type["world_position"] = sol::property([](const node_ref& self) { return self.resolve().world_position(); },
                                               [](const node_ref& self, const math::dvec3& position)
                                               { self.resolve().set_world_position(position); });
        type["world_matrix"] =
            sol::readonly_property([](const node_ref& self) { return math::mat4{self.resolve().world_matrix()}; });
        type["forward"] =
            sol::readonly_property([](const node_ref& self) { return self.resolve().transform.get_forward(); });
        type["right"] =
            sol::readonly_property([](const node_ref& self) { return self.resolve().transform.get_right(); });
        type["up"] = sol::readonly_property([](const node_ref& self) { return self.resolve().transform.get_up(); });
        type["look_at"] = runtime::scripting::function_member(
            type.lua_state(),
            sol::overload([](const node_ref& self, const math::dvec3& target) { self.resolve().look_at(target); },
                          [](const node_ref& self, const math::dvec3& target, const math::vec3& up)
                          { self.resolve().look_at(target, up); }));

        type["parent"] = sol::property([](const node_ref& self) { return optional_ref(self.resolve().parent()); },
                                       [](const node_ref& self, const sol::object& parent)
                                       {
                                           runtime::node& target = self.resolve();
                                           if (parent.get_type() == sol::type::lua_nil)
                                           {
                                               set_parent(target, nullptr);
                                           }
                                           else if (parent.is<node_ref>())
                                           {
                                               set_parent(target, &parent.as<node_ref>().resolve());
                                           }
                                           else
                                           {
                                               raise("a node's parent is a node, or nil for the scene root");
                                           }
                                       });
        type["children"] =
            runtime::scripting::function_member(type.lua_state(),
                                                [](const node_ref& self)
                                                {
                                                    std::vector<node_ref> children;
                                                    for (runtime::node* child : self.resolve().children())
                                                    {
                                                        children.push_back(make_node_ref(*child));
                                                    }
                                                    return sol::as_table(std::move(children));
                                                });
        type["find"] =
            runtime::scripting::function_member(type.lua_state(),
                                                [](const node_ref& self, const std::string& name)
                                                { return optional_ref(self.resolve().find(core::string_id{name})); });
        type["scene"] = runtime::scripting::function_member(type.lua_state(),
                                                            [](const node_ref& self) -> sol::optional<scene_ref>
                                                            {
                                                                runtime::scene* scene = self.resolve().scene();
                                                                if (scene == nullptr)
                                                                {
                                                                    return sol::nullopt;
                                                                }
                                                                return scene_ref{scene->root.handle()};
                                                            });

        type["light"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const node_ref& self) { return component_ref<runtime::light_component, light_ref>(self); });
        type["camera"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const node_ref& self) { return component_ref<runtime::camera_component, camera_ref>(self); });
        type["decal"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const node_ref& self) { return component_ref<runtime::decal_component, decal_ref>(self); });
        type["fluid"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const node_ref& self) { return component_ref<runtime::fluid_component, fluid_ref>(self); });
        type["hair"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const node_ref& self) { return component_ref<runtime::hair_component, hair_ref>(self); });
        type["volume"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const node_ref& self) { return component_ref<runtime::volume_component, volume_ref>(self); });
        type["terrain"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const node_ref& self) { return component_ref<runtime::terrain_component, terrain_ref>(self); });
        type["foliage"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const node_ref& self) { return component_ref<runtime::foliage_component, foliage_ref>(self); });
        type["water"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const node_ref& self) { return component_ref<runtime::water_component, water_ref>(self); });
        type["reflection_probe"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const node_ref& self)
            { return component_ref<runtime::reflection_probe_component, reflection_probe_ref>(self); });
        type["irradiance_volume"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const node_ref& self)
            { return component_ref<runtime::irradiance_volume_component, irradiance_volume_ref>(self); });
#if ALPHA_WITH_PHYSICS
        type["rigidbody"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const node_ref& self) { return component_ref<runtime::rigidbody_component, rigidbody_ref>(self); });
        type["character_controller"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const node_ref& self)
            { return component_ref<runtime::character_controller_component, character_controller_ref>(self); });
        type["joint"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const node_ref& self) { return component_ref<runtime::joint_component, joint_ref>(self); });
        type["ragdoll"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const node_ref& self) { return component_ref<runtime::ragdoll_component, ragdoll_ref>(self); });
        type["soft_body"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const node_ref& self) { return component_ref<runtime::soft_body_component, soft_body_ref>(self); });
        type["destructible"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const node_ref& self)
            { return component_ref<runtime::destructible_component, destructible_ref>(self); });
        type["buoyancy"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const node_ref& self) { return component_ref<runtime::buoyancy_component, buoyancy_ref>(self); });
#endif
#if ALPHA_WITH_AUDIO
        type["audio_source"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const node_ref& self)
            { return component_ref<runtime::audio_source_component, audio_source_ref>(self); });
        type["audio_event"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const node_ref& self) { return component_ref<runtime::audio_event_component, audio_event_ref>(self); });
#endif
        // The self of the node's first scripted behaviour — or of the first running the script at path — so
        // scripts can talk to each other.
        type["script"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const node_ref& self, sol::optional<std::string> path)
            {
                const std::string wanted = path ? normalise_script_path(*path) : std::string{};
                sol::object found;
                each_script(self.resolve(),
                            [&](const runtime::lua_behavior& logic)
                            {
                                if (wanted.empty() || logic.script() == wanted)
                                {
                                    found = runtime::script_host::state::self_of(logic);
                                    return false;
                                }
                                return true;
                            });
                return found;
            });
        type["scripts"] =
            runtime::scripting::function_member(type.lua_state(),
                                                [](const node_ref& self, sol::this_state state)
                                                {
                                                    sol::state_view lua{state};
                                                    sol::table selves = lua.create_table();
                                                    each_script(self.resolve(),
                                                                [&](const runtime::lua_behavior& logic)
                                                                {
                                                                    const sol::object logic_self =
                                                                        runtime::script_host::state::self_of(logic);
                                                                    if (logic_self.get_type() != sol::type::lua_nil)
                                                                    {
                                                                        selves.add(logic_self);
                                                                    }
                                                                    return true;
                                                                });
                                                    return selves;
                                                });
        type["add_script"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const node_ref& self, const std::string& path, const sol::optional<sol::table>& properties)
            { return add_script(self.resolve(), path, properties); });

        runtime::scripting::bind_node_components(type);

        type[sol::meta_function::equal_to] = [](const node_ref& a, const node_ref& b) { return a.handle == b.handle; };
        type[sol::meta_function::to_string] = [](const node_ref& self)
        {
            const runtime::node* target = self.get();
            return target != nullptr ? "node '" + label(*target) + "'" : std::string{"node <destroyed>"};
        };
    }

    void bind_scene(sol::table& types)
    {
        sol::usertype<scene_ref> type = types.new_usertype<scene_ref>("scene", sol::no_constructor);
        type["valid"] = runtime::scripting::function_member(type.lua_state(),
                                                            [](const scene_ref& self)
                                                            {
                                                                const runtime::node* root = self.root.get();
                                                                return root != nullptr && root->scene() != nullptr;
                                                            });
        type["root"] = sol::readonly_property([](const scene_ref& self) { return make_node_ref(self.resolve().root); });
        // scene::create_node links the node at the next deferred-command
        // drain when the parent's scene is being walked; destroy_node always
        // waits for it.
        type["create_node"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const scene_ref& self, sol::optional<std::string> name, sol::optional<node_ref> parent)
            {
                runtime::scene& scene = self.resolve();
                runtime::node* under = parent ? &parent->resolve() : nullptr;
                return make_node_ref(scene.create_node(core::string_id{name ? *name : std::string{}}, under));
            });
        type["destroy_node"] = runtime::scripting::function_member(type.lua_state(),
                                                                   [](const scene_ref& self, const node_ref& target)
                                                                   {
                                                                       runtime::scene& scene = self.resolve();
                                                                       runtime::node& doomed = target.resolve();
                                                                       if (&doomed == &scene.root)
                                                                       {
                                                                           raise("the scene root cannot be destroyed");
                                                                       }
                                                                       scene.destroy_node(doomed);
                                                                   });
        type["find"] =
            runtime::scripting::function_member(type.lua_state(),
                                                [](const scene_ref& self, const std::string& name)
                                                { return optional_ref(self.resolve().find(core::string_id{name})); });
        type[sol::meta_function::equal_to] = [](const scene_ref& a, const scene_ref& b) { return a.root == b.root; };
        type[sol::meta_function::to_string] = [](const scene_ref& self)
        {
            const runtime::node* root = self.root.get();
            return std::string{root != nullptr && root->scene() != nullptr ? "scene" : "scene <unloaded>"};
        };
    }

    // A local player index as a script holds it: input.player(n) hands one of these back rather than n itself,
    // so :action(name) and friends read naturally. Plain data — every player slot is always valid to query
    // (core::input::is_action_down and friends answer false/0 for one out of range), so unlike node_ref / scene_ref
    // this needs no liveness check.
    struct player_ref
    {
        int index{core::input::k_default_player};
    };

    // One binding string of an input.bind_action / input.bind_axis list, or for an axis a table holding the
    // string at [1] with an optional dead_zone and scale.
    core::action_binding action_binding_of(const sol::object& entry, const std::string& name)
    {
        if (entry.is<std::string>())
        {
            if (const auto binding = core::parse_action_binding(entry.as<std::string>()))
            {
                return *binding;
            }
            raise("input.bind_action('" + name + "'): '" + entry.as<std::string>() + "' is not a binding string");
        }
        raise("input.bind_action('" + name + "'): a binding is a string such as \"key:w\"");
    }

    core::axis_binding axis_binding_of(const sol::object& entry, const std::string& name)
    {
        std::string text;
        sol::optional<sol::table> tuning;
        if (entry.is<std::string>())
        {
            text = entry.as<std::string>();
        }
        else if (entry.is<sol::table>() && entry.as<sol::table>()[1].is<std::string>())
        {
            tuning = entry.as<sol::table>();
            text = (*tuning)[1].get<std::string>();
        }
        else
        {
            raise("input.bind_axis('" + name +
                  "'): a binding is a string such as \"gamepad_axis:right_x\", or a table holding one with "
                  "dead_zone and scale");
        }
        std::optional<core::axis_binding> binding = core::parse_axis_binding(text);
        if (!binding)
        {
            raise("input.bind_axis('" + name + "'): '" + text + "' is not a binding string");
        }
        if (tuning)
        {
            binding->dead_zone = (*tuning)["dead_zone"].get_or(binding->dead_zone);
            binding->scale = (*tuning)["scale"].get_or(binding->scale);
        }
        return *binding;
    }

    void bind_input(sol::state& lua, sol::table& types, core::input* source, const core::input_settings* settings)
    {
        sol::usertype<player_ref> player_type = types.new_usertype<player_ref>("input_player", sol::no_constructor);
        player_type["index"] = sol::readonly_property([](const player_ref& self) { return self.index; });
        player_type["action"] =
            runtime::scripting::function_member(player_type.lua_state(),
                                                [source](const player_ref& self, const std::string& name)
                                                { return source->is_action_down(self.index, name); });
        player_type["pressed"] =
            runtime::scripting::function_member(player_type.lua_state(),
                                                [source](const player_ref& self, const std::string& name)
                                                { return source->was_action_pressed(self.index, name); });
        player_type["released"] =
            runtime::scripting::function_member(player_type.lua_state(),
                                                [source](const player_ref& self, const std::string& name)
                                                { return source->was_action_released(self.index, name); });
        player_type["axis"] = runtime::scripting::function_member(
            player_type.lua_state(),
            [source](const player_ref& self, const std::string& name) { return source->get_axis(self.index, name); });
        player_type["assign_gamepad"] =
            runtime::scripting::function_member(player_type.lua_state(),
                                                [source](const player_ref& self, std::uint32_t gamepad_id)
                                                { return source->assign_gamepad(gamepad_id, self.index); });
        player_type["unassign_gamepad"] =
            runtime::scripting::function_member(player_type.lua_state(),
                                                [source](const player_ref& self)
                                                {
                                                    core::input& in = *source;
                                                    if (const auto gamepad_id = in.player_gamepad(self.index))
                                                    {
                                                        in.unassign_gamepad(*gamepad_id);
                                                    }
                                                });
        player_type["gamepad_id"] = runtime::scripting::function_member(
            player_type.lua_state(),
            [source](const player_ref& self) -> sol::optional<std::uint32_t>
            {
                const auto gamepad_id = source->player_gamepad(self.index);
                return gamepad_id ? sol::optional<std::uint32_t>{*gamepad_id} : sol::nullopt;
            });
        // The capture runs synchronously inside the native raw-input handler that satisfies it (see
        // core::input::listen_for_next_input), long after this call — and possibly this script's own
        // lua_State — may be gone, so this takes no Lua callback; poll listening() instead.
        player_type["listen"] =
            runtime::scripting::function_member(player_type.lua_state(),
                                                [source](const player_ref& self, const std::string& name, bool is_axis)
                                                { source->listen_for_next_input(self.index, name, is_axis); });
        player_type["listening"] = runtime::scripting::function_member(
            player_type.lua_state(), [source](const player_ref&) { return source->is_listening(); });
        player_type["cancel_listen"] = runtime::scripting::function_member(
            player_type.lua_state(), [source](const player_ref&) { source->cancel_listen(); });
        player_type["reset_bindings"] = runtime::scripting::function_member(
            player_type.lua_state(), [source](const player_ref& self) { source->reset_bindings(self.index); });

        sol::table input = lua.create_named_table("input");
        input["is_action_down"] = [source](const std::string& name) { return source->is_action_down(name); };
        // The prompt for an action: the icon of the control the player uses for it, on the device used last.
        input["prompt"] = [source](const std::string& name, sol::optional<int> player)
        { return source->prompt(player.value_or(0), name); };
        input["last_device"] = [source](sol::optional<int> player)
        {
            const core::last_input_device last = source->last_device(player.value_or(0));
            return std::make_tuple(
                std::string{last.device == core::input_device::gamepad ? "gamepad" : "keyboard_mouse"},
                std::string{core::gamepad_family_name(last.family)});
        };
        input["was_action_pressed"] = [source](const std::string& name) { return source->was_action_pressed(name); };
        input["was_action_released"] = [source](const std::string& name) { return source->was_action_released(name); };
        input["get_axis"] = [source](const std::string& name) { return source->get_axis(name); };
        input["mouse_position"] = [source] { return source->mouse_position(); };
        input["mouse_delta"] = [source] { return source->mouse_delta(); };
        input["mouse_wheel_delta"] = [source] { return source->mouse_wheel_delta(); };
        // The fingers on the window during the last frame, each a table: id, position, delta, pressed, released.
        input["touches"] = [source](sol::this_state state)
        {
            sol::state_view view{state};
            sol::table list = view.create_table();
            for (const core::touch_point& touch : source->touches())
            {
                list.add(view.create_table_with("id",
                                                touch.id,
                                                "position",
                                                touch.position,
                                                "delta",
                                                touch.delta,
                                                "pressed",
                                                touch.pressed,
                                                "released",
                                                touch.released));
            }
            return list;
        };
        input["touch_drives_mouse"] = [source] { return source->touch_drives_mouse(); };
        input["set_touch_drives_mouse"] = [source](bool drives) { source->set_touch_drives_mouse(drives); };
        // A binding list of settings.json's input.bindings that names the action or axis replaces this one, as it
        // does a native bind_action's.
        input["bind_action"] = [source](const std::string& name, const sol::table& list)
        {
            std::vector<core::action_binding> bindings;
            for (std::size_t i = 1; i <= list.size(); ++i)
            {
                bindings.push_back(action_binding_of(list[i], name));
            }
            source->bind_action(name, std::span<const core::action_binding>{bindings});
        };
        input["bind_axis"] = [source](const std::string& name, const sol::table& list)
        {
            std::vector<core::axis_binding> bindings;
            for (std::size_t i = 1; i <= list.size(); ++i)
            {
                bindings.push_back(axis_binding_of(list[i], name));
            }
            source->bind_axis(name, std::span<const core::axis_binding>{bindings});
        };
        // Read on every call, so a change to the settings applies at once.
        input["mouse_sensitivity"] = [settings]
        { return settings != nullptr ? settings->mouse_sensitivity : core::input_settings{}.mouse_sensitivity; };
        input["mouse_reversed"] = [settings]
        { return settings != nullptr ? settings->mouse_reversed : core::input_settings{}.mouse_reversed; };

        input["max_players"] = [source] { return source->max_players(); };
        input["player"] = [source](int index) -> player_ref
        {
            if (index < 0 || index >= source->max_players())
            {
                raise("input.player: " + std::to_string(index) + " is out of range (max_players() is " +
                      std::to_string(source->max_players()) + ")");
            }
            return player_ref{index};
        };
        input["assign_keyboard"] = [source](int player) { source->assign_keyboard(player); };
        input["assign_mouse"] = [source](int player) { source->assign_mouse(player); };
        input["keyboard_player"] = [source] { return source->keyboard_player(); };
        input["mouse_player"] = [source] { return source->mouse_player(); };
        // Every player's rebinds, written where the engine reads them back at start.
        input["save_bindings"] = [source]
        {
            const std::filesystem::path file = runtime::input_bindings_file();
            return !file.empty() && source->save_user_bindings(file);
        };
    }

    // The type of the one "time" value: a handle to the engine clock that
    // holds nothing itself, so every read sees the clock as it is.
    struct time_ref
    {
    };

    void bind_time(sol::state& lua, sol::table& types, core::time* clock)
    {
        sol::usertype<time_ref> type = types.new_usertype<time_ref>("time", sol::no_constructor);
        type["delta"] = sol::readonly_property([clock](const time_ref&) { return clock->delta_time(); });
        type["unscaled_delta"] =
            sol::readonly_property([clock](const time_ref&) { return clock->unscaled_delta_time(); });
        type["fixed_delta"] = sol::readonly_property([clock](const time_ref&) { return clock->fixed_delta_time(); });
        type["total"] = sol::readonly_property([clock](const time_ref&) { return clock->total_time(); });
        type["scale"] = sol::property([clock](const time_ref&) { return clock->time_scale(); },
                                      [clock](const time_ref&, double scale) { clock->set_time_scale(scale); });
        type["paused"] = sol::property([clock](const time_ref&) { return clock->is_paused(); },
                                       [clock](const time_ref&, bool paused) { clock->set_paused(paused); });
        lua["time"] = time_ref{};
    }

    // log.<level>(...): the arguments joined as print joins them, logged
    // under the "script" category with the calling script's file and line.
    // Lua API only, so an error from a __tostring cannot skip a destructor.
    int log_at(lua_State* state, core::logging::verbosity level)
    {
        const int count = lua_gettop(state);
        luaL_Buffer buffer;
        luaL_buffinit(state, &buffer);
        for (int argument = 1; argument <= count; ++argument)
        {
            if (argument > 1)
            {
                luaL_addchar(&buffer, '\t');
            }
            luaL_tolstring(state, argument, nullptr);
            luaL_addvalue(&buffer);
        }
        luaL_pushresult(&buffer);

        lua_Debug caller{};
        const char* file = "?";
        unsigned line = 0;
        if (lua_getstack(state, 1, &caller) != 0 && lua_getinfo(state, "Sl", &caller) != 0)
        {
            file = caller.short_src;
            line = caller.currentline > 0 ? static_cast<unsigned>(caller.currentline) : 0;
        }
        core::logging::message(level, "script", file, line, "%s", lua_tostring(state, -1));
        return 0;
    }

    int log_info(lua_State* state)
    {
        return log_at(state, core::logging::verbosity::info);
    }

    int log_warn(lua_State* state)
    {
        return log_at(state, core::logging::verbosity::warn);
    }

    int log_error(lua_State* state)
    {
        return log_at(state, core::logging::verbosity::error);
    }

    void bind_log(sol::state& lua)
    {
        lua_State* raw = lua.lua_state();
        lua_newtable(raw);
        lua_pushcfunction(raw, &log_info);
        lua_setfield(raw, -2, "info");
        lua_pushcfunction(raw, &log_warn);
        lua_setfield(raw, -2, "warn");
        lua_pushcfunction(raw, &log_error);
        lua_setfield(raw, -2, "error");
        lua_setglobal(raw, "log");
        // print writes to the log too, rather than to a console nobody reads.
        lua_pushcfunction(raw, &log_info);
        lua_setglobal(raw, "print");
    }
} // namespace

runtime::node& runtime::scripting::node_ref::resolve() const
{
    node* target = get();
    if (target == nullptr)
    {
        raise("the node has been destroyed");
    }
    return *target;
}

runtime::scripting::node_ref runtime::scripting::make_node_ref(node& target)
{
    return node_ref{target.handle()};
}

runtime::scene& runtime::scripting::scene_ref::resolve() const
{
    node* root_node = root.get();
    runtime::scene* scene = root_node != nullptr ? root_node->scene() : nullptr;
    if (scene == nullptr)
    {
        raise("the scene has been unloaded");
    }
    return *scene;
}

void runtime::scripting::bind_world(sol::state& lua,
                                    core::input& input,
                                    core::time& clock,
                                    const core::input_settings* settings)
{
    // The handle types are not globals (a script cannot make one); their
    // tables are kept in the registry, beside the metatables sol2 puts there.
    sol::table types = lua.create_table();
    bind_node(types);
    bind_scene(types);
    bind_light(types);
    bind_camera(types);
    bind_decal(types);
    bind_volume(types);
    bind_fluid(types);
    bind_hair(types);
    bind_terrain(types);
    bind_foliage(types);
    bind_water(types);
    bind_reflection_probe(types);
    bind_irradiance_volume(types);
#if ALPHA_WITH_PHYSICS
    bind_rigidbody(types);
    bind_character_controller(types);
    bind_joint(types);
    bind_ragdoll(types);
    bind_destructible(types);
    bind_soft_body(types);
    bind_buoyancy(types);
#endif
#if ALPHA_WITH_AUDIO
    bind_audio_source(types);
    bind_audio_event(types);
#endif
    bind_components(lua, types);
    bind_input(lua, types, &input, settings);
    bind_time(lua, types, &clock);
    lua.registry()["alphaengine.script_types"] = types;

    bind_log(lua);
}
