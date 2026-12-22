// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file component_types_rendering.cpp
 * @brief Registers the rendering components (cameras, lights, probes, decals,
 *        terrains, meshes and what is drawn from code) and the material
 *        descriptions a mesh component's material is saved as.
 *
 * - @c "camera": projection (none / perspective / orthographic), its
 *   parameters, priority, the main flag and the camera's local offset under
 *   the node, a perspective camera's lens (rendering_engine::lens_settings:
 *   the depth-of-field flag, the focus distance, the f-number, the focal
 *   length in millimetres and the aperture's blades and their rotation), and
 *   the lens and film effects of either projection's lens (the lens flare,
 *   the chromatic aberration, the vignette, the film grain and the
 *   sharpening). The aspect ratio follows the drawable and is not saved.
 * - @c "decal": the box's size, the albedo, normal and surface maps as asset
 *   references, the tint, the strengths it blends each channel with, the
 *   roughness and metalness it writes, the sort order, the angle and
 *   distance fades and the enabled flag. The decal is placed by its node.
 * - @c "light": kind (none / ambient / directional / point / spot), colour,
 *   intensity, shadow casting, range, attenuation and cone angles, and a
 *   point or spot light's IES profile as an asset reference (its @c .ies
 *   file), and a spot, point or directional light's light function (a
 *   light-function material graph) as an asset reference, with a
 *   directional light's tile size in metres. The light is placed by its
 *   node, so it has no position or direction of its own.
 * - @c "particles": the particle effect as an asset reference (its
 *   @c .particles.json file), whether it plays as it attaches, the effect's
 *   particle budget and its seed. The effect is placed by its node; its
 *   parameters start from the effect's defaults.
 * - @c "mesh": the mesh as an asset reference (runtime/scene_assets.hpp)
 *   and the material as an object — @c "standard", @c "phong",
 *   @c "basic", @c "graph" (an instance of a material graph's template,
 *   runtime::graph_material_description), @c "eye" (an eyeball,
 *   rendering_engine/materials/eye_material.hpp: its look by the names of
 *   rendering_engine::eye_look_setting_names and its @c iris_map and
 *   @c sclera_map as texture references) or @c "eye_occlusion" (the shell
 *   over an eye: @c strength, @c lid_extent, @c corner_extent, @c falloff
 *   and an @c occlusion_map), each a description of the
 *   material's settings that a load turns into an instance, shared with
 *   every live mesh whose material was built from an identical
 *   description. Both are held as the shared mesh and material, which a
 *   clone shares. Its @c hlod (@c "auto", @c "include" or @c "exclude",
 *   assets/hlod_inclusion.hpp) says whether its world cell's HLOD takes it.
 * - @c "terrain": the heightmap and the splat map as asset references
 *   (each a GUID or a path), the side and height scale in metres, each
 *   layer's albedo as an asset reference and its tint, the layers' scales
 *   and roughness, the distance its tiles split at and the shadow flag.
 *   The terrain is placed by its node.
 * - @c "fluid": a grid fluid's simulation (the resolution along each
 *   axis, the cell size, buoyancy, weight, the ambient temperature,
 *   cooling, the density's and the velocity's dissipation, vorticity, the
 *   pressure iterations and the time step), its look (the density scale,
 *   the albedo and the emission strength at 1500 K), each of its four
 *   sources (@c "source0_shape" ..., @c none, @c sphere or @c box, with its
 *   centre, size, density and temperature rates and velocity) and four
 *   obstacles (@c "obstacle0_shape" ..., with centre and size), whether it
 *   plays and the enabled flag. The box stands on its node.
 * - @c "hair": strand hair, the model whose line primitives are its strands
 *   as an asset reference and the node of it drawing them, or a groom as
 *   an asset reference, the guides, the gravity, the wind, the damping,
 *   the stiffness at the root and at the tip, the time step, the distance
 *   a jump in one frame puts it back at rest past, the colliders
 *   in use and each of the eight (@c "collider0_a" ..., its two ends, its
 *   radius and the node whose space they are in), whether it plays and the
 *   enabled flag. Its strands are placed by its node.
 * - @c "volume": the NanoVDB file of the volume's grids as an asset
 *   reference, the density scale, the albedo, the emission strength at
 *   1500 K, the temperature's scale and offset to kelvin and the enabled
 *   flag. The volume is placed by its node.
 * - @c "water": the body (@c "lake" or @c "ocean"), a lake's size, the
 *   grid's cell size, each of the four waves' direction (degrees),
 *   wavelength, amplitude and steepness (@c "wave0_direction" ...), the
 *   body's colour, the roughness, the ripples' slope and wavelength, what
 *   a metre of it absorbs of each colour, the refraction, the shore
 *   foam's depth and strength and the water's density. The water is
 *   placed by its node.
 * - @c "scatter": the placement rule (assets/scatter.hpp: the spacing,
 *   jitter, density, layer weights, height and slope limits in metres and
 *   degrees, scale range, random yaw, alignment to the normal, sink and
 *   seed), the most copies drawn, the mesh as an asset reference, the
 *   material as a @c "standard" description (drawn instanced), the mask and
 *   the baked placements as asset references. The copies are placed by the
 *   terrain's node.
 * - @c "crowd_display": the archetype it draws (empty: all), its bands'
 *   distances and margin, the meshes' offset from the feet, the impostor
 *   card's size, the most agents a band
 *   draws, the near and mid meshes as asset references and the near, mid
 *   and impostor materials as @c "standard" descriptions (drawn instanced),
 *   and the model and animation texture the near band animates as asset
 *   references, its gaits as text and its cross-fade.
 * - @c "foliage": the layer's description (a @c .foliage.json) and its
 *   plants (a @c .foliage; empty for plants its rules scatter) as asset
 *   references, and the wind's direction, strength and frequency. The
 *   plants are placed by its node.
 * - @c "renderable" and @c "ui_element": registered so they have names,
 *   but what they hold (a mesh source or a UI element built in code) has
 *   no data form yet, so a populated one is saved as a placeholder and left
 *   off a clone.
 */

