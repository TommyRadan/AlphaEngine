// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file component_types.cpp
 * @brief Registers the built-in components, and the material descriptions a
 *        mesh component's material is saved as, with the type registry
 *        (runtime/reflection.hpp) under the names scene files use.
 *
 * - @c "camera": projection (none / perspective / orthographic), its
 *   parameters, priority, the main flag and the camera's local offset under
 *   the node, and a perspective camera's lens (rendering_engine::lens_settings:
 *   the depth-of-field flag, the focus distance, the f-number, the focal
 *   length in millimetres and the aperture's blades and their rotation). The
 *   aspect ratio follows the drawable and is not saved.
 * - @c "decal": the box's size, the albedo, normal and surface maps as asset
 *   references, the tint, the strengths it blends each channel with, the
 *   roughness and metalness it writes, the sort order, the angle and
 *   distance fades and the enabled flag. The decal is placed by its node.
 * - @c "light": kind (none / ambient / directional / point / spot), colour,
 *   intensity, shadow casting, range, attenuation and cone angles. The light
 *   is placed by its node, so it has no position or direction of its own.
 * - @c "particles": the particle effect as an asset reference (its
 *   @c .particles.json file), whether it plays as it attaches, the effect's
 *   particle budget and its seed. The effect is placed by its node; its
 *   parameters start from the effect's defaults.
 * - @c "mesh": the mesh as an asset reference (runtime/scene_assets.hpp)
 *   and the material as an object — @c "standard", @c "phong",
 *   @c "basic" or @c "graph" (an instance of a material graph's template,
 *   runtime::graph_material_description), each a description of the
 *   material's settings that a load turns into an instance, shared with
 *   every live mesh whose material was built from an identical
 *   description. Both are held as the shared mesh and material, which a
 *   clone shares.
 * - @c "terrain": the heightmap and the splat map as asset references
 *   (each a GUID or a path), the side and height scale in metres, each
 *   layer's albedo as an asset reference and its tint, the layers' scales
 *   and roughness, the distance its tiles split at and the shadow flag.
 *   The terrain is placed by its node.
 * - @c "scatter": the placement rule (assets/scatter.hpp: the spacing,
 *   jitter, density, layer weights, height and slope limits in metres and
 *   degrees, scale range, random yaw, alignment to the normal, sink and
 *   seed), the most copies drawn, the mesh as an asset reference, the
 *   material as a @c "standard" description (drawn instanced), the mask and
 *   the baked placements as asset references. The copies are placed by the
 *   terrain's node.
 * - @c "renderable" and @c "ui_element": registered so they have names,
 *   but what they hold (a mesh source or a UI element built in code) has
 *   no data form yet, so a populated one is saved as a placeholder and left
 *   off a clone.
 * - @c "animator": the skeleton and clips (@c "rig") and the state machine
 *   and playback (@c "playback") as handle fields, which a clone copies;
 *   they come from an imported model and have no data form yet, so a
 *   populated animator is saved as a placeholder.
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
 * - @c "navmesh": the agent a scene's navigation mesh is built for and its
 *   voxel and tile sizes; @c "nav_agent": an agent's radius, height, speed,
 *   acceleration and whether it avoids the others (its destination is not
 *   saved); @c "nav_link": a link's end, radius and direction.
 * - @c "perception": how its node sees (range, field of view, eye height,
 *   the layers that block sight) and hears, how long it remembers, how
 *   often it looks and the blackboard keys it writes; @c "perceivable": the
 *   height a seer looks at; what is perceived is not saved.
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
 * - @c "audio_source": the clip as a VFS path and how it plays;
 *   @c "audio_listener" has no settings.
 * - @c "behavior_tree": the tree as an asset reference (a @c .btree.json)
 *   and whether it runs; its blackboard and running nodes are not saved.
 * - @c "sequence_player": the sequence as an asset reference (a
 *   @c .sequence.json), whether it plays from its first frame, whether it
 *   loops and its speed; where it is in the sequence is not saved.
 * - @c "save": marks its node as part of save games, with its save key and
 *   whether the pose and the active flag are saved
 *   (runtime/components/save_component.hpp).
 * - @c "streaming_source": the radius, in metres, a streamed world loads
 *   its cells within (runtime/components/streaming_source_component.hpp).
 * - @c "replicated" (with the engine's networking): the properties a
 *   server replicates of its node, its authority (@c "server" or
 *   @c "owner"), its owner's client id, priority and relevancy distance,
 *   and whether a client eases it; its network id is not saved
 *   (runtime/replication/replicated_component.hpp).
 * - @c "pawn": the player that possesses it as the game starts, how fast it
 *   walks, jumps and turns (in degrees per second), whether it walks
 *   relative to the gameplay camera and its jump action; the input it is
 *   handed is not saved. @c "spawn_point": the player it is reserved for,
 *   its tag and whether it is enabled. @c "game_mode": the prefab players
 *   spawn as, as an asset reference (a @c .prefab.json), and how many
 *   players the mode starts with (runtime/gameplay/game_framework.hpp).
 */

#include <runtime/components/component_types.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <variant>
#include <vector>

#include <alpha/config.hpp>
#include <assets/material_graph.hpp>
#include <core/audio/audio.hpp>
#include <core/audio/audio_clip.hpp>
#include <core/log.hpp>
#include <core/math/math.hpp>
#include <core/os/os.hpp>
#include <rendering_engine/camera/camera_settings.hpp>
#include <rendering_engine/camera/lens_settings.hpp>
#include <rendering_engine/camera/orthographic_camera.hpp>
#include <rendering_engine/camera/perspective_camera.hpp>
#include <rendering_engine/lighting/ambient_light.hpp>
#include <rendering_engine/lighting/directional_light.hpp>
#include <rendering_engine/lighting/disc_light.hpp>
#include <rendering_engine/lighting/point_light.hpp>
#include <rendering_engine/lighting/rect_light.hpp>
#include <rendering_engine/lighting/spot_light.hpp>
#include <rendering_engine/lighting/tube_light.hpp>
#include <rendering_engine/materials/basic_material.hpp>
#include <rendering_engine/materials/material.hpp>
#include <rendering_engine/materials/material_template.hpp>
#include <rendering_engine/materials/phong_material.hpp>
#include <rendering_engine/renderer.hpp>
#include <rendering_engine/resources/mesh_asset.hpp>
#include <runtime/components/animator_component.hpp>
#include <runtime/components/audio_event_component.hpp>
#include <runtime/components/audio_listener_component.hpp>
#include <runtime/components/audio_reverb_zone_component.hpp>
#include <runtime/components/audio_source_component.hpp>
#include <runtime/components/behavior_component.hpp>
#include <runtime/components/behavior_tree_component.hpp>
#include <runtime/components/camera_component.hpp>
#include <runtime/components/character_controller_component.hpp>
#include <runtime/components/collider_component.hpp>
#include <runtime/components/decal_component.hpp>
#include <runtime/components/destructible_component.hpp>
#include <runtime/components/game_mode_component.hpp>
#include <runtime/components/irradiance_volume_component.hpp>
#include <runtime/components/joint_component.hpp>
#include <runtime/components/light_component.hpp>
#include <runtime/components/mesh_component.hpp>
#include <runtime/components/nav_agent_component.hpp>
#include <runtime/components/nav_link_component.hpp>
#include <runtime/components/navmesh_component.hpp>
#include <runtime/components/particle_component.hpp>
#include <runtime/components/pawn_component.hpp>
#include <runtime/components/perception_component.hpp>
#include <runtime/components/placeholder_component.hpp>
#include <runtime/components/prefab_instance_component.hpp>
#include <runtime/components/ragdoll_component.hpp>
#include <runtime/components/reflection_probe_component.hpp>
#include <runtime/components/renderable_component.hpp>
#include <runtime/components/rigidbody_component.hpp>
#include <runtime/components/save_component.hpp>
#include <runtime/components/sequence_player_component.hpp>
#include <runtime/components/spawn_point_component.hpp>
#include <runtime/components/streaming_source_component.hpp>
#if ALPHA_WITH_NETWORKING
#include <runtime/replication/replicated_component.hpp>
#endif
#include <runtime/components/scatter_component.hpp>
#include <runtime/components/terrain_component.hpp>
#include <runtime/components/ui_element_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/engine_settings.hpp>
#include <runtime/reflection.hpp>
#include <runtime/scene_assets.hpp>

namespace
{
    namespace math = core::math;
    using runtime::camera_component;
    using runtime::decal_component;
    using runtime::graph_material_description;
    using runtime::light_component;
    using runtime::mesh_component;
    using runtime::particle_component;
    using runtime::standard_material_description;

    // A saved rotation is restored bit for bit; one further than this from
    // unit length (hand-written) is normalised instead.
    constexpr float k_unit_tolerance = 1e-4f;

    void restore_rotation(core::transform& target, const math::quat& rotation)
    {
        const float length = std::sqrt(rotation.w * rotation.w + rotation.x * rotation.x + rotation.y * rotation.y +
                                       rotation.z * rotation.z);
        if (std::abs(length - 1.0f) <= k_unit_tolerance)
        {
            target.set_quaternion_exact(rotation);
        }
        else
        {
            target.set_quaternion(rotation);
        }
    }

    enum class projection : uint8_t
    {
        none,
        perspective,
        orthographic,
    };

    const rendering_engine::perspective_camera* perspective_of(const camera_component& component)
    {
        return dynamic_cast<const rendering_engine::perspective_camera*>(component.get());
    }

    const rendering_engine::orthographic_camera* orthographic_of(const camera_component& component)
    {
        return dynamic_cast<const rendering_engine::orthographic_camera*>(component.get());
    }

    projection projection_of(const camera_component& component)
    {
        if (perspective_of(component) != nullptr)
        {
            return projection::perspective;
        }
        if (orthographic_of(component) != nullptr)
        {
            return projection::orthographic;
        }
        return projection::none;
    }

    bool is_perspective(const camera_component& component)
    {
        return perspective_of(component) != nullptr;
    }

    bool is_orthographic(const camera_component& component)
    {
        return orthographic_of(component) != nullptr;
    }

    bool has_camera(const camera_component& component)
    {
        return component.get() != nullptr;
    }

    // A camera of @p kind with the configured field of view of the engine
    // with @p services (the compiled defaults without one); the world it
    // attaches to keeps its aspect in step with the drawable.
    std::unique_ptr<rendering_engine::camera> make_camera(projection kind, const runtime::engine_services* services)
    {
        switch (kind)
        {
        case projection::perspective:
        {
            static const runtime::engine_settings defaults{};
            const bool has_engine = services != nullptr && services->settings != nullptr;
            const runtime::engine_settings& settings = has_engine ? *services->settings : defaults;
            const float reported = services != nullptr && services->renderer != nullptr
                                       ? services->renderer->world().drawable_aspect()
                                       : 0.0f;
            return std::make_unique<rendering_engine::perspective_camera>(
                rendering_engine::field_of_view_radians(settings.camera),
                reported > 0.0f ? reported : settings.window.aspect_ratio());
        }
        case projection::orthographic:
            return std::make_unique<rendering_engine::orthographic_camera>();
        case projection::none:
            break;
        }
        return nullptr;
    }

    bool set_projection(camera_component& component, projection kind, const runtime::engine_services* services)
    {
        if (kind != projection::none && kind != projection::perspective && kind != projection::orthographic)
        {
            return false;
        }
        if (kind != projection_of(component) || (kind == projection::none && component.get() != nullptr))
        {
            component = camera_component{make_camera(kind, services)};
        }
        return true;
    }

    float near_clip_of(const camera_component& component)
    {
        if (const auto* perspective = perspective_of(component))
        {
            return perspective->get_near_clip();
        }
        const auto* orthographic = orthographic_of(component);
        return orthographic != nullptr ? orthographic->get_near_clip() : 0.0f;
    }

    void set_near_clip(camera_component& component, float value)
    {
        if (auto* perspective = dynamic_cast<rendering_engine::perspective_camera*>(component.get()))
        {
            perspective->set_near_clip(value);
        }
        else if (auto* orthographic = dynamic_cast<rendering_engine::orthographic_camera*>(component.get()))
        {
            orthographic->set_near_clip(value);
        }
    }

    float far_clip_of(const camera_component& component)
    {
        if (const auto* perspective = perspective_of(component))
        {
            return perspective->get_far_clip();
        }
        const auto* orthographic = orthographic_of(component);
        return orthographic != nullptr ? orthographic->get_far_clip() : 0.0f;
    }

    void set_far_clip(camera_component& component, float value)
    {
        if (auto* perspective = dynamic_cast<rendering_engine::perspective_camera*>(component.get()))
        {
            perspective->set_far_clip(value);
        }
        else if (auto* orthographic = dynamic_cast<rendering_engine::orthographic_camera*>(component.get()))
        {
            orthographic->set_far_clip(value);
        }
    }

    const rendering_engine::lens_settings& lens_of(const camera_component& component)
    {
        return component.get()->lens();
    }

    // Changes the camera's lens by @p edit through camera::set_lens, which
    // holds each setting to its range.
    template<typename Edit>
    void edit_lens(camera_component& component, Edit edit)
    {
        rendering_engine::lens_settings lens = component.get()->lens();
        edit(lens);
        component.get()->set_lens(lens);
    }

    enum class light_kind : uint8_t
    {
        none,
        ambient,
        directional,
        point,
        spot,
        rect,
        disc,
        tube,
    };

    light_kind kind_of(const light_component& component)
    {
        const rendering_engine::light* light = component.get();
        if (light == nullptr)
        {
            return light_kind::none;
        }
        switch (light->type())
        {
        case rendering_engine::light_type::ambient:
            return light_kind::ambient;
        case rendering_engine::light_type::directional:
            return light_kind::directional;
        case rendering_engine::light_type::point:
            return light_kind::point;
        case rendering_engine::light_type::spot:
            return light_kind::spot;
        case rendering_engine::light_type::rect:
            return light_kind::rect;
        case rendering_engine::light_type::disc:
            return light_kind::disc;
        case rendering_engine::light_type::tube:
            return light_kind::tube;
        }
        return light_kind::none;
    }

    std::unique_ptr<rendering_engine::light> make_light(light_kind kind)
    {
        switch (kind)
        {
        case light_kind::ambient:
            return std::make_unique<rendering_engine::ambient_light>();
        case light_kind::directional:
            return std::make_unique<rendering_engine::directional_light>();
        case light_kind::point:
            return std::make_unique<rendering_engine::point_light>();
        case light_kind::spot:
            return std::make_unique<rendering_engine::spot_light>();
        case light_kind::rect:
            return std::make_unique<rendering_engine::rect_light>();
        case light_kind::disc:
            return std::make_unique<rendering_engine::disc_light>();
        case light_kind::tube:
            return std::make_unique<rendering_engine::tube_light>();
        case light_kind::none:
            break;
        }
        return nullptr;
    }

    bool set_light_kind(light_component& component, light_kind kind)
    {
        if (kind > light_kind::tube)
        {
            return false;
        }
        if (kind == kind_of(component))
        {
            return true;
        }
        // construct_only (below): this field is only ever set before the
        // component attaches, so the fresh light built here is unattached
        // like the one it replaces, and on_attach registers whichever one
        // is left when the component is actually added to a node.
        std::unique_ptr<rendering_engine::light> fresh = make_light(kind);
        if (fresh != nullptr && component.get() != nullptr)
        {
            fresh->color = component.get()->color;
            fresh->intensity = component.get()->intensity;
        }
        component = light_component{std::move(fresh)};
        return true;
    }

    bool has_light(const light_component& component)
    {
        return component.get() != nullptr;
    }

    bool is_point_or_spot(const light_component& component)
    {
        const light_kind kind = kind_of(component);
        return kind == light_kind::point || kind == light_kind::spot;
    }

    bool casts_shadows(const light_component& component)
    {
        const light_kind kind = kind_of(component);
        return kind != light_kind::none && kind != light_kind::ambient;
    }

    bool is_spot(const light_component& component)
    {
        return kind_of(component) == light_kind::spot;
    }

    template<typename Light>
    Light* light_as(const light_component& component)
    {
        return dynamic_cast<Light*>(component.get());
    }

    bool has_range(const light_component& component)
    {
        const light_kind kind = kind_of(component);
        return kind != light_kind::none && kind != light_kind::ambient && kind != light_kind::directional;
    }

    bool is_rect(const light_component& component)
    {
        return kind_of(component) == light_kind::rect;
    }

    bool is_tube(const light_component& component)
    {
        return kind_of(component) == light_kind::tube;
    }

    bool is_disc_or_tube(const light_component& component)
    {
        const light_kind kind = kind_of(component);
        return kind == light_kind::disc || kind == light_kind::tube;
    }

    bool is_rect_or_disc(const light_component& component)
    {
        const light_kind kind = kind_of(component);
        return kind == light_kind::rect || kind == light_kind::disc;
    }

    // The range of a point, spot or area light; each declares its own.
    float* range_of(const light_component& component)
    {
        rendering_engine::light* light = component.get();
        switch (kind_of(component))
        {
        case light_kind::point:
            return &static_cast<rendering_engine::point_light*>(light)->range;
        case light_kind::spot:
            return &static_cast<rendering_engine::spot_light*>(light)->range;
        case light_kind::rect:
            return &static_cast<rendering_engine::rect_light*>(light)->range;
        case light_kind::disc:
            return &static_cast<rendering_engine::disc_light*>(light)->range;
        case light_kind::tube:
            return &static_cast<rendering_engine::tube_light*>(light)->range;
        default:
            return nullptr;
        }
    }

    // A disc's or a tube's radius.
    float* radius_of(const light_component& component)
    {
        if (auto* disc = light_as<rendering_engine::disc_light>(component))
        {
            return &disc->radius;
        }
        auto* tube = light_as<rendering_engine::tube_light>(component);
        return tube != nullptr ? &tube->radius : nullptr;
    }

    // A rect's or a disc's sidedness.
    bool* two_sided_of(const light_component& component)
    {
        if (auto* rect = light_as<rendering_engine::rect_light>(component))
        {
            return &rect->two_sided;
        }
        auto* disc = light_as<rendering_engine::disc_light>(component);
        return disc != nullptr ? &disc->two_sided : nullptr;
    }

    // The shadow flag of a light kind that casts one; each declares its own.
    bool* cast_shadow_flag(const light_component& component)
    {
        rendering_engine::light* light = component.get();
        switch (kind_of(component))
        {
        case light_kind::directional:
            return &static_cast<rendering_engine::directional_light*>(light)->cast_shadow;
        case light_kind::point:
            return &static_cast<rendering_engine::point_light*>(light)->cast_shadow;
        case light_kind::spot:
            return &static_cast<rendering_engine::spot_light*>(light)->cast_shadow;
        case light_kind::rect:
            return &static_cast<rendering_engine::rect_light*>(light)->cast_shadow;
        case light_kind::disc:
            return &static_cast<rendering_engine::disc_light*>(light)->cast_shadow;
        case light_kind::tube:
            return &static_cast<rendering_engine::tube_light*>(light)->cast_shadow;
        default:
            return nullptr;
        }
    }

    bool cast_shadow_of(const light_component& component)
    {
        const bool* flag = cast_shadow_flag(component);
        return flag != nullptr && *flag;
    }

    void set_cast_shadow(light_component& component, bool cast)
    {
        if (bool* flag = cast_shadow_flag(component))
        {
            *flag = cast;
        }
    }

    // A float both point and spot lights declare (neither inherits it from
    // the other).
    void add_attenuation_field(runtime::type_builder<light_component>& type,
                               std::string name,
                               float rendering_engine::point_light::*point_member,
                               float rendering_engine::spot_light::*spot_member)
    {
        type.field(
                std::move(name),
                [point_member, spot_member](const light_component& component)
                {
                    if (const auto* point = light_as<rendering_engine::point_light>(component))
                    {
                        return point->*point_member;
                    }
                    const auto* spot = light_as<rendering_engine::spot_light>(component);
                    return spot != nullptr ? spot->*spot_member : 0.0f;
                },
                [point_member, spot_member](light_component& component, float value)
                {
                    if (auto* point = light_as<rendering_engine::point_light>(component))
                    {
                        point->*point_member = value;
                    }
                    else if (auto* spot = light_as<rendering_engine::spot_light>(component))
                    {
                        spot->*spot_member = value;
                    }
                })
            .when(is_point_or_spot);
    }

    // The settings a "phong" material carries in a scene file; each mesh
    // that names one draws with an instance of its own.
    struct phong_description
    {
        core::math::vec4 diffuse{1.0f, 1.0f, 1.0f, 1.0f};
        core::math::vec4 specular{1.0f, 1.0f, 1.0f, 1.0f};
        float shininess{32.0f};
    };

    // The settings a "basic" material carries in a scene file.
    struct basic_description
    {
        core::math::vec4 color{1.0f, 1.0f, 1.0f, 1.0f};
    };

    // An 8-bit colour as the [0, 1] components a description stores, and back.
    core::math::vec4 to_components(const assets::color& color)
    {
        return core::math::vec4{static_cast<float>(color.r) / 255.0f,
                                static_cast<float>(color.g) / 255.0f,
                                static_cast<float>(color.b) / 255.0f,
                                static_cast<float>(color.a) / 255.0f};
    }

    assets::color to_color(const core::math::vec4& components)
    {
        const auto channel = [](float value)
        { return static_cast<uint8_t>(std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f)); };
        return assets::color{
            channel(components.x), channel(components.y), channel(components.z), channel(components.w)};
    }

    const runtime::type_info* material_type(const std::string& name)
    {
        const runtime::type_info* type = runtime::default_type_registry().find(name);
        return type != nullptr && type->category == runtime::type_category::object ? type : nullptr;
    }

    // A handle that points at @p material without owning it.
    std::shared_ptr<rendering_engine::material> borrowed(rendering_engine::material* material)
    {
        return std::shared_ptr<rendering_engine::material>{std::shared_ptr<rendering_engine::material>{}, material};
    }

    runtime::object_value describe_material(const rendering_engine::material* material)
    {
        if (material == nullptr)
        {
            return {};
        }
        const std::string& template_name = material->get_template().name();
        if (const standard_material_description* description = runtime::find_material_description(*material))
        {
            return material_type("standard")->snapshot(description);
        }
        if (const graph_material_description* description = runtime::find_graph_material_description(*material))
        {
            return material_type("graph")->snapshot(description);
        }
        if (template_name == "standard")
        {
            // Only the shared params and the keywords' vertex-layout flags
            // can be read back from an instance built in code; the rest stays
            // at the standard defaults.
            using rendering_engine::keyword_bit;
            using rendering_engine::material_keyword;
            standard_material_description fallback;
            fallback.params = material->params();
            fallback.tangents = (material->keywords() & keyword_bit(material_keyword::has_tangents)) != 0;
            fallback.skinned = (material->keywords() & keyword_bit(material_keyword::skinned)) != 0;
            return material_type("standard")->snapshot(&fallback);
        }
        if (const auto* phong = dynamic_cast<const rendering_engine::phong_material*>(material))
        {
            phong_description description;
            description.diffuse = to_components(phong->diffuse());
            description.specular = to_components(phong->specular());
            description.shininess = phong->shininess();
            return material_type("phong")->snapshot(&description);
        }
        if (const auto* basic = dynamic_cast<const rendering_engine::basic_material*>(material))
        {
            basic_description description;
            description.color = to_components(basic->color());
            return material_type("basic")->snapshot(&description);
        }
        if (const runtime::type_info* type = material_type(template_name))
        {
            const std::shared_ptr<void> defaults = type->create();
            return type->snapshot(defaults.get());
        }
        runtime::object_value unknown;
        unknown.type = template_name;
        return unknown;
    }

    // A live material built from a description with the key @p key, or the one @p make builds, which is then
    // shared under that key until its last holder lets go: what acquire_standard_material does for a standard
    // material, for the built-in types whose settings are the description alone.
    template<typename Make>
    std::shared_ptr<rendering_engine::material> shared_material(const std::string& key, Make make)
    {
        static std::unordered_map<std::string, std::weak_ptr<rendering_engine::material>> live;
        if (const auto found = live.find(key); found != live.end())
        {
            if (std::shared_ptr<rendering_engine::material> held = found->second.lock())
            {
                return held;
            }
        }
        std::shared_ptr<rendering_engine::material> made = make();
        if (made != nullptr)
        {
            live[key] = made;
        }
        return made;
    }

    // The description key of a colour: its 8-bit channels, which is all a material keeps of it.
    std::string color_key(const core::math::vec4& components)
    {
        const assets::color color = to_color(components);
        return std::to_string(color.r) + "," + std::to_string(color.g) + "," + std::to_string(color.b) + "," +
               std::to_string(color.a);
    }

    std::shared_ptr<rendering_engine::material> build_material(const runtime::object_value& value,
                                                               const runtime::engine_services* services)
    {
        if (services == nullptr || services->renderer == nullptr)
        {
            LOG_WRN("runtime::mesh_component: no renderer to build a '%s' material with", value.type.c_str());
            return nullptr;
        }
        if (value.type == "standard")
        {
            standard_material_description description;
            if (!material_type("standard")->apply(&description, value, services))
            {
                return nullptr;
            }
            return runtime::acquire_standard_material(*services->renderer, description, services->assets);
        }
        if (value.type == "graph")
        {
            graph_material_description description;
            if (!material_type("graph")->apply(&description, value, services))
            {
                return nullptr;
            }
            return runtime::acquire_graph_material(
                *services->renderer, description, services->assets, services->asset_database);
        }
        rendering_engine::material_library& materials = services->renderer->materials();
        if (value.type == "phong")
        {
            phong_description description;
            if (!material_type("phong")->apply(&description, value, services))
            {
                return nullptr;
            }
            char shininess[32];
            std::snprintf(shininess, sizeof(shininess), "%.9g", static_cast<double>(description.shininess));
            return shared_material("phong:" + color_key(description.diffuse) + ":" + color_key(description.specular) +
                                       ":" + shininess,
                                   [&]() -> std::shared_ptr<rendering_engine::material>
                                   {
                                       std::shared_ptr<rendering_engine::phong_material> phong =
                                           materials.create_material_as<rendering_engine::phong_material>("phong");
                                       if (phong != nullptr)
                                       {
                                           phong->set_diffuse(to_color(description.diffuse));
                                           phong->set_specular(to_color(description.specular));
                                           phong->set_shininess(description.shininess);
                                       }
                                       return phong;
                                   });
        }
        if (value.type == "basic")
        {
            basic_description description;
            if (!material_type("basic")->apply(&description, value, services))
            {
                return nullptr;
            }
            return shared_material("basic:" + color_key(description.color),
                                   [&]() -> std::shared_ptr<rendering_engine::material>
                                   {
                                       std::shared_ptr<rendering_engine::basic_material> basic =
                                           materials.create_material_as<rendering_engine::basic_material>("basic");
                                       if (basic != nullptr)
                                       {
                                           basic->set_color(to_color(description.color));
                                       }
                                       return basic;
                                   });
        }
        LOG_WRN("runtime::mesh_component: no material type named '%s'", value.type.c_str());
        return nullptr;
    }

    // The material @p component draws with, as a handle to rebuild it with.
    std::shared_ptr<rendering_engine::material> material_handle(const mesh_component& component)
    {
        return component.owned_material() != nullptr ? component.owned_material() : borrowed(component.material());
    }

    std::string mesh_reference_of(const std::shared_ptr<rendering_engine::mesh_asset>& mesh)
    {
        return mesh != nullptr ? runtime::mesh_reference(*mesh) : std::string{};
    }

    std::optional<std::shared_ptr<rendering_engine::mesh_asset>> resolve_mesh(const std::string& reference,
                                                                              const runtime::engine_services* services)
    {
        if (reference.empty())
        {
            return std::shared_ptr<rendering_engine::mesh_asset>{};
        }
        if (services == nullptr || services->assets == nullptr)
        {
            LOG_WRN("runtime::mesh_component: no asset cache to resolve mesh '%s' with", reference.c_str());
            return std::nullopt;
        }
        std::shared_ptr<rendering_engine::mesh_asset> mesh =
            runtime::resolve_mesh_reference(*services->assets, reference);
        if (mesh == nullptr)
        {
            return std::nullopt;
        }
        return mesh;
    }

    void set_mesh(mesh_component& component, std::shared_ptr<rendering_engine::mesh_asset> mesh)
    {
        component = mesh_component{material_handle(component), std::move(mesh)};
    }

    std::optional<std::shared_ptr<rendering_engine::material>>
    resolve_material(const runtime::object_value& value, const runtime::engine_services* services)
    {
        if (value.empty())
        {
            return std::shared_ptr<rendering_engine::material>{};
        }
        std::shared_ptr<rendering_engine::material> material = build_material(value, services);
        if (material == nullptr)
        {
            return std::nullopt;
        }
        return material;
    }

    void set_material(mesh_component& component, std::shared_ptr<rendering_engine::material> material)
    {
        component = mesh_component{std::move(material), component.mesh()};
    }

    std::string mesh_placeholder_reason(const mesh_component& component)
    {
        if (component.has_private_mesh())
        {
            return "its mesh is a private upload with no asset to reference";
        }
        if (component.mesh() != nullptr && runtime::mesh_reference(*component.mesh()).empty())
        {
            return "its mesh was not made by the asset cache, so it has no key to reference";
        }
        const rendering_engine::material* material = component.material();
        if (material != nullptr && runtime::find_material_description(*material) == nullptr &&
            runtime::find_graph_material_description(*material) == nullptr &&
            material_type(material->get_template().name()) == nullptr)
        {
            return "its " + material->get_template().name() + " material has no registered description";
        }
        return {};
    }

    std::string mesh_lossy_reason(const mesh_component& component, const runtime::engine_services* /*services*/)
    {
        const rendering_engine::material* material = component.material();
        if (material == nullptr || runtime::find_material_description(*material) != nullptr)
        {
            return {};
        }
        const std::string& template_name = material->get_template().name();
        if (template_name == "standard")
        {
            return "its material was not built from a description: only its params and vertex-layout flags are "
                   "saved, and its colours, scalars and maps load as the standard defaults";
        }
        return {};
    }

    // The render-state fields of a description whose material_params are its
    // params, in the order a file writes them: transparent, opacity when
    // @p with_opacity, double_sided, blending, wireframe, depth_test,
    // depth_write and fog.
    template<typename Description>
    runtime::type_builder<Description>& render_state_fields(runtime::type_builder<Description>& builder,
                                                            bool with_opacity)
    {
        using rendering_engine::blend_mode;
        builder.field(
            "transparent",
            [](const Description& d) { return d.params.transparent; },
            [](Description& d, bool value) { d.params.transparent = value; });
        if (with_opacity)
        {
            builder.field(
                "opacity",
                [](const Description& d) { return d.params.opacity; },
                [](Description& d, float value) { d.params.opacity = value; });
        }
        return builder
            .field(
                "double_sided",
                [](const Description& d) { return d.params.double_sided; },
                [](Description& d, bool value) { d.params.double_sided = value; })
            .field(
                "blending",
                [](const Description& d) { return d.params.blending; },
                [](Description& d, blend_mode value)
                {
                    if (value > blend_mode::multiply)
                    {
                        return false;
                    }
                    d.params.blending = value;
                    return true;
                })
            .enumerators({{"none", static_cast<int64_t>(blend_mode::none)},
                          {"normal", static_cast<int64_t>(blend_mode::normal)},
                          {"additive", static_cast<int64_t>(blend_mode::additive)},
                          {"subtractive", static_cast<int64_t>(blend_mode::subtractive)},
                          {"multiply", static_cast<int64_t>(blend_mode::multiply)}})
            .field(
                "wireframe",
                [](const Description& d) { return d.params.wireframe; },
                [](Description& d, bool value) { d.params.wireframe = value; })
            .field(
                "depth_test",
                [](const Description& d) { return d.params.depth_test; },
                [](Description& d, bool value) { d.params.depth_test = value; })
            .field(
                "depth_write",
                [](const Description& d) { return d.params.depth_write; },
                [](Description& d, bool value) { d.params.depth_write = value; })
            .field(
                "fog",
                [](const Description& d) { return d.params.fog; },
                [](Description& d, bool value) { d.params.fog = value; });
    }

    // The kind of a graph parameter of @p components components.
    runtime::field_kind parameter_kind(unsigned int components)
    {
        switch (components)
        {
        case 1:
            return runtime::field_kind::number;
        case 2:
            return runtime::field_kind::vec2;
        case 3:
            return runtime::field_kind::vec3;
        default:
            return runtime::field_kind::vec4;
        }
    }

    // A field of the graph parameter @p parameter, read and written in its
    // leading components.
    runtime::field_info parameter_field(const assets::material_graph_parameter& parameter)
    {
        runtime::field_info field;
        field.name = parameter.name;
        field.kind = parameter_kind(parameter.components);
        const std::string name = parameter.name;
        const math::vec4 fallback{parameter.default_value[0],
                                  parameter.default_value[1],
                                  parameter.default_value[2],
                                  parameter.default_value[3]};
        field.get = [name, fallback, kind = field.kind](const void* object) -> runtime::field_value
        {
            const auto& d = *static_cast<const graph_material_description*>(object);
            const auto found = d.parameters.find(name);
            const math::vec4 value = found != d.parameters.end() ? found->second : fallback;
            switch (kind)
            {
            case runtime::field_kind::number:
                return runtime::field_value{value.x};
            case runtime::field_kind::vec2:
                return runtime::field_value{math::vec2{value.x, value.y}};
            case runtime::field_kind::vec3:
                return runtime::field_value{math::vec3{value.x, value.y, value.z}};
            default:
                return runtime::field_value{value};
            }
        };
        field.set =
            [name, kind = field.kind](void* object, const runtime::field_value& value, const runtime::engine_services*)
        {
            math::vec4 stored{0.0f, 0.0f, 0.0f, 0.0f};
            if (const float* number = std::get_if<float>(&value);
                number != nullptr && kind == runtime::field_kind::number)
            {
                stored.x = *number;
            }
            else if (const auto* pair = std::get_if<math::vec2>(&value);
                     pair != nullptr && kind == runtime::field_kind::vec2)
            {
                stored = math::vec4{pair->x, pair->y, 0.0f, 0.0f};
            }
            else if (const auto* triple = std::get_if<math::vec3>(&value);
                     triple != nullptr && kind == runtime::field_kind::vec3)
            {
                stored = math::vec4{triple->x, triple->y, triple->z, 0.0f};
            }
            else if (const auto* quad = std::get_if<math::vec4>(&value);
                     quad != nullptr && kind == runtime::field_kind::vec4)
            {
                stored = *quad;
            }
            else
            {
                return false;
            }
            static_cast<graph_material_description*>(object)->parameters[name] = stored;
            return true;
        };
        return field;
    }

    // A field of the graph's 2D texture slot @p name, naming its texture's VFS path ("" for none).
    runtime::field_info texture_field(const std::string& name)
    {
        runtime::field_info field;
        field.name = name;
        field.kind = runtime::field_kind::asset_ref;
        field.asset_type = "texture";
        field.get = [name](const void* object) -> runtime::field_value
        {
            const auto& d = *static_cast<const graph_material_description*>(object);
            const auto found = d.textures.find(name);
            return runtime::field_value{found != d.textures.end() ? found->second : std::string{}};
        };
        field.set = [name](void* object, const runtime::field_value& value, const runtime::engine_services*)
        {
            const std::string* path = std::get_if<std::string>(&value);
            if (path == nullptr)
            {
                return false;
            }
            auto& d = *static_cast<graph_material_description*>(object);
            if (path->empty())
            {
                d.textures.erase(name);
            }
            else
            {
                d.textures[name] = *path;
            }
            return true;
        };
        return field;
    }

    // A field of the graph's own keyword @p name, off unless set.
    runtime::field_info keyword_field(const std::string& name)
    {
        runtime::field_info field;
        field.name = name;
        field.kind = runtime::field_kind::boolean;
        field.get = [name](const void* object) -> runtime::field_value
        {
            const auto& d = *static_cast<const graph_material_description*>(object);
            const auto found = d.keywords.find(name);
            return runtime::field_value{found != d.keywords.end() && found->second};
        };
        field.set = [name](void* object, const runtime::field_value& value, const runtime::engine_services*)
        {
            const bool* enabled = std::get_if<bool>(&value);
            if (enabled == nullptr)
            {
                return false;
            }
            static_cast<graph_material_description*>(object)->keywords[name] = *enabled;
            return true;
        };
        return field;
    }

    // The fields of the declarations of @p description's graph: its
    // parameters, its 2D texture slots and its own keywords, less the
    // environment's, which the renderer binds.
    std::vector<runtime::field_info> graph_declaration_fields(const graph_material_description& description)
    {
        namespace environment = assets::material_graph_environment;
        std::vector<runtime::field_info> fields;
        if (description.declarations == nullptr)
        {
            return fields;
        }
        const assets::material_graph_shader& declarations = *description.declarations;
        for (const assets::material_graph_parameter& parameter : declarations.parameters)
        {
            if (parameter.name != environment::parameter)
            {
                fields.push_back(parameter_field(parameter));
            }
        }
        for (const assets::material_graph_texture& slot : declarations.textures)
        {
            if (!slot.cube && slot.name != environment::irradiance && slot.name != environment::prefiltered &&
                slot.name != environment::brdf_table)
            {
                fields.push_back(texture_field(slot.name));
            }
        }
        const auto& engine = assets::material_graph_engine_keywords;
        for (const std::string& keyword : declarations.keywords)
        {
            if (std::find(engine.begin(), engine.end(), keyword) == engine.end())
            {
                fields.push_back(keyword_field(keyword));
            }
        }
        return fields;
    }

    void register_material_types(runtime::type_registry& registry)
    {
        using description = standard_material_description;
        auto standard = registry.register_object<description>("standard");
        render_state_fields(standard, /*with_opacity=*/true)
            .field("base_color", &description::base_color)
            .color()
            .field("metalness", &description::metalness)
            .field("roughness", &description::roughness)
            .field("emissive", &description::emissive)
            .color()
            .field("emissive_intensity", &description::emissive_intensity)
            .field("occlusion_strength", &description::occlusion_strength)
            .field("ibl_intensity", &description::ibl_intensity)
            .field("ior", &description::ior)
            .field("specular_factor", &description::specular_factor)
            .field("specular_color", &description::specular_color)
            .field("clearcoat_factor", &description::clearcoat_factor)
            .field("clearcoat_roughness", &description::clearcoat_roughness)
            .field("sheen_color", &description::sheen_color)
            .field("sheen_roughness", &description::sheen_roughness)
            .field("anisotropy_strength", &description::anisotropy_strength)
            .field("anisotropy_rotation", &description::anisotropy_rotation)
            .field("tangents", &description::tangents)
            .field("skinned", &description::skinned)
            .field("albedo_map", &description::albedo_map)
            .asset("texture")
            .field("normal_map", &description::normal_map)
            .asset("texture")
            .field("metalness_map", &description::metalness_map)
            .asset("texture")
            .field("roughness_map", &description::roughness_map)
            .asset("texture")
            .field("occlusion_map", &description::occlusion_map)
            .asset("texture")
            .field("orm_map", &description::orm_map)
            .asset("texture")
            .field("emissive_map", &description::emissive_map)
            .asset("texture")
            .field("specular_map", &description::specular_map)
            .asset("texture")
            .field("specular_color_map", &description::specular_color_map)
            .asset("texture")
            .field("clearcoat_map", &description::clearcoat_map)
            .asset("texture")
            .field("clearcoat_roughness_map", &description::clearcoat_roughness_map)
            .asset("texture")
            .field("clearcoat_normal_map", &description::clearcoat_normal_map)
            .asset("texture")
            .field("sheen_color_map", &description::sheen_color_map)
            .asset("texture")
            .field("sheen_roughness_map", &description::sheen_roughness_map)
            .asset("texture")
            .field("anisotropy_map", &description::anisotropy_map)
            .asset("texture");

        registry.register_object<phong_description>("phong")
            .field("diffuse", &phong_description::diffuse)
            .color()
            .field("specular", &phong_description::specular)
            .color()
            .field("shininess", &phong_description::shininess);
        registry.register_object<basic_description>("basic").field("color", &basic_description::color).color();

        auto graph = registry.register_object<graph_material_description>("graph");
        graph
            .field(
                "graph",
                [](const graph_material_description& d) { return d.graph; },
                [](graph_material_description& d, const std::string& reference)
                { return runtime::set_material_graph(d, reference); })
            .asset("material_graph")
            .field("alpha_test", &graph_material_description::alpha_test)
            .field("tangents", &graph_material_description::tangents);
        render_state_fields(graph, /*with_opacity=*/false).instance_fields(graph_declaration_fields);
    }

    void register_camera(runtime::type_registry& registry)
    {
        registry
            .register_component<camera_component>(
                "camera",
                [](const runtime::engine_services* services)
                { return camera_component{make_camera(projection::perspective, services)}; })
            .field("projection", projection_of, set_projection)
            .enumerators({{"none", static_cast<int64_t>(projection::none)},
                          {"perspective", static_cast<int64_t>(projection::perspective)},
                          {"orthographic", static_cast<int64_t>(projection::orthographic)}})
            .construct_only()
            .field(
                "field_of_view",
                [](const camera_component& c) { return perspective_of(c)->get_field_of_view(); },
                [](camera_component& c, float value)
                { dynamic_cast<rendering_engine::perspective_camera&>(*c.get()).set_field_of_view(value); })
            .angle()
            .when(is_perspective)
            .field(
                "x_magnification",
                [](const camera_component& c) { return orthographic_of(c)->get_x_magnification(); },
                [](camera_component& c, float value)
                { dynamic_cast<rendering_engine::orthographic_camera&>(*c.get()).set_x_magnification(value); })
            .when(is_orthographic)
            .field(
                "y_magnification",
                [](const camera_component& c) { return orthographic_of(c)->get_y_magnification(); },
                [](camera_component& c, float value)
                { dynamic_cast<rendering_engine::orthographic_camera&>(*c.get()).set_y_magnification(value); })
            .when(is_orthographic)
            .field("near_clip", near_clip_of, set_near_clip)
            .when(has_camera)
            .field("far_clip", far_clip_of, set_far_clip)
            .when(has_camera)
            .field(
                "depth_of_field",
                [](const camera_component& c) { return lens_of(c).depth_of_field; },
                [](camera_component& c, bool value)
                { edit_lens(c, [value](rendering_engine::lens_settings& lens) { lens.depth_of_field = value; }); })
            .when(is_perspective)
            .field(
                "focus_distance",
                [](const camera_component& c) { return lens_of(c).focus_distance; },
                [](camera_component& c, float value)
                { edit_lens(c, [value](rendering_engine::lens_settings& lens) { lens.focus_distance = value; }); })
            .when(is_perspective)
            .field(
                "aperture",
                [](const camera_component& c) { return lens_of(c).aperture; },
                [](camera_component& c, float value)
                { edit_lens(c, [value](rendering_engine::lens_settings& lens) { lens.aperture = value; }); })
            .when(is_perspective)
            .field(
                "focal_length",
                [](const camera_component& c) { return lens_of(c).focal_length; },
                [](camera_component& c, float value)
                { edit_lens(c, [value](rendering_engine::lens_settings& lens) { lens.focal_length = value; }); })
            .when(is_perspective)
            .field(
                "blade_count",
                [](const camera_component& c) { return static_cast<int>(lens_of(c).blade_count); },
                [](camera_component& c, int value)
                { edit_lens(c, [value](rendering_engine::lens_settings& lens) { lens.blade_count = value; }); })
            .when(is_perspective)
            .field(
                "blade_rotation",
                [](const camera_component& c) { return lens_of(c).blade_rotation; },
                [](camera_component& c, float value)
                { edit_lens(c, [value](rendering_engine::lens_settings& lens) { lens.blade_rotation = value; }); })
            .angle()
            .when(is_perspective)
            .field(
                "priority",
                [](const camera_component& c) { return c.get()->get_priority(); },
                [](camera_component& c, int value) { c.get()->set_priority(value); })
            .when(has_camera)
            .field(
                "main",
                [](const camera_component& c) { return c.get()->is_main(); },
                [](camera_component& c, bool value) { c.get()->set_main(value); })
            .when(has_camera)
            .field(
                "position",
                [](const camera_component& c) { return c.offset().get_position(); },
                [](camera_component& c, const math::vec3& value) { c.offset().set_position(value); })
            .when(has_camera)
            .field(
                "rotation",
                [](const camera_component& c) { return c.offset().get_quaternion(); },
                [](camera_component& c, const math::quat& value) { restore_rotation(c.offset(), value); })
            .when(has_camera)
            .field(
                "scale",
                [](const camera_component& c) { return c.offset().get_scale(); },
                [](camera_component& c, const math::vec3& value) { c.offset().set_scale(value); })
            .when(has_camera)
            .placeholder_reason(
                [](const camera_component& c) -> std::string
                {
                    return c.get() != nullptr && projection_of(c) == projection::none
                               ? "its camera is of a type other than perspective or orthographic"
                               : "";
                });
    }

    void register_reflection_probe(runtime::type_registry& registry)
    {
        using runtime::reflection_probe_component;
        using probe = reflection_probe_component;
        registry.register_component<probe>("reflection_probe")
            .field(
                "size",
                [](const probe& c) { return c.size(); },
                [](probe& c, const math::vec3& value) { c.set_size(value); })
            .field("blend_distance", &probe::blend_distance, &probe::set_blend_distance)
            .field("intensity", &probe::intensity, &probe::set_intensity)
            .field("priority", &probe::priority, &probe::set_priority)
            .field(
                "baked_capture",
                &probe::baked_capture,
                &probe::set_baked_capture,
                [](const std::shared_ptr<const runtime::reflection_capture_asset>& capture)
                { return capture != nullptr ? runtime::file_reference(capture->path) : std::string{}; },
                [](const std::string& reference, const runtime::engine_services* services)
                    -> std::optional<std::shared_ptr<const runtime::reflection_capture_asset>>
                {
                    if (reference.empty())
                    {
                        return std::shared_ptr<const runtime::reflection_capture_asset>{};
                    }
                    std::shared_ptr<const runtime::reflection_capture_asset> capture =
                        runtime::load_reflection_capture(reference, services);
                    if (capture == nullptr)
                    {
                        return std::nullopt;
                    }
                    return capture;
                })
            .asset("reflection_capture");
    }

    void register_irradiance_volume(runtime::type_registry& registry)
    {
        using volume = runtime::irradiance_volume_component;
        registry.register_component<volume>("irradiance_volume")
            .field(
                "size",
                [](const volume& c) { return c.size(); },
                [](volume& c, const math::vec3& value) { c.set_size(value); })
            .field("spacing", &volume::spacing, &volume::set_spacing)
            .field(
                "baked",
                &volume::baked,
                &volume::set_baked,
                [](const std::shared_ptr<const runtime::irradiance_volume_asset>& baked)
                { return baked != nullptr ? runtime::file_reference(baked->path) : std::string{}; },
                [](const std::string& reference, const runtime::engine_services* services)
                    -> std::optional<std::shared_ptr<const runtime::irradiance_volume_asset>>
                {
                    if (reference.empty())
                    {
                        return std::shared_ptr<const runtime::irradiance_volume_asset>{};
                    }
                    std::shared_ptr<const runtime::irradiance_volume_asset> baked =
                        runtime::load_irradiance_volume(reference, services);
                    if (baked == nullptr)
                    {
                        return std::nullopt;
                    }
                    return baked;
                })
            .asset("irradiance_volume");
    }

    void register_light(runtime::type_registry& registry)
    {
        auto light = registry.register_component<light_component>("light");
        light.field("kind", kind_of, set_light_kind)
            .enumerators({{"none", static_cast<int64_t>(light_kind::none)},
                          {"ambient", static_cast<int64_t>(light_kind::ambient)},
                          {"directional", static_cast<int64_t>(light_kind::directional)},
                          {"point", static_cast<int64_t>(light_kind::point)},
                          {"spot", static_cast<int64_t>(light_kind::spot)},
                          {"rect", static_cast<int64_t>(light_kind::rect)},
                          {"disc", static_cast<int64_t>(light_kind::disc)},
                          {"tube", static_cast<int64_t>(light_kind::tube)}})
            .construct_only()
            .field(
                "color",
                [](const light_component& c) { return c.get()->color; },
                [](light_component& c, const math::vec3& value) { c.get()->color = value; })
            .color()
            .when(has_light)
            .field(
                "intensity",
                [](const light_component& c) { return c.get()->intensity; },
                [](light_component& c, float value) { c.get()->intensity = value; })
            .when(has_light)
            .field("cast_shadow", cast_shadow_of, set_cast_shadow)
            .when(casts_shadows);
        light
            .field(
                "range",
                [](const light_component& c) { return *range_of(c); },
                [](light_component& c, float value) { *range_of(c) = value; })
            .when(has_range);
        add_attenuation_field(light,
                              "constant_attenuation",
                              &rendering_engine::point_light::constant_attenuation,
                              &rendering_engine::spot_light::constant_attenuation);
        add_attenuation_field(light,
                              "linear_attenuation",
                              &rendering_engine::point_light::linear_attenuation,
                              &rendering_engine::spot_light::linear_attenuation);
        add_attenuation_field(light,
                              "quadratic_attenuation",
                              &rendering_engine::point_light::quadratic_attenuation,
                              &rendering_engine::spot_light::quadratic_attenuation);
        light
            .field(
                "inner_angle",
                [](const light_component& c) { return light_as<rendering_engine::spot_light>(c)->inner_angle; },
                [](light_component& c, float value) { light_as<rendering_engine::spot_light>(c)->inner_angle = value; })
            .angle()
            .when(is_spot)
            .field(
                "outer_angle",
                [](const light_component& c) { return light_as<rendering_engine::spot_light>(c)->outer_angle; },
                [](light_component& c, float value) { light_as<rendering_engine::spot_light>(c)->outer_angle = value; })
            .angle()
            .when(is_spot)
            .field(
                "width",
                [](const light_component& c) { return light_as<rendering_engine::rect_light>(c)->width; },
                [](light_component& c, float value) { light_as<rendering_engine::rect_light>(c)->width = value; })
            .when(is_rect)
            .field(
                "height",
                [](const light_component& c) { return light_as<rendering_engine::rect_light>(c)->height; },
                [](light_component& c, float value) { light_as<rendering_engine::rect_light>(c)->height = value; })
            .when(is_rect)
            .field(
                "radius",
                [](const light_component& c) { return *radius_of(c); },
                [](light_component& c, float value) { *radius_of(c) = value; })
            .when(is_disc_or_tube)
            .field(
                "length",
                [](const light_component& c) { return light_as<rendering_engine::tube_light>(c)->length; },
                [](light_component& c, float value) { light_as<rendering_engine::tube_light>(c)->length = value; })
            .when(is_tube)
            .field(
                "two_sided",
                [](const light_component& c) { return *two_sided_of(c); },
                [](light_component& c, bool value) { *two_sided_of(c) = value; })
            .when(is_rect_or_disc);
    }

    // A decal map's field: the path it was loaded from, which setting
    // loads through the scene's asset cache.
    template<decal_component::map Which>
    void add_decal_map_field(runtime::type_builder<decal_component>& type, const char* name)
    {
        type.field(
                name,
                [](const decal_component& c) { return c.map_path(Which); },
                [](decal_component& c, const std::string& path, const runtime::engine_services* services)
                { c.set_map(Which, path, services != nullptr ? services->assets : nullptr); })
            .asset("texture");
    }

    // A float of the decal's settings, by member.
    void add_decal_float_field(runtime::type_builder<decal_component>& type,
                               const char* name,
                               float rendering_engine::decal_settings::*member)
    {
        type.field(
            name,
            [member](const decal_component& c) { return c.settings().*member; },
            [member](decal_component& c, float value) { c.settings().*member = value; });
    }

    void register_decal(runtime::type_registry& registry)
    {
        auto decal = registry.register_component<decal_component>("decal");
        decal.field(
            "size",
            [](const decal_component& c) { return c.settings().size; },
            [](decal_component& c, const math::vec3& value) { c.settings().size = value; });
        add_decal_map_field<decal_component::map::albedo>(decal, "albedo_map");
        add_decal_map_field<decal_component::map::normal>(decal, "normal_map");
        add_decal_map_field<decal_component::map::surface>(decal, "surface_map");
        decal
            .field(
                "color",
                [](const decal_component& c) { return c.settings().color; },
                [](decal_component& c, const math::vec4& value) { c.settings().color = value; })
            .color();
        add_decal_float_field(decal, "albedo_strength", &rendering_engine::decal_settings::albedo_strength);
        add_decal_float_field(decal, "normal_strength", &rendering_engine::decal_settings::normal_strength);
        add_decal_float_field(decal, "surface_strength", &rendering_engine::decal_settings::surface_strength);
        add_decal_float_field(decal, "roughness", &rendering_engine::decal_settings::roughness);
        add_decal_float_field(decal, "metalness", &rendering_engine::decal_settings::metalness);
        decal.field(
            "sort_order",
            [](const decal_component& c) { return c.settings().sort_order; },
            [](decal_component& c, int32_t value) { c.settings().sort_order = value; });
        add_decal_float_field(decal, "angle_fade_start", &rendering_engine::decal_settings::angle_fade_start);
        add_decal_float_field(decal, "angle_fade_end", &rendering_engine::decal_settings::angle_fade_end);
        add_decal_float_field(decal, "fade_distance_start", &rendering_engine::decal_settings::fade_distance_start);
        add_decal_float_field(decal, "fade_distance_end", &rendering_engine::decal_settings::fade_distance_end);
        decal.field(
            "enabled",
            [](const decal_component& c) { return c.settings().enabled; },
            [](decal_component& c, bool value) { c.settings().enabled = value; });
    }

    // A terrain layer's albedo field: the path it was loaded from, which
    // setting loads through the scene's asset cache.
    template<uint32_t Layer>
    void add_terrain_layer_fields(runtime::type_builder<runtime::terrain_component>& type)
    {
        using component = runtime::terrain_component;
        const std::string prefix = "layer" + std::to_string(Layer);
        type.field(
                prefix + "_albedo",
                [](const component& c) { return c.layer_albedo_path(Layer); },
                [](component& c, const std::string& path, const runtime::engine_services* services)
                { c.set_layer_albedo(Layer, path, services != nullptr ? services->assets : nullptr); })
            .asset("texture");
        type.field(
                prefix + "_color",
                [](const component& c) { return c.layers().colors[Layer]; },
                [](component& c, const math::vec4& value) { c.layers().colors[Layer] = value; })
            .color();
    }

    void register_terrain(runtime::type_registry& registry)
    {
        using component = runtime::terrain_component;
        auto terrain = registry.register_component<component>("terrain");
        terrain
            .field(
                "heightmap",
                [](const component& c) { return c.heightmap_reference(); },
                [](component& c, const std::string& reference, const runtime::engine_services* services)
                { c.set_heightmap(reference, services); })
            .asset("heightmap")
            .field(
                "splat_map",
                [](const component& c) { return c.splat_map_reference(); },
                [](component& c, const std::string& reference, const runtime::engine_services* services)
                { c.set_splat_map(reference, services); })
            .asset("splatmap")
            .field("size", &component::size)
            .field("height_scale", &component::height_scale);
        add_terrain_layer_fields<0>(terrain);
        add_terrain_layer_fields<1>(terrain);
        add_terrain_layer_fields<2>(terrain);
        add_terrain_layer_fields<3>(terrain);
        terrain
            .field(
                "layer_scale",
                [](const component& c) { return c.layers().scale; },
                [](component& c, const math::vec4& value) { c.layers().scale = value; })
            .field(
                "layer_roughness",
                [](const component& c) { return c.layers().roughness; },
                [](component& c, const math::vec4& value) { c.layers().roughness = value; })
            .field("lod_distance", &component::lod_distance)
            .field("casts_shadow", &component::casts_shadow);
    }

    // The material a scatter's copies draw with: the standard material the
    // description @p value describes, drawn instanced.
    std::optional<std::shared_ptr<rendering_engine::material>>
    resolve_scatter_material(const runtime::object_value& value, const runtime::engine_services* services)
    {
        if (value.empty())
        {
            return std::shared_ptr<rendering_engine::material>{};
        }
        if (value.type != "standard")
        {
            LOG_WRN("runtime::scatter_component: the copies draw with a 'standard' material, not a '%s' one",
                    value.type.c_str());
            return std::nullopt;
        }
        if (services == nullptr || services->renderer == nullptr)
        {
            LOG_WRN("runtime::scatter_component: no renderer to build its material with");
            return std::nullopt;
        }
        standard_material_description description;
        if (!material_type("standard")->apply(&description, value, services))
        {
            return std::nullopt;
        }
        description.instanced = true;
        std::shared_ptr<rendering_engine::material> material =
            runtime::acquire_standard_material(*services->renderer, description, services->assets);
        if (material == nullptr)
        {
            return std::nullopt;
        }
        return material;
    }

    void register_scatter(runtime::type_registry& registry)
    {
        using component = runtime::scatter_component;
        using rule = assets::scatter_rule;
        const auto rule_field = [](float rule::*member)
        {
            return std::pair{[member](const component& c) { return c.rule.*member; },
                             [member](component& c, float value) { c.rule.*member = value; }};
        };
        auto scatter = registry.register_component<component>("scatter");
        const auto add_float = [&](const char* name, float rule::*member)
        {
            auto [get, set] = rule_field(member);
            scatter.field(name, get, set);
        };
        add_float("spacing", &rule::spacing);
        add_float("jitter", &rule::jitter);
        add_float("density", &rule::density);
        scatter.field(
            "layer_weights",
            [](const component& c) { return c.rule.layer_weights; },
            [](component& c, const math::vec4& value) { c.rule.layer_weights = value; });
        add_float("min_height", &rule::min_height);
        add_float("max_height", &rule::max_height);
        add_float("min_slope", &rule::min_slope);
        add_float("max_slope", &rule::max_slope);
        add_float("min_scale", &rule::min_scale);
        add_float("max_scale", &rule::max_scale);
        scatter.field(
            "random_yaw",
            [](const component& c) { return c.rule.random_yaw; },
            [](component& c, bool value) { c.rule.random_yaw = value; });
        add_float("align_to_normal", &rule::align_to_normal);
        add_float("sink", &rule::sink);
        scatter
            .field(
                "seed",
                [](const component& c) { return c.rule.seed; },
                [](component& c, uint32_t value) { c.rule.seed = value; })
            .field("max_instances", &component::max_instances)
            .field(
                "mesh",
                [](const component& c) { return c.mesh(); },
                [](component& c, std::shared_ptr<rendering_engine::mesh_asset> mesh) { c.set_mesh(std::move(mesh)); },
                mesh_reference_of,
                resolve_mesh)
            .asset("mesh")
            .field(
                "material",
                [](const component& c) { return c.material(); },
                [](component& c, std::shared_ptr<rendering_engine::material> material)
                { c.set_material(std::move(material)); },
                [](const std::shared_ptr<rendering_engine::material>& material)
                { return describe_material(material.get()); },
                resolve_scatter_material)
            .field(
                "mask",
                [](const component& c) { return c.mask_reference(); },
                [](component& c, const std::string& reference, const runtime::engine_services* services)
                { c.set_mask(reference, services); })
            .asset("scatter_mask")
            .field(
                "baked",
                [](const component& c) { return c.baked_reference(); },
                [](component& c, const std::string& reference, const runtime::engine_services* services)
                { c.set_baked(reference, services); })
            .asset("scatter");
    }

    // A behaviour tree field's value: the tree and the asset reference a
    // scene file saves for it.
    struct behavior_tree_asset
    {
        std::shared_ptr<const assets::behavior_tree> tree;
        std::string reference;
    };

    void register_behavior_tree(runtime::type_registry& registry)
    {
        using component = runtime::behavior_tree_component;
        registry.register_component<component>("behavior_tree")
            .field(
                "tree",
                [](const component& c) { return behavior_tree_asset{c.tree(), c.reference()}; },
                [](component& c, const behavior_tree_asset& value) { c.set_tree(value.tree, value.reference); },
                [](const behavior_tree_asset& value)
                { return value.tree != nullptr ? value.reference : std::string{}; },
                [](const std::string& reference,
                   const runtime::engine_services* services) -> std::optional<behavior_tree_asset>
                {
                    if (reference.empty())
                    {
                        return behavior_tree_asset{};
                    }
                    std::string error;
                    std::shared_ptr<const assets::behavior_tree> tree = runtime::ai::load_behavior_tree(
                        reference, services != nullptr ? services->asset_database : nullptr, &error);
                    if (tree == nullptr)
                    {
                        LOG_WRN("runtime::behavior_tree_component: %s", error.c_str());
                        return std::nullopt;
                    }
                    return behavior_tree_asset{std::move(tree), reference};
                })
            .asset("behavior_tree")
            .field("enabled", &component::enabled, &component::set_enabled);
    }

    // A sequence player's sequence field's value: the sequence and the
    // asset reference a scene file saves for it.
    struct sequence_asset
    {
        std::shared_ptr<const assets::sequence> sequence;
        std::string reference;
    };

    void register_sequence_player(runtime::type_registry& registry)
    {
        using component = runtime::sequence_player_component;
        registry.register_component<component>("sequence_player")
            .field(
                "sequence",
                [](const component& c) { return sequence_asset{c.sequence(), c.reference()}; },
                [](component& c, const sequence_asset& value) { c.set_sequence(value.sequence, value.reference); },
                [](const sequence_asset& value) { return value.sequence != nullptr ? value.reference : std::string{}; },
                [](const std::string& reference,
                   const runtime::engine_services* services) -> std::optional<sequence_asset>
                {
                    if (reference.empty())
                    {
                        return sequence_asset{};
                    }
                    std::string error;
                    std::shared_ptr<const assets::sequence> sequence = runtime::load_sequence(
                        reference, services != nullptr ? services->asset_database : nullptr, &error);
                    if (sequence == nullptr)
                    {
                        LOG_WRN("runtime::sequence_player_component: %s", error.c_str());
                        return std::nullopt;
                    }
                    return sequence_asset{std::move(sequence), reference};
                })
            .asset("sequence")
            .field("autoplay", &component::autoplay, &component::set_autoplay)
            .field("loop", &component::loop, &component::set_loop)
            .field("speed", &component::speed, &component::set_speed);
    }

    void register_particles(runtime::type_registry& registry)
    {
        auto particles = registry.register_component<particle_component>("particles");
        particles
            .field(
                "effect",
                [](const particle_component& c) { return c.effect_path(); },
                [](particle_component& c, const std::string& path, const runtime::engine_services* services)
                { c.set_effect(path, services != nullptr ? services->assets : nullptr); })
            .asset("particle_effect");
        particles.field("auto_play", &particle_component::auto_play, &particle_component::set_auto_play);
        particles.field("max_particles", &particle_component::max_particles, &particle_component::set_max_particles);
        particles.field("seed", &particle_component::seed, &particle_component::set_seed);
    }

    void register_mesh(runtime::type_registry& registry)
    {
        registry.register_component<mesh_component>("mesh")
            .field("mesh", &mesh_component::mesh, set_mesh, mesh_reference_of, resolve_mesh)
            .asset("mesh")
            .construct_only()
            .field(
                "material",
                material_handle,
                set_material,
                [](const std::shared_ptr<rendering_engine::material>& material)
                { return describe_material(material.get()); },
                resolve_material)
            .construct_only()
            .field(
                "lightmap",
                &mesh_component::lightmap,
                &mesh_component::set_lightmap,
                [](const std::shared_ptr<const runtime::lightmap_asset>& lightmap)
                { return lightmap != nullptr ? runtime::file_reference(lightmap->path) : std::string{}; },
                [](const std::string& reference, const runtime::engine_services* services)
                    -> std::optional<std::shared_ptr<const runtime::lightmap_asset>>
                {
                    if (reference.empty())
                    {
                        return std::shared_ptr<const runtime::lightmap_asset>{};
                    }
                    std::shared_ptr<const runtime::lightmap_asset> lightmap =
                        runtime::load_lightmap(reference, services);
                    if (lightmap == nullptr)
                    {
                        return std::nullopt;
                    }
                    return lightmap;
                })
            .asset("lightmap")
            .field("lightmap_scale_offset",
                   &mesh_component::lightmap_scale_offset,
                   &mesh_component::set_lightmap_scale_offset)
            .placeholder_reason(mesh_placeholder_reason)
            .lossy_reason(mesh_lossy_reason)
            .uncopyable_reason(
                [](const mesh_component& c) -> std::string
                { return c.has_private_mesh() ? "its mesh is a private upload, which cannot be shared" : ""; });
    }

#if ALPHA_WITH_PHYSICS
    using runtime::collider_component;
    using runtime::rigidbody_component;
    namespace physics = runtime::physics;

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

    // A member of a navigation mesh's build settings, read and written through them.
    template<typename V>
    void add_navmesh_field(runtime::type_builder<runtime::navmesh_component>& type,
                           std::string name,
                           V assets::navmesh::build_settings::*member)
    {
        type.field(
            std::move(name),
            [member](const runtime::navmesh_component& mesh) { return mesh.settings().*member; },
            [member](runtime::navmesh_component& mesh, const V& value)
            {
                assets::navmesh::build_settings settings = mesh.settings();
                settings.*member = value;
                mesh.set_settings(settings);
            });
    }

    // A member of a perception component's settings, read and written through them.
    template<typename V>
    void add_perception_field(runtime::type_builder<runtime::perception_component>& type,
                              std::string name,
                              V runtime::perception_settings::*member)
    {
        type.field(
            std::move(name),
            [member](const runtime::perception_component& c) { return c.settings().*member; },
            [member](runtime::perception_component& c, const V& value)
            {
                runtime::perception_settings settings = c.settings();
                settings.*member = value;
                c.set_settings(std::move(settings));
            });
    }

    void register_perception(runtime::type_registry& registry)
    {
        using settings = runtime::perception_settings;
        auto perception = registry.register_component<runtime::perception_component>("perception");
        add_perception_field(perception, "sight_range", &settings::sight_range);
        add_perception_field(perception, "sight_angle", &settings::sight_angle);
        add_perception_field(perception, "eye_height", &settings::eye_height);
        add_perception_field(perception, "hearing_range", &settings::hearing_range);
        add_perception_field(perception, "memory_seconds", &settings::memory_seconds);
        add_perception_field(perception, "update_interval", &settings::update_interval);
        perception.field(
            "sight_layers",
            [](const runtime::perception_component& c) { return static_cast<int64_t>(c.settings().sight_layers); },
            [](runtime::perception_component& c, int64_t value)
            {
                runtime::perception_settings changed = c.settings();
                changed.sight_layers = static_cast<std::uint32_t>(value);
                c.set_settings(std::move(changed));
            });
        add_perception_field(perception, "target_key", &settings::target_key);
        add_perception_field(perception, "last_seen_key", &settings::last_seen_key);
        add_perception_field(perception, "heard_key", &settings::heard_key);
        add_perception_field(perception, "heard_source_key", &settings::heard_source_key);
        registry.register_component<runtime::perceivable_component>("perceivable")
            .field("aim_height", &runtime::perceivable_component::aim_height);
    }

    void register_navigation(runtime::type_registry& registry)
    {
        using assets::navmesh::build_settings;
        auto navmesh = registry.register_component<runtime::navmesh_component>("navmesh");
        add_navmesh_field(navmesh, "agent_radius", &build_settings::agent_radius);
        add_navmesh_field(navmesh, "agent_height", &build_settings::agent_height);
        add_navmesh_field(navmesh, "agent_max_climb", &build_settings::agent_max_climb);
        add_navmesh_field(navmesh, "agent_max_slope", &build_settings::agent_max_slope);
        add_navmesh_field(navmesh, "cell_size", &build_settings::cell_size);
        add_navmesh_field(navmesh, "cell_height", &build_settings::cell_height);
        add_navmesh_field(navmesh, "tile_size", &build_settings::tile_size);
        navmesh
            .field(
                "baked",
                &runtime::navmesh_component::baked,
                &runtime::navmesh_component::set_baked,
                [](const std::shared_ptr<const runtime::baked_navmesh>& baked)
                { return baked != nullptr ? baked->path : std::string{}; },
                [](const std::string& reference, const runtime::engine_services* services)
                    -> std::optional<std::shared_ptr<const runtime::baked_navmesh>>
                {
                    if (reference.empty())
                    {
                        return std::shared_ptr<const runtime::baked_navmesh>{};
                    }
                    std::string error;
                    std::shared_ptr<const runtime::baked_navmesh> baked = runtime::load_baked_navmesh(
                        reference, services != nullptr ? services->asset_database : nullptr, &error);
                    if (baked == nullptr)
                    {
                        LOG_WRN("runtime::navmesh_component: baked mesh '%s' was not read (%s); the mesh is built",
                                reference.c_str(),
                                error.c_str());
                        return std::nullopt;
                    }
                    return baked;
                })
            .asset("navmesh");

        using agent = runtime::nav_agent_component;
        registry.register_component<agent>("nav_agent")
            .field("radius", &agent::radius, &agent::set_radius)
            .field("height", &agent::height, &agent::set_height)
            .field("max_speed", &agent::max_speed, &agent::set_max_speed)
            .field("max_acceleration", &agent::max_acceleration, &agent::set_max_acceleration)
            .field("avoid_others", &agent::avoid_others, &agent::set_avoid_others);

        using link = runtime::nav_link_component;
        registry.register_component<link>("nav_link")
            .field("end", &link::end)
            .field("radius", &link::radius)
            .field("bidirectional", &link::bidirectional);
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

#endif

#if ALPHA_WITH_AUDIO
    using runtime::audio_source_component;
    using source_config = audio_source_component::config;

    // Rebuilds @p source with @p edit applied to its settings: for the
    // settings with no live setter, which only an unattached source takes.
    template<typename Edit>
    void rebuild_source(audio_source_component& source, Edit edit)
    {
        source_config settings = source.configuration();
        edit(settings);
        source = audio_source_component{std::move(settings)};
    }

    std::string clip_reference(const std::shared_ptr<core::audio_clip>& clip)
    {
        return clip != nullptr && !clip->key.empty() ? runtime::file_reference(clip->key) : std::string{};
    }

    std::optional<std::shared_ptr<core::audio_clip>> load_clip(const std::string& reference,
                                                               const runtime::engine_services* services)
    {
        if (reference.empty())
        {
            return std::shared_ptr<core::audio_clip>{};
        }
        if (services == nullptr || services->audio == nullptr)
        {
            LOG_WRN("runtime::audio_source_component: no audio mixer to load clip '%s' with", reference.c_str());
            return std::nullopt;
        }
        std::shared_ptr<core::audio_clip> clip = services->audio->load_clip(core::os::utf8_path(reference));
        if (clip == nullptr)
        {
            return std::nullopt;
        }
        return clip;
    }

    bool is_spatial(const audio_source_component& source)
    {
        return source.is_spatial();
    }

    bool is_occluded(const audio_source_component& source)
    {
        return source.is_spatial() && source.configuration().occlusion;
    }

    // Sets @p source's occlusion fields to its settings with @p edit applied.
    template<typename Edit>
    void edit_occlusion(audio_source_component& source, Edit edit)
    {
        source_config settings = source.configuration();
        edit(settings);
        source.set_occlusion(settings.occlusion,
                             settings.occlusion_gain_db,
                             settings.occlusion_cutoff,
                             settings.occlusion_radius,
                             settings.occlusion_layers,
                             settings.occlusion_time);
    }

    std::vector<core::math::vec3> curve_points_of(const audio_source_component& source)
    {
        std::vector<core::math::vec3> points;
        points.reserve(source.configuration().curve_points.size());
        for (const core::audio_curve_point& point : source.configuration().curve_points)
        {
            points.emplace_back(point.distance, point.gain, 0.0f);
        }
        return points;
    }

    void set_curve_points(audio_source_component& source, const std::vector<core::math::vec3>& points)
    {
        std::vector<core::audio_curve_point> curve;
        curve.reserve(points.size());
        for (const core::math::vec3& point : points)
        {
            curve.push_back({point.x, point.y});
        }
        source.set_distance_curve(source.configuration().curve, std::move(curve));
    }

    void register_audio(runtime::type_registry& registry)
    {
        registry.register_component<audio_source_component>("audio_source")
            .field("clip", &audio_source_component::clip, &audio_source_component::set_clip, clip_reference, load_clip)
            .asset("audio")
            .field("gain", &audio_source_component::gain, &audio_source_component::set_gain)
            .field("pitch", &audio_source_component::pitch, &audio_source_component::set_pitch)
            .field("loop", &audio_source_component::loop, &audio_source_component::set_loop)
            .field(
                "bus",
                [](const audio_source_component& source) { return source.bus(); },
                [](audio_source_component& source, const std::string& value) { source.set_bus(value); })
            .field(
                "play_on_attach",
                [](const audio_source_component& source) { return source.configuration().play_on_attach; },
                [](audio_source_component& source, bool value)
                { rebuild_source(source, [value](source_config& settings) { settings.play_on_attach = value; }); })
            .construct_only()
            .field("spatial",
                   is_spatial,
                   [](audio_source_component& source, bool value)
                   { rebuild_source(source, [value](source_config& settings) { settings.spatial = value; }); })
            .construct_only()
            .field("pan", &audio_source_component::pan, &audio_source_component::set_pan)
            .when([](const audio_source_component& source) { return !source.is_spatial(); })
            .field(
                "min_distance",
                [](const audio_source_component& source) { return source.configuration().min_distance; },
                [](audio_source_component& source, float value)
                {
                    const source_config& settings = source.configuration();
                    source.set_attenuation(value, settings.max_distance, settings.rolloff);
                })
            .when(is_spatial)
            .field(
                "max_distance",
                [](const audio_source_component& source) { return source.configuration().max_distance; },
                [](audio_source_component& source, float value)
                {
                    const source_config& settings = source.configuration();
                    source.set_attenuation(settings.min_distance, value, settings.rolloff);
                })
            .when(is_spatial)
            .field(
                "rolloff",
                [](const audio_source_component& source) { return source.configuration().rolloff; },
                [](audio_source_component& source, float value)
                {
                    const source_config& settings = source.configuration();
                    source.set_attenuation(settings.min_distance, settings.max_distance, value);
                })
            .when(is_spatial)
            .field(
                "curve",
                [](const audio_source_component& source) { return source.configuration().curve; },
                [](audio_source_component& source, core::audio_distance_curve value)
                { source.set_distance_curve(value, source.configuration().curve_points); })
            .enumerators({{"linear", static_cast<int64_t>(core::audio_distance_curve::linear)},
                          {"inverse", static_cast<int64_t>(core::audio_distance_curve::inverse)},
                          {"exponential", static_cast<int64_t>(core::audio_distance_curve::exponential)},
                          {"custom", static_cast<int64_t>(core::audio_distance_curve::custom)}})
            .when(is_spatial)
            // Each point of a custom curve as a vec3: the distance in x, the gain in y, z unused.
            .field("curve_points", curve_points_of, set_curve_points)
            .when([](const audio_source_component& source)
                  { return source.is_spatial() && source.configuration().curve == core::audio_distance_curve::custom; })
            .field(
                "occlusion",
                [](const audio_source_component& source) { return source.configuration().occlusion; },
                [](audio_source_component& source, bool value)
                { edit_occlusion(source, [value](source_config& c) { c.occlusion = value; }); })
            .when(is_spatial)
            .field(
                "occlusion_gain_db",
                [](const audio_source_component& source) { return source.configuration().occlusion_gain_db; },
                [](audio_source_component& source, float value)
                { edit_occlusion(source, [value](source_config& c) { c.occlusion_gain_db = value; }); })
            .when(is_occluded)
            .field(
                "occlusion_cutoff",
                [](const audio_source_component& source) { return source.configuration().occlusion_cutoff; },
                [](audio_source_component& source, float value)
                { edit_occlusion(source, [value](source_config& c) { c.occlusion_cutoff = value; }); })
            .when(is_occluded)
            .field(
                "occlusion_radius",
                [](const audio_source_component& source) { return source.configuration().occlusion_radius; },
                [](audio_source_component& source, float value)
                { edit_occlusion(source, [value](source_config& c) { c.occlusion_radius = value; }); })
            .when(is_occluded)
            .field(
                "occlusion_layers",
                [](const audio_source_component& source)
                { return static_cast<int64_t>(source.configuration().occlusion_layers); },
                [](audio_source_component& source, int64_t value) {
                    edit_occlusion(
                        source, [value](source_config& c) { c.occlusion_layers = static_cast<std::uint32_t>(value); });
                })
            .when(is_occluded)
            .field(
                "occlusion_time",
                [](const audio_source_component& source) { return source.configuration().occlusion_time; },
                [](audio_source_component& source, float value)
                { edit_occlusion(source, [value](source_config& c) { c.occlusion_time = value; }); })
            .when(is_occluded)
            .placeholder_reason(
                [](const audio_source_component& source) -> std::string
                {
                    return source.clip() != nullptr && source.clip()->key.empty()
                               ? "its clip was not loaded from a file, so it has no path to reference"
                               : "";
                });

        registry.register_component<runtime::audio_listener_component>("audio_listener");

        using zone = runtime::audio_reverb_zone_component;
        using runtime::reverb_preset;
        using runtime::reverb_zone_shape;
        const auto is_custom = [](const zone& z) { return z.configuration().preset == reverb_preset::custom; };
        registry.register_component<zone>("audio_reverb_zone")
            .field(
                "shape",
                [](const zone& z) { return z.configuration().shape; },
                [](zone& z, reverb_zone_shape value) { z.configuration().shape = value; })
            .enumerators({{"box", static_cast<int64_t>(reverb_zone_shape::box)},
                          {"sphere", static_cast<int64_t>(reverb_zone_shape::sphere)}})
            .field(
                "half_extents",
                [](const zone& z) { return z.configuration().half_extents; },
                [](zone& z, const core::math::vec3& value) { z.configuration().half_extents = value; })
            .when([](const zone& z) { return z.configuration().shape == reverb_zone_shape::box; })
            .field(
                "radius",
                [](const zone& z) { return z.configuration().radius; },
                [](zone& z, float value) { z.configuration().radius = value; })
            .when([](const zone& z) { return z.configuration().shape == reverb_zone_shape::sphere; })
            .field(
                "blend_distance",
                [](const zone& z) { return z.configuration().blend_distance; },
                [](zone& z, float value) { z.configuration().blend_distance = value; })
            .field(
                "preset",
                [](const zone& z) { return z.configuration().preset; },
                [](zone& z, reverb_preset value) { z.configuration().preset = value; })
            .enumerators({{"room", static_cast<int64_t>(reverb_preset::room)},
                          {"hall", static_cast<int64_t>(reverb_preset::hall)},
                          {"cave", static_cast<int64_t>(reverb_preset::cave)},
                          {"arena", static_cast<int64_t>(reverb_preset::arena)},
                          {"bathroom", static_cast<int64_t>(reverb_preset::bathroom)},
                          {"custom", static_cast<int64_t>(reverb_preset::custom)}})
            .field(
                "room_size",
                [](const zone& z) { return z.configuration().custom.room_size; },
                [](zone& z, float value) { z.configuration().custom.room_size = value; })
            .when(is_custom)
            .field(
                "damping",
                [](const zone& z) { return z.configuration().custom.damping; },
                [](zone& z, float value) { z.configuration().custom.damping = value; })
            .when(is_custom)
            .field(
                "mix",
                [](const zone& z) { return z.configuration().custom.mix; },
                [](zone& z, float value) { z.configuration().custom.mix = value; })
            .when(is_custom)
            .field(
                "bus",
                [](const zone& z) { return z.configuration().bus; },
                [](zone& z, const std::string& value) { z.configuration().bus = value; });

        using runtime::audio_event_component;
        registry.register_component<audio_event_component>("audio_event")
            .field(
                "event",
                [](const audio_event_component& e) { return e.event(); },
                [](audio_event_component& e, const std::string& value) { e.set_event(value); })
            .field("volume", &audio_event_component::volume, &audio_event_component::set_volume)
            .field(
                "spatial",
                [](const audio_event_component& e) { return e.is_spatial(); },
                [](audio_event_component& e, bool value)
                {
                    const audio_event_component::config& c = e.configuration();
                    e.set_flags(value, c.play_on_attach, c.allow_fadeout);
                })
            .field(
                "play_on_attach",
                [](const audio_event_component& e) { return e.configuration().play_on_attach; },
                [](audio_event_component& e, bool value)
                {
                    const audio_event_component::config& c = e.configuration();
                    e.set_flags(c.spatial, value, c.allow_fadeout);
                })
            .construct_only()
            .field(
                "allow_fadeout",
                [](const audio_event_component& e) { return e.configuration().allow_fadeout; },
                [](audio_event_component& e, bool value)
                {
                    const audio_event_component::config& c = e.configuration();
                    e.set_flags(c.spatial, c.play_on_attach, value);
                })
            // The parameter values as "name=value" pairs separated by commas ("RPM=1200, Surface=2").
            .field(
                "parameters",
                [](const audio_event_component& e)
                { return runtime::format_audio_event_parameters(e.configuration().parameters); },
                [](audio_event_component& e, const std::string& value)
                { e.set_parameters(runtime::parse_audio_event_parameters(value)); });
    }
#endif

    using runtime::animator_component;

    // What an animator plays: the skeleton and clips of an imported model.
    struct animator_rig
    {
        std::shared_ptr<const runtime::animation::skeleton> skeleton;
        std::vector<std::shared_ptr<const runtime::animation::animation_clip>> clips;
    };

    void register_animator(runtime::type_registry& registry)
    {
        registry.register_component<animator_component>("animator")
            .handle(
                "rig",
                [](const animator_component& c) { return animator_rig{c.skeleton(), c.clips()}; },
                [](animator_component& c, animator_rig rig)
                { c = animator_component{std::move(rig.skeleton), std::move(rig.clips)}; })
            .construct_only()
            .handle("playback", &animator_component::playback_snapshot, &animator_component::restore_playback)
            .placeholder_reason(
                [](const animator_component& c) -> std::string
                {
                    return c.skeleton() != nullptr || !c.clips().empty() ? "its skeleton, clips and bindings come from "
                                                                           "an imported model and have no data form yet"
                                                                         : "";
                });
    }
} // namespace

void runtime::register_component_types(type_registry& registry)
{
    // The engine's component types no scene file names by a registered
    // name, named here so their ids' std::type_index is the engine's and
    // never a module library's, which may unload while the ids live on
    // (runtime::component_type_info). Every registered type is named as it
    // is registered.
    component_type_id<behavior_component>();
    component_type_id<placeholder_component>();
    component_type_id<prefab_instance_component>();
    component_type_id<prefab_node_component>();

    register_material_types(registry);
    register_camera(registry);
    register_light(registry);
    register_reflection_probe(registry);
    register_irradiance_volume(registry);
    register_decal(registry);
    register_terrain(registry);
    register_particles(registry);
    register_scatter(registry);
    register_mesh(registry);
    register_behavior_tree(registry);
    register_sequence_player(registry);
    // The components of the optional features the build has; a scene
    // file's component of one it lacks loads as a placeholder.
#if ALPHA_WITH_PHYSICS
    register_rigidbody(registry);
    register_collider(registry);
    register_character_controller(registry);
    register_navigation(registry);
    register_perception(registry);
    register_joint(registry);
    register_ragdoll(registry);
    register_destructible(registry);
#endif
#if ALPHA_WITH_AUDIO
    register_audio(registry);
#endif

    registry.register_component<runtime::renderable_component>("renderable")
        .placeholder_reason([](const runtime::renderable_component& c) -> std::string
                            { return c.get() != nullptr ? "a renderable built in code has no data form yet" : ""; })
        .uncopyable_reason([](const runtime::renderable_component& c) -> std::string
                           { return c.get() != nullptr ? "a renderable built in code cannot be copied" : ""; });

    registry.register_component<runtime::ui_element_component>("ui_element")
        .placeholder_reason([](const runtime::ui_element_component& c) -> std::string
                            { return c.get() != nullptr ? "a UI element built in code has no data form yet" : ""; })
        .uncopyable_reason([](const runtime::ui_element_component& c) -> std::string
                           { return c.get() != nullptr ? "a UI element built in code cannot be copied" : ""; });

    register_animator(registry);

    registry.register_component<runtime::save_component>("save")
        .field("id", &runtime::save_component::id)
        .field("transform", &runtime::save_component::transform)
        .field("active", &runtime::save_component::active);

    registry.register_component<runtime::streaming_source_component>("streaming_source")
        .field("radius", &runtime::streaming_source_component::radius);

#if ALPHA_WITH_NETWORKING
    registry.register_component<runtime::replicated_component>("replicated")
        .field("properties", &runtime::replicated_component::properties)
        .field("authority", &runtime::replicated_component::authority)
        .enumerators({{"server", static_cast<int64_t>(runtime::replication_authority::server)},
                      {"owner", static_cast<int64_t>(runtime::replication_authority::owner)}})
        .field("owner", &runtime::replicated_component::owner)
        .field("priority", &runtime::replicated_component::priority)
        .field("relevancy", &runtime::replicated_component::relevancy)
        .field("interpolate", &runtime::replicated_component::interpolate);
#endif

    registry.register_component<runtime::pawn_component>("pawn")
        .field("auto_possess", &runtime::pawn_component::auto_possess)
        .field("move_speed", &runtime::pawn_component::move_speed)
        .field("jump_speed", &runtime::pawn_component::jump_speed)
        .field("turn_rate", &runtime::pawn_component::turn_rate)
        .field("view_relative", &runtime::pawn_component::view_relative)
        .field("jump_action", &runtime::pawn_component::jump_action);

    registry.register_component<runtime::spawn_point_component>("spawn_point")
        .field("player", &runtime::spawn_point_component::player)
        .field("tag", &runtime::spawn_point_component::tag)
        .field("enabled", &runtime::spawn_point_component::enabled);

    registry.register_component<runtime::game_mode_component>("game_mode")
        .field("pawn_prefab", &runtime::game_mode_component::pawn_prefab)
        .asset("prefab")
        .field("players", &runtime::game_mode_component::players);
}