#include <runtime/components/component_types_areas.hpp>
#include <runtime/components/ui_anchor_component.hpp>
#include <runtime/components/ui_panel_component.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

#include <assets/cache_key.hpp>
#include <assets/material_graph.hpp>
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
#include <rendering_engine/materials/eye_material.hpp>
#include <rendering_engine/materials/material.hpp>
#include <rendering_engine/materials/material_template.hpp>
#include <rendering_engine/materials/phong_material.hpp>
#include <rendering_engine/renderer.hpp>
#include <rendering_engine/resources/asset_cache.hpp>
#include <rendering_engine/resources/mesh_asset.hpp>
#include <runtime/components/camera_component.hpp>
#include <runtime/components/crowd_display_component.hpp>
#include <runtime/components/decal_component.hpp>
#include <runtime/components/fluid_component.hpp>
#include <runtime/components/foliage_component.hpp>
#include <runtime/components/hair_component.hpp>
#include <runtime/components/irradiance_volume_component.hpp>
#include <runtime/components/light_component.hpp>
#include <runtime/components/mesh_component.hpp>
#include <runtime/components/particle_component.hpp>
#include <runtime/components/reflection_probe_component.hpp>
#include <runtime/components/renderable_component.hpp>
#include <runtime/components/scatter_component.hpp>
#include <runtime/components/terrain_component.hpp>
#include <runtime/components/ui_element_component.hpp>
#include <runtime/components/volume_component.hpp>
#include <runtime/components/water_component.hpp>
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

    bool takes_light_function(const light_component& component)
    {
        const light_kind kind = kind_of(component);
        return kind == light_kind::point || kind == light_kind::spot || kind == light_kind::directional;
    }

    bool is_directional_with_function(const light_component& component)
    {
        return kind_of(component) == light_kind::directional && !component.light_function_path().empty();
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

    // The settings an "eye" material carries in a scene file
    // (rendering_engine::eye_look, and its maps as texture references).
    struct eye_description
    {
        rendering_engine::eye_look look{};
        std::string iris_map;
        std::string sclera_map;
    };

    // The settings an "eye_occlusion" material carries in a scene file.
    struct eye_occlusion_description
    {
        rendering_engine::eye_occlusion_look look{};
        std::string occlusion_map;
    };

    // The text of each number of an eye's description, which identifies it.
    std::string eye_key(const eye_description& description)
    {
        std::string key = "eye";
        const auto number = [&key](float value)
        {
            key += '|';
            key += assets::cache_key_number(value);
        };
        const auto vector = [&number](const core::math::vec3& value)
        {
            number(value.x);
            number(value.y);
            number(value.z);
        };
        const rendering_engine::eye_look& look = description.look;
        number(look.geometry.eyeball_radius);
        number(look.geometry.iris_radius);
        number(look.geometry.iris_depth);
        number(look.geometry.ior);
        vector(look.iris_color);
        number(look.pupil_size);
        number(look.iris_concavity);
        number(look.limbus_width);
        number(look.limbus_darkness);
        number(look.iris_map_pupil);
        vector(look.sclera_color);
        number(look.sclera_roughness);
        vector(look.scatter_color);
        number(look.scatter_radius);
        number(look.cornea_roughness);
        number(look.wetness);
        key += '|' + std::to_string(description.iris_map.size()) + ':' + description.iris_map;
        key += '|' + std::to_string(description.sclera_map.size()) + ':' + description.sclera_map;
        return key;
    }

    std::string eye_occlusion_key(const eye_occlusion_description& description)
    {
        const rendering_engine::eye_occlusion_look& look = description.look;
        return "eye_occlusion|" + assets::cache_key_number(look.strength) + '|' +
               assets::cache_key_number(look.lid_extent) + '|' + assets::cache_key_number(look.corner_extent) + '|' +
               assets::cache_key_number(look.falloff) + '|' + description.occlusion_map;
    }

    // The descriptions the live eye materials a scene file named were built
    // from, so a save writes their maps back: by the material, held weakly,
    // so an entry whose material has gone is never read.
    template<typename Description>
    std::unordered_map<const rendering_engine::material*,
                       std::pair<std::weak_ptr<rendering_engine::material>, Description>>&
    built_from()
    {
        static std::unordered_map<const rendering_engine::material*,
                                  std::pair<std::weak_ptr<rendering_engine::material>, Description>>
            descriptions;
        return descriptions;
    }

    template<typename Description>
    void remember_description(const std::shared_ptr<rendering_engine::material>& material,
                              const Description& description)
    {
        auto& descriptions = built_from<Description>();
        std::erase_if(descriptions, [](const auto& entry) { return entry.second.first.expired(); });
        descriptions[material.get()] = {material, description};
    }

    template<typename Description>
    const Description* remembered_description(const rendering_engine::material* material)
    {
        const auto& descriptions = built_from<Description>();
        const auto found = descriptions.find(material);
        if (found == descriptions.end() || found->second.first.expired())
        {
            return nullptr;
        }
        return &found->second.second;
    }

    // Binds the sRGB texture at @p path to @p slot of @p material through the
    // asset cache, warning when it cannot; an empty path leaves it unbound.
    void bind_eye_map(rendering_engine::material& material,
                      std::string_view slot,
                      const std::string& path,
                      const runtime::engine_services* services)
    {
        if (path.empty())
        {
            return;
        }
        if (services == nullptr || services->assets == nullptr)
        {
            LOG_WRN("runtime::mesh_component: no asset cache to load the eye's '%s' with", path.c_str());
            return;
        }
        std::shared_ptr<rendering_engine::texture_asset> texture =
            services->assets->load_texture(core::os::utf8_path(path), assets::color_space::srgb);
        if (texture == nullptr || !material.set_texture(slot, std::move(texture)))
        {
            LOG_WRN("runtime::mesh_component: the eye's map '%s' did not load", path.c_str());
        }
    }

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
        if (const auto* eye = dynamic_cast<const rendering_engine::eye_material*>(material);
            eye != nullptr && template_name == rendering_engine::eye_material_names::template_name)
        {
            // Its maps as a scene file named them; its look as it is now.
            eye_description description;
            if (const eye_description* built = remembered_description<eye_description>(material))
            {
                description = *built;
            }
            description.look = eye->look();
            return material_type("eye")->snapshot(&description);
        }
        if (template_name == rendering_engine::eye_material_names::occlusion_template_name)
        {
            eye_occlusion_description description;
            if (const eye_occlusion_description* built = remembered_description<eye_occlusion_description>(material))
            {
                description = *built;
            }
            if (const std::optional<core::math::vec4> value =
                    material->parameter(rendering_engine::eye_material_names::occlusion))
            {
                description.look = {value->x, value->y, value->z, value->w};
            }
            return material_type("eye_occlusion")->snapshot(&description);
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
        if (value.type == "eye")
        {
            eye_description description;
            if (!material_type("eye")->apply(&description, value, services) ||
                rendering_engine::eye_material_template(materials) == nullptr)
            {
                return nullptr;
            }
            return shared_material(
                eye_key(description),
                [&]() -> std::shared_ptr<rendering_engine::material>
                {
                    std::shared_ptr<rendering_engine::eye_material> eye =
                        materials.create_material_as<rendering_engine::eye_material>(
                            rendering_engine::eye_material_names::template_name);
                    if (eye != nullptr)
                    {
                        eye->set_look(description.look);
                        bind_eye_map(
                            *eye, rendering_engine::eye_material_names::iris_map, description.iris_map, services);
                        bind_eye_map(
                            *eye, rendering_engine::eye_material_names::sclera_map, description.sclera_map, services);
                        remember_description<eye_description>(eye, description);
                    }
                    return eye;
                });
        }
        if (value.type == "eye_occlusion")
        {
            eye_occlusion_description description;
            if (!material_type("eye_occlusion")->apply(&description, value, services) ||
                rendering_engine::eye_occlusion_material_template(materials) == nullptr)
            {
                return nullptr;
            }
            return shared_material(eye_occlusion_key(description),
                                   [&]() -> std::shared_ptr<rendering_engine::material>
                                   {
                                       std::shared_ptr<rendering_engine::material> shell{materials.create_material(
                                           rendering_engine::eye_material_names::occlusion_template_name)};
                                       if (shell != nullptr)
                                       {
                                           rendering_engine::set_eye_occlusion_look(*shell, description.look);
                                           bind_eye_map(*shell,
                                                        rendering_engine::eye_material_names::occlusion_map,
                                                        description.occlusion_map,
                                                        services);
                                           remember_description<eye_occlusion_description>(shell, description);
                                       }
                                       return shell;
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
    // depth_write, fog, order_independent and translucent_shadow.
    template<typename Description>
    runtime::type_builder<Description>& render_state_fields(runtime::type_builder<Description>& builder,
                                                            bool with_opacity)
    {
        using rendering_engine::blend_mode;
        using rendering_engine::translucent_shadow_mode;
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
                [](Description& d, bool value) { d.params.fog = value; })
            .field(
                "order_independent",
                [](const Description& d) { return d.params.order_independent; },
                [](Description& d, bool value) { d.params.order_independent = value; })
            .field(
                "translucent_shadow",
                [](const Description& d) { return d.params.translucent_shadow; },
                [](Description& d, translucent_shadow_mode value)
                {
                    if (value > translucent_shadow_mode::colored)
                    {
                        return false;
                    }
                    d.params.translucent_shadow = value;
                    return true;
                })
            .enumerators({{"opaque", static_cast<int64_t>(translucent_shadow_mode::opaque)},
                          {"dithered", static_cast<int64_t>(translucent_shadow_mode::dithered)},
                          {"colored", static_cast<int64_t>(translucent_shadow_mode::colored)}});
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
            .field("subsurface_color", &description::subsurface_color)
            .field("subsurface_radius", &description::subsurface_radius)
            .field("transmission_factor", &description::transmission_factor)
            .field("thickness", &description::thickness)
            .field("attenuation_distance", &description::attenuation_distance)
            .field("attenuation_color", &description::attenuation_color)
            .field("diffuse_transmission_factor", &description::diffuse_transmission_factor)
            .field("diffuse_transmission_color", &description::diffuse_transmission_color)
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
            .asset("texture")
            .field("transmission_map", &description::transmission_map)
            .asset("texture")
            .field("thickness_map", &description::thickness_map)
            .asset("texture")
            .field("diffuse_transmission_map", &description::diffuse_transmission_map)
            .asset("texture")
            .field("diffuse_transmission_color_map", &description::diffuse_transmission_color_map)
            .asset("texture");

        registry.register_object<phong_description>("phong")
            .field("diffuse", &phong_description::diffuse)
            .color()
            .field("specular", &phong_description::specular)
            .color()
            .field("shininess", &phong_description::shininess);
        registry.register_object<basic_description>("basic").field("color", &basic_description::color).color();

        // An eye's look, flattened into fields of its own.
        const auto eye_float = [](float rendering_engine::eye_look::*member)
        {
            return std::make_pair([member](const eye_description& d) { return d.look.*member; },
                                  [member](eye_description& d, float value) { d.look.*member = value; });
        };
        const auto eye_geometry = [](float rendering_engine::eye_geometry::*member)
        {
            return std::make_pair([member](const eye_description& d) { return d.look.geometry.*member; },
                                  [member](eye_description& d, float value) { d.look.geometry.*member = value; });
        };
        const auto eye_color = [](core::math::vec3 rendering_engine::eye_look::*member)
        {
            return std::make_pair([member](const eye_description& d) { return d.look.*member; },
                                  [member](eye_description& d, const core::math::vec3& value)
                                  { d.look.*member = value; });
        };
        auto eye = registry.register_object<eye_description>("eye");
        const auto add_float = [&eye](const char* name, auto accessors)
        { eye.field(name, accessors.first, accessors.second); };
        add_float("eyeball_radius", eye_geometry(&rendering_engine::eye_geometry::eyeball_radius));
        add_float("iris_radius", eye_geometry(&rendering_engine::eye_geometry::iris_radius));
        add_float("iris_depth", eye_geometry(&rendering_engine::eye_geometry::iris_depth));
        add_float("ior", eye_geometry(&rendering_engine::eye_geometry::ior));
        {
            const auto accessors = eye_color(&rendering_engine::eye_look::iris_color);
            eye.field("iris_color", accessors.first, accessors.second).color();
        }
        add_float("pupil_size", eye_float(&rendering_engine::eye_look::pupil_size));
        add_float("iris_concavity", eye_float(&rendering_engine::eye_look::iris_concavity));
        add_float("limbus_width", eye_float(&rendering_engine::eye_look::limbus_width));
        add_float("limbus_darkness", eye_float(&rendering_engine::eye_look::limbus_darkness));
        add_float("iris_map_pupil", eye_float(&rendering_engine::eye_look::iris_map_pupil));
        {
            const auto accessors = eye_color(&rendering_engine::eye_look::sclera_color);
            eye.field("sclera_color", accessors.first, accessors.second).color();
        }
        add_float("sclera_roughness", eye_float(&rendering_engine::eye_look::sclera_roughness));
        {
            const auto accessors = eye_color(&rendering_engine::eye_look::scatter_color);
            eye.field("scatter_color", accessors.first, accessors.second);
        }
        add_float("scatter_radius", eye_float(&rendering_engine::eye_look::scatter_radius));
        add_float("cornea_roughness", eye_float(&rendering_engine::eye_look::cornea_roughness));
        add_float("wetness", eye_float(&rendering_engine::eye_look::wetness));
        eye.field("iris_map", &eye_description::iris_map).asset("texture");
        eye.field("sclera_map", &eye_description::sclera_map).asset("texture");

        const auto occlusion_float = [](float rendering_engine::eye_occlusion_look::*member)
        {
            return std::make_pair([member](const eye_occlusion_description& d) { return d.look.*member; },
                                  [member](eye_occlusion_description& d, float value) { d.look.*member = value; });
        };
        auto occlusion = registry.register_object<eye_occlusion_description>("eye_occlusion");
        for (const auto& [name, member] :
             {std::pair{"strength", &rendering_engine::eye_occlusion_look::strength},
              std::pair{"lid_extent", &rendering_engine::eye_occlusion_look::lid_extent},
              std::pair{"corner_extent", &rendering_engine::eye_occlusion_look::corner_extent},
              std::pair{"falloff", &rendering_engine::eye_occlusion_look::falloff}})
        {
            const auto accessors = occlusion_float(member);
            occlusion.field(name, accessors.first, accessors.second);
        }
        occlusion.field("occlusion_map", &eye_occlusion_description::occlusion_map).asset("texture");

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
                "infinite_far",
                [](const camera_component& c) { return perspective_of(c)->has_infinite_far(); },
                [](camera_component& c, bool value)
                { dynamic_cast<rendering_engine::perspective_camera&>(*c.get()).set_infinite_far(value); })
            .when(is_perspective)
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
                "lens_flare",
                [](const camera_component& c) { return lens_of(c).lens_flare; },
                [](camera_component& c, float value)
                { edit_lens(c, [value](rendering_engine::lens_settings& lens) { lens.lens_flare = value; }); })
            .when(has_camera)
            .field(
                "chromatic_aberration",
                [](const camera_component& c) { return lens_of(c).chromatic_aberration; },
                [](camera_component& c, float value) {
                    edit_lens(c, [value](rendering_engine::lens_settings& lens) { lens.chromatic_aberration = value; });
                })
            .when(has_camera)
            .field(
                "vignette",
                [](const camera_component& c) { return lens_of(c).vignette; },
                [](camera_component& c, float value)
                { edit_lens(c, [value](rendering_engine::lens_settings& lens) { lens.vignette = value; }); })
            .when(has_camera)
            .field(
                "film_grain",
                [](const camera_component& c) { return lens_of(c).film_grain; },
                [](camera_component& c, float value)
                { edit_lens(c, [value](rendering_engine::lens_settings& lens) { lens.film_grain = value; }); })
            .when(has_camera)
            .field(
                "sharpen",
                [](const camera_component& c) { return lens_of(c).sharpen; },
                [](camera_component& c, float value)
                { edit_lens(c, [value](rendering_engine::lens_settings& lens) { lens.sharpen = value; }); })
            .when(has_camera)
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
            .field("dynamic", &volume::dynamic, &volume::set_dynamic)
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
                "ies_profile",
                [](const light_component& c) { return c.ies_profile_path(); },
                [](light_component& c, const std::string& path, const runtime::engine_services* services)
                { c.set_ies_profile(path, services); })
            .asset("ies_profile")
            .when(is_point_or_spot)
            .field(
                "light_function",
                [](const light_component& c) { return c.light_function_path(); },
                [](light_component& c, const std::string& path, const runtime::engine_services* services)
                { c.set_light_function(path, services); })
            .asset("material_graph")
            .when(takes_light_function)
            .field(
                "light_function_size", &light_component::light_function_size, &light_component::set_light_function_size)
            .when(is_directional_with_function)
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

    // A float of the volume's settings, by member.
    void add_volume_float_field(runtime::type_builder<runtime::volume_component>& type,
                                const char* name,
                                float rendering_engine::volume_settings::*member)
    {
        type.field(
            name,
            [member](const runtime::volume_component& c) { return c.settings().*member; },
            [member](runtime::volume_component& c, float value) { c.settings().*member = value; });
    }

    void register_volume(runtime::type_registry& registry)
    {
        using runtime::volume_component;
        auto volume = registry.register_component<volume_component>("volume");
        volume
            .field(
                "volume",
                [](const volume_component& c) { return c.volume_path(); },
                [](volume_component& c, const std::string& path) { c.set_volume(path); })
            .asset("volume");
        add_volume_float_field(volume, "density_scale", &rendering_engine::volume_settings::density_scale);
        volume
            .field(
                "albedo",
                [](const volume_component& c) { return c.settings().albedo; },
                [](volume_component& c, const math::vec3& value) { c.settings().albedo = value; })
            .color();
        add_volume_float_field(volume, "emission_strength", &rendering_engine::volume_settings::emission_strength);
        add_volume_float_field(volume, "temperature_scale", &rendering_engine::volume_settings::temperature_scale);
        add_volume_float_field(volume, "temperature_offset", &rendering_engine::volume_settings::temperature_offset);
        volume.field(
            "enabled",
            [](const volume_component& c) { return c.settings().enabled; },
            [](volume_component& c, bool value) { c.settings().enabled = value; });
    }

    // A float of the fluid's simulation settings, by member.
    void add_fluid_float_field(runtime::type_builder<runtime::fluid_component>& type,
                               const char* name,
                               float rendering_engine::fluid_settings::*member)
    {
        type.field(
            name,
            [member](const runtime::fluid_component& c) { return c.settings().*member; },
            [member](runtime::fluid_component& c, float value) { c.settings().*member = value; });
    }

    // A shape field of a fluid's source or obstacle.
    template<typename Getter>
    void add_fluid_shape_field(runtime::type_builder<runtime::fluid_component>& type,
                               const std::string& name,
                               Getter shape_of)
    {
        using rendering_engine::fluid_shape;
        type.field(
                name,
                [shape_of](const runtime::fluid_component& c)
                { return shape_of(const_cast<runtime::fluid_component&>(c)); },
                [shape_of](runtime::fluid_component& c, fluid_shape value)
                {
                    if (value > fluid_shape::box)
                    {
                        return false;
                    }
                    shape_of(c) = value;
                    return true;
                })
            .enumerators({{"none", static_cast<int64_t>(fluid_shape::none)},
                          {"sphere", static_cast<int64_t>(fluid_shape::sphere)},
                          {"box", static_cast<int64_t>(fluid_shape::box)}});
    }

    // A vec3 field of a fluid's source or obstacle.
    template<typename Getter>
    void add_fluid_vec3_field(runtime::type_builder<runtime::fluid_component>& type, const std::string& name, Getter of)
    {
        type.field(
            name,
            [of](const runtime::fluid_component& c) { return of(const_cast<runtime::fluid_component&>(c)); },
            [of](runtime::fluid_component& c, const math::vec3& value) { of(c) = value; });
    }

    // A float field of a fluid's source.
    template<typename Getter>
    void add_fluid_rate_field(runtime::type_builder<runtime::fluid_component>& type, const std::string& name, Getter of)
    {
        type.field(
            name,
            [of](const runtime::fluid_component& c) { return of(const_cast<runtime::fluid_component&>(c)); },
            [of](runtime::fluid_component& c, float value) { of(c) = value; });
    }

    void register_fluid(runtime::type_registry& registry)
    {
        using runtime::fluid_component;
        using settings = rendering_engine::fluid_settings;
        auto fluid = registry.register_component<fluid_component>("fluid");
        const char* const axes[3] = {"resolution_x", "resolution_y", "resolution_z"};
        for (std::size_t axis = 0; axis < 3; ++axis)
        {
            fluid.field(
                axes[axis],
                [axis](const fluid_component& c) { return static_cast<int64_t>(c.settings().resolution[axis]); },
                [axis](fluid_component& c, int64_t value)
                {
                    if (value < 4 || value > static_cast<int64_t>(rendering_engine::max_fluid_resolution))
                    {
                        return false;
                    }
                    c.settings().resolution[axis] = static_cast<uint32_t>(value);
                    return true;
                });
        }
        add_fluid_float_field(fluid, "cell_size", &settings::cell_size);
        add_fluid_float_field(fluid, "buoyancy", &settings::buoyancy);
        add_fluid_float_field(fluid, "weight", &settings::weight);
        add_fluid_float_field(fluid, "ambient_temperature", &settings::ambient_temperature);
        add_fluid_float_field(fluid, "cooling", &settings::cooling);
        add_fluid_float_field(fluid, "density_dissipation", &settings::density_dissipation);
        add_fluid_float_field(fluid, "velocity_dissipation", &settings::velocity_dissipation);
        add_fluid_float_field(fluid, "vorticity", &settings::vorticity);
        fluid.field(
            "pressure_iterations",
            [](const fluid_component& c) { return static_cast<int64_t>(c.settings().pressure_iterations); },
            [](fluid_component& c, int64_t value)
            {
                if (value < 2 || value > 200)
                {
                    return false;
                }
                c.settings().pressure_iterations = static_cast<uint32_t>(value);
                return true;
            });
        add_fluid_float_field(fluid, "time_step", &settings::time_step);
        fluid.field(
            "density_scale",
            [](const fluid_component& c) { return c.look().density_scale; },
            [](fluid_component& c, float value) { c.look().density_scale = value; });
        fluid
            .field(
                "albedo",
                [](const fluid_component& c) { return c.look().albedo; },
                [](fluid_component& c, const math::vec3& value) { c.look().albedo = value; })
            .color();
        fluid.field(
            "emission_strength",
            [](const fluid_component& c) { return c.look().emission_strength; },
            [](fluid_component& c, float value) { c.look().emission_strength = value; });
        for (std::size_t s = 0; s < rendering_engine::max_fluid_sources; ++s)
        {
            const std::string prefix = "source" + std::to_string(s) + "_";
            add_fluid_shape_field(fluid,
                                  prefix + "shape",
                                  [s](fluid_component& c) -> rendering_engine::fluid_shape&
                                  { return c.settings().sources[s].shape; });
            add_fluid_vec3_field(fluid,
                                 prefix + "center",
                                 [s](fluid_component& c) -> math::vec3& { return c.settings().sources[s].center; });
            add_fluid_vec3_field(fluid,
                                 prefix + "size",
                                 [s](fluid_component& c) -> math::vec3& { return c.settings().sources[s].size; });
            add_fluid_rate_field(fluid,
                                 prefix + "density_rate",
                                 [s](fluid_component& c) -> float& { return c.settings().sources[s].density_rate; });
            add_fluid_rate_field(fluid,
                                 prefix + "temperature_rate",
                                 [s](fluid_component& c) -> float&
                                 { return c.settings().sources[s].temperature_rate; });
            add_fluid_vec3_field(fluid,
                                 prefix + "velocity",
                                 [s](fluid_component& c) -> math::vec3& { return c.settings().sources[s].velocity; });
        }
        for (std::size_t o = 0; o < rendering_engine::max_fluid_obstacles; ++o)
        {
            const std::string prefix = "obstacle" + std::to_string(o) + "_";
            add_fluid_shape_field(fluid,
                                  prefix + "shape",
                                  [o](fluid_component& c) -> rendering_engine::fluid_shape&
                                  { return c.settings().obstacles[o].shape; });
            add_fluid_vec3_field(fluid,
                                 prefix + "center",
                                 [o](fluid_component& c) -> math::vec3& { return c.settings().obstacles[o].center; });
            add_fluid_vec3_field(fluid,
                                 prefix + "size",
                                 [o](fluid_component& c) -> math::vec3& { return c.settings().obstacles[o].size; });
        }
        fluid.field(
            "playing",
            [](const fluid_component& c) { return c.playing(); },
            [](fluid_component& c, bool value) { c.set_playing(value); });
        fluid.field(
            "enabled",
            [](const fluid_component& c) { return c.enabled; },
            [](fluid_component& c, bool value) { c.enabled = value; });
    }

    void register_hair(runtime::type_registry& registry)
    {
        using runtime::hair_component;
        auto hair = registry.register_component<hair_component>("hair");
        hair.field("model", &hair_component::model).asset("model");
        hair.field("strands_node", &hair_component::strands_node);
        hair.field("groom", &hair_component::groom).asset("groom");
        hair.field(
            "guides",
            [](const hair_component& c) { return static_cast<int64_t>(c.guides); },
            [](hair_component& c, int64_t value)
            {
                if (value < 1 || value > 1'000'000)
                {
                    return false;
                }
                c.guides = static_cast<uint32_t>(value);
                return true;
            });
        hair.field("gravity", &hair_component::gravity);
        hair.field("wind", &hair_component::wind);
        hair.field("damping", &hair_component::damping);
        hair.field("root_stiffness", &hair_component::root_stiffness);
        hair.field("tip_stiffness", &hair_component::tip_stiffness);
        hair.field("time_step", &hair_component::time_step);
        hair.field("teleport_distance", &hair_component::teleport_distance);
        hair.field("color", &hair_component::color).color();
        hair.field("roughness", &hair_component::roughness);
        hair.field("width_scale", &hair_component::width_scale);
        hair.field("card_error", &hair_component::card_error);
        hair.field("casts_shadows", &hair_component::casts_shadows);
        hair.field(
            "collider_count",
            [](const hair_component& c) { return static_cast<int64_t>(c.collider_count); },
            [](hair_component& c, int64_t value)
            {
                if (value < 0 || value > static_cast<int64_t>(rendering_engine::max_hair_capsules))
                {
                    return false;
                }
                c.collider_count = static_cast<uint32_t>(value);
                return true;
            });
        for (std::size_t i = 0; i < rendering_engine::max_hair_capsules; ++i)
        {
            const std::string prefix = "collider" + std::to_string(i) + "_";
            hair.field(
                prefix + "a",
                [i](const hair_component& c) { return c.colliders[i].a; },
                [i](hair_component& c, const math::vec3& value) { c.colliders[i].a = value; });
            hair.field(
                prefix + "b",
                [i](const hair_component& c) { return c.colliders[i].b; },
                [i](hair_component& c, const math::vec3& value) { c.colliders[i].b = value; });
            hair.field(
                prefix + "radius",
                [i](const hair_component& c) { return c.colliders[i].radius; },
                [i](hair_component& c, float value) { c.colliders[i].radius = value; });
            hair.field(
                prefix + "node",
                [i](const hair_component& c) { return c.colliders[i].node; },
                [i](hair_component& c, const std::string& value) { c.colliders[i].node = value; });
        }
        hair.field(
            "playing",
            [](const hair_component& c) { return c.playing(); },
            [](hair_component& c, bool value) { c.set_playing(value); });
        hair.field("enabled", &hair_component::enabled);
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
                "apron",
                [](const component& c) { return c.apron(); },
                [](component& c, bool value) { c.set_apron(value); })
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
            .field(
                "virtual_albedo",
                [](const component& c) { return c.virtual_albedo_path(); },
                [](component& c, const std::string& path, const runtime::engine_services* services)
                { c.set_virtual_albedo(path, services != nullptr ? services->assets : nullptr); })
            .asset("texture")
            .field("virtual_texels_per_metre", &component::virtual_texels_per_metre)
            .field("lod_distance", &component::lod_distance)
            .field("casts_shadow", &component::casts_shadow)
            .field(
                "joined_edges",
                [](const component& c) { return static_cast<int64_t>(c.joined_edges); },
                [](component& c, int64_t value)
                {
                    if (value < 0 || value > assets::terrain_edge::all)
                    {
                        return false;
                    }
                    c.joined_edges = static_cast<uint8_t>(value);
                    return true;
                })
            .field("source_size", &component::source_size)
            .field("source_offset", &component::source_offset);
    }

    // A float of a water surface's wave, by member.
    void add_water_wave_field(runtime::type_builder<runtime::water_component>& type,
                              uint32_t wave,
                              const char* name,
                              float rendering_engine::gerstner_wave::*member)
    {
        type.field(
            "wave" + std::to_string(wave) + "_" + name,
            [wave, member](const runtime::water_component& c) { return c.waves[wave].*member; },
            [wave, member](runtime::water_component& c, float value) { c.waves[wave].*member = value; });
    }

    // A float of a water surface's look, by member.
    void add_water_look_field(runtime::type_builder<runtime::water_component>& type,
                              const char* name,
                              float rendering_engine::water_look::*member)
    {
        type.field(
            name,
            [member](const runtime::water_component& c) { return c.look.*member; },
            [member](runtime::water_component& c, float value) { c.look.*member = value; });
    }

    void register_water(runtime::type_registry& registry)
    {
        using component = runtime::water_component;
        using rendering_engine::water_body;
        auto water = registry.register_component<component>("water");
        water
            .field(
                "body",
                [](const component& c) { return c.body; },
                [](component& c, water_body value) { c.body = value; })
            .enumerators(
                {{"lake", static_cast<int64_t>(water_body::lake)}, {"ocean", static_cast<int64_t>(water_body::ocean)}})
            .field("size", &component::size)
            .field("cell_size", &component::cell_size);
        for (uint32_t wave = 0; wave < rendering_engine::water_max_waves; ++wave)
        {
            add_water_wave_field(water, wave, "direction", &rendering_engine::gerstner_wave::direction);
            add_water_wave_field(water, wave, "wavelength", &rendering_engine::gerstner_wave::wavelength);
            add_water_wave_field(water, wave, "amplitude", &rendering_engine::gerstner_wave::amplitude);
            add_water_wave_field(water, wave, "steepness", &rendering_engine::gerstner_wave::steepness);
        }
        water
            .field(
                "color",
                [](const component& c) { return c.look.body; },
                [](component& c, const math::vec4& value) { c.look.body = value; })
            .color();
        add_water_look_field(water, "roughness", &rendering_engine::water_look::roughness);
        add_water_look_field(water, "ripple_strength", &rendering_engine::water_look::ripple_strength);
        add_water_look_field(water, "ripple_wavelength", &rendering_engine::water_look::ripple_wavelength);
        water.field(
            "absorption",
            [](const component& c) { return c.look.absorption; },
            [](component& c, const math::vec3& value) { c.look.absorption = value; });
        add_water_look_field(water, "refraction", &rendering_engine::water_look::refraction);
        add_water_look_field(water, "foam_width", &rendering_engine::water_look::foam_width);
        add_water_look_field(water, "foam_strength", &rendering_engine::water_look::foam_strength);
        water.field("density", &component::density);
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

    void register_ui_panel(runtime::type_registry& registry)
    {
        // Every field is read as the panel builds, so a tool sets one on a copy of the component.
        using component = runtime::ui_panel_component;
        auto panel = registry.register_component<component>("ui_panel");
        panel.field("document", &component::document).asset("ui").construct_only();
        panel.field("width", &component::width).construct_only();
        panel.field("height", &component::height).construct_only();
        panel.field("size", &component::size).construct_only();
        panel.field("scale", &component::scale).construct_only();
        panel.field("lit", &component::lit).construct_only();
        panel.field("two_sided", &component::two_sided).construct_only();
        panel.field("background", &component::background).color().construct_only();
        panel.field("font", &component::font).asset("font").construct_only();
    }

    template<typename Builder>
    void add_ui_anchor_setting(Builder& anchor, const char* name, float runtime::ui_anchor_settings::*member)
    {
        anchor.field(
            name,
            [member](const runtime::ui_anchor_component& c) { return c.settings.*member; },
            [member](runtime::ui_anchor_component& c, float value) { c.settings.*member = value; });
    }

    void register_ui_anchor(runtime::type_registry& registry)
    {
        // The document, its font and its box are read as it builds; the rest every frame.
        using component = runtime::ui_anchor_component;
        auto anchor = registry.register_component<component>("ui_anchor");
        anchor.field("document", &component::document).asset("ui").construct_only();
        anchor.field("font", &component::font).asset("font").construct_only();
        anchor.field("box", &component::box).construct_only();
        anchor.field("pivot", &component::pivot);
        anchor.field("offset", &component::offset);
        add_ui_anchor_setting(anchor, "reference_distance", &runtime::ui_anchor_settings::reference_distance);
        add_ui_anchor_setting(anchor, "min_scale", &runtime::ui_anchor_settings::min_scale);
        add_ui_anchor_setting(anchor, "max_scale", &runtime::ui_anchor_settings::max_scale);
        add_ui_anchor_setting(anchor, "max_distance", &runtime::ui_anchor_settings::max_distance);
        anchor.field(
            "clamp_to_edge",
            [](const component& c) { return c.settings.clamp_to_edge; },
            [](component& c, bool value) { c.settings.clamp_to_edge = value; });
        add_ui_anchor_setting(anchor, "edge_margin", &runtime::ui_anchor_settings::edge_margin);
        anchor
            .field(
                "occlusion",
                [](const component& c) { return c.occlusion; },
                [](component& c, runtime::ui_anchor_occlusion value) { c.occlusion = value; })
            .enumerators({{"none", static_cast<int64_t>(runtime::ui_anchor_occlusion::none)},
                          {"physics", static_cast<int64_t>(runtime::ui_anchor_occlusion::physics)}});
        anchor.field("occluded_opacity", &component::occluded_opacity);
        anchor.field("fade_time", &component::fade_time);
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
            .field(
                "hlod",
                [](const mesh_component& c) { return c.hlod; },
                [](mesh_component& c, assets::hlod_inclusion value) { c.hlod = value; })
            .enumerators({{"auto", static_cast<int64_t>(assets::hlod_inclusion::automatic)},
                          {"include", static_cast<int64_t>(assets::hlod_inclusion::include)},
                          {"exclude", static_cast<int64_t>(assets::hlod_inclusion::exclude)}})
            .placeholder_reason(mesh_placeholder_reason)
            .lossy_reason(mesh_lossy_reason)
            .uncopyable_reason(
                [](const mesh_component& c) -> std::string
                { return c.has_private_mesh() ? "its mesh is a private upload, which cannot be shared" : ""; });
    }

    // The material an instanced draw of @p owner (the component type, which
    // its warnings name) draws with: the standard material the description
    // @p value describes, drawn instanced.
    std::optional<std::shared_ptr<rendering_engine::material>> resolve_instanced_material(
        const runtime::object_value& value, const runtime::engine_services* services, const char* owner)
    {
        if (value.empty())
        {
            return std::shared_ptr<rendering_engine::material>{};
        }
        if (value.type != "standard")
        {
            LOG_WRN("%s: its instances draw with a 'standard' material, not a '%s' one", owner, value.type.c_str());
            return std::nullopt;
        }
        if (services == nullptr || services->renderer == nullptr)
        {
            LOG_WRN("%s: no renderer to build its material with", owner);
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

    // The material a scatter's copies draw with.
    std::optional<std::shared_ptr<rendering_engine::material>>
    resolve_scatter_material(const runtime::object_value& value, const runtime::engine_services* services)
    {
        return resolve_instanced_material(value, services, "runtime::scatter_component");
    }

    // The material a crowd display's band draws with.
    std::optional<std::shared_ptr<rendering_engine::material>>
    resolve_crowd_display_material(const runtime::object_value& value, const runtime::engine_services* services)
    {
        return resolve_instanced_material(value, services, "runtime::crowd_display_component");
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

    void register_crowd_display(runtime::type_registry& registry)
    {
        using component = runtime::crowd_display_component;
        using bands = runtime::crowd::display_bands;
        auto display = registry.register_component<component>("crowd_display");
        display.field("archetype", &component::archetype);
        const auto add_band = [&display](const char* name, float bands::*member)
        {
            display.field(
                name,
                [member](const component& c) { return c.bands.*member; },
                [member](component& c, float value) { c.bands.*member = value; });
        };
        add_band("mid_distance", &bands::mid_distance);
        add_band("impostor_distance", &bands::impostor_distance);
        add_band("max_distance", &bands::max_distance);
        // A negative margin counts as 0 (runtime/crowd/display_bands.hpp), and loads as one.
        display.field(
            "margin",
            [](const component& c) { return c.bands.margin; },
            [](component& c, float value) { c.bands.margin = std::max(value, 0.0f); });
        const auto describe = [](const std::shared_ptr<rendering_engine::material>& material)
        { return describe_material(material.get()); };
        display.field("mesh_offset", &component::mesh_offset)
            .field("impostor_width", &component::impostor_width)
            .field("impostor_height", &component::impostor_height)
            .field("max_instances", &component::max_instances)
            .field(
                "near_mesh",
                [](const component& c) { return c.near_mesh(); },
                [](component& c, std::shared_ptr<rendering_engine::mesh_asset> mesh)
                { c.set_near_mesh(std::move(mesh)); },
                mesh_reference_of,
                resolve_mesh)
            .asset("mesh")
            .field(
                "mid_mesh",
                [](const component& c) { return c.mid_mesh(); },
                [](component& c, std::shared_ptr<rendering_engine::mesh_asset> mesh)
                { c.set_mid_mesh(std::move(mesh)); },
                mesh_reference_of,
                resolve_mesh)
            .asset("mesh")
            .field(
                "near_material",
                [](const component& c) { return c.near_material(); },
                [](component& c, std::shared_ptr<rendering_engine::material> material)
                { c.set_near_material(std::move(material)); },
                describe,
                resolve_crowd_display_material)
            .field(
                "mid_material",
                [](const component& c) { return c.mid_material(); },
                [](component& c, std::shared_ptr<rendering_engine::material> material)
                { c.set_mid_material(std::move(material)); },
                describe,
                resolve_crowd_display_material)
            .field(
                "impostor_material",
                [](const component& c) { return c.impostor_material(); },
                [](component& c, std::shared_ptr<rendering_engine::material> material)
                { c.set_impostor_material(std::move(material)); },
                describe,
                resolve_crowd_display_material)
            .field("near_model", &component::near_model)
            .asset("model")
            .field("near_animation", &component::near_animation)
            .asset("animation_texture")
            .field("near_gaits", &component::near_gaits)
            .field("near_fade", &component::near_fade);
    }

    void register_foliage(runtime::type_registry& registry)
    {
        using component = runtime::foliage_component;
        registry.register_component<component>("foliage")
            .field(
                "layer",
                [](const component& c) { return c.layer_reference(); },
                [](component& c, const std::string& reference, const runtime::engine_services* services)
                { c.set_layer(reference, services); })
            .asset("foliage_layer")
            .field(
                "instances",
                [](const component& c) { return c.instances_reference(); },
                [](component& c, const std::string& reference, const runtime::engine_services* services)
                { c.set_instances(reference, services); })
            .asset("foliage")
            .field(
                "wind_direction",
                [](const component& c) { return c.wind.direction; },
                [](component& c, const math::vec2& value) { c.wind.direction = value; })
            .field(
                "wind_strength",
                [](const component& c) { return c.wind.strength; },
                [](component& c, float value) { c.wind.strength = value; })
            .field(
                "wind_frequency",
                [](const component& c) { return c.wind.frequency; },
                [](component& c, float value) { c.wind.frequency = value; });
    }
} // namespace

void runtime::register_rendering_component_types(type_registry& registry)
{
    register_material_types(registry);
    register_camera(registry);
    register_light(registry);
    register_reflection_probe(registry);
    register_irradiance_volume(registry);
    register_decal(registry);
    register_volume(registry);
    register_fluid(registry);
    register_hair(registry);
    register_terrain(registry);
    register_water(registry);
    register_particles(registry);
    register_scatter(registry);
    register_crowd_display(registry);
    register_foliage(registry);
    register_ui_panel(registry);
    register_ui_anchor(registry);
    register_mesh(registry);
}

void runtime::register_code_built_component_types(type_registry& registry)
{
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
}
