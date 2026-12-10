// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file material_bindings.cpp
 * @brief The @c materials table and the material handle type: material
 *        instances made from scripts, their parameters, keywords, textures
 *        and render state (runtime/scripting/lua_behavior.hpp lists the
 *        API).
 *
 * A handle shares ownership of its instance, so a material a script made
 * lives while the script or a mesh drawing with it holds it. Parameters are
 * written by name: a template's declared parameters and texture slots
 * through the material's by-name setters, and the built-in templates'
 * own settings (a standard material's @c base_color, a phong material's
 * @c diffuse, ...) through their instance types, so one @c set works on
 * every template.
 */

#define LOG_CATEGORY "script"

#include <runtime/scripting/lua_state.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <exception>
#include <initializer_list>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <assets/color.hpp>
#include <core/math/math.hpp>
#include <core/os/os.hpp>
#include <rendering_engine/material_library.hpp>
#include <rendering_engine/materials/basic_material.hpp>
#include <rendering_engine/materials/eye_material.hpp>
#include <rendering_engine/materials/instanced_material.hpp>
#include <rendering_engine/materials/line_material.hpp>
#include <rendering_engine/materials/material.hpp>
#include <rendering_engine/materials/material_template.hpp>
#include <rendering_engine/materials/phong_material.hpp>
#include <rendering_engine/materials/point_cloud_material.hpp>
#include <rendering_engine/materials/standard_material.hpp>
#include <rendering_engine/render_texture.hpp>
#include <rendering_engine/renderer.hpp>
#include <rendering_engine/resources/asset_cache.hpp>
#include <rendering_engine/resources/texture_asset.hpp>
#include <runtime/components/mesh_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/scene_assets.hpp>

namespace
{
    namespace math = core::math;
    using runtime::scripting::asset_handle;
    using runtime::scripting::material_handle;
    using runtime::scripting::node_ref;
    using runtime::scripting::raise;

    // The renderer, when its material library is up on the device; an error otherwise.
    rendering_engine::renderer& renderer_of(const runtime::engine_services* services)
    {
        if (services == nullptr || services->renderer == nullptr || !services->renderer->materials().is_initialized())
        {
            raise("materials need a running renderer");
        }
        return *services->renderer;
    }

    std::uint8_t to_byte(float channel)
    {
        return static_cast<std::uint8_t>(std::lround(std::clamp(channel, 0.0f, 1.0f) * 255.0f));
    }

    // A vec3 or vec4 value as a colour (a vec3 is opaque); nullopt for anything else.
    std::optional<assets::color> color_of(const sol::object& value)
    {
        if (value.is<math::vec4>())
        {
            const auto v = value.as<math::vec4>();
            return assets::color{to_byte(v.x), to_byte(v.y), to_byte(v.z), to_byte(v.w)};
        }
        if (value.is<math::vec3>())
        {
            const auto v = value.as<math::vec3>();
            return assets::color{to_byte(v.x), to_byte(v.y), to_byte(v.z), 255};
        }
        return std::nullopt;
    }

    std::string kind_of(const sol::object& value)
    {
        return sol::type_name(value.lua_state(), value.get_type());
    }

    // Writes one of a built-in template's own settings; false when @p material has no setting @p name.
    bool set_builtin(rendering_engine::material& material, const std::string& name, const sol::object& value)
    {
        const auto number = [&]() -> float
        {
            if (value.get_type() != sol::type::number)
            {
                raise("material setting '" + name + "' is a number");
            }
            return static_cast<float>(value.as<double>());
        };
        const auto color = [&]() -> assets::color
        {
            const std::optional<assets::color> held = color_of(value);
            if (!held.has_value())
            {
                raise("material setting '" + name + "' is a colour: a vec3 or vec4");
            }
            return *held;
        };
        if (auto* eye = dynamic_cast<rendering_engine::eye_material*>(&material))
        {
            // An eye's look by its settings' names, written through its look
            // so its scattering profile follows.
            const uint32_t width = rendering_engine::eye_look_setting_width(name);
            if (width == 0)
            {
                return false;
            }
            math::vec4 setting{0.0f};
            if (width == 1)
            {
                setting.x = number();
            }
            else if (value.is<math::vec3>())
            {
                const math::vec3 color = value.as<math::vec3>();
                setting = math::vec4{color.x, color.y, color.z, 0.0f};
            }
            else if (value.is<math::vec4>())
            {
                setting = value.as<math::vec4>();
            }
            else
            {
                raise("material setting '" + name + "' is a colour: a vec3 or vec4");
            }
            rendering_engine::eye_look look = eye->look();
            (void)rendering_engine::set_eye_look_setting(look, name, setting);
            eye->set_look(look);
            return true;
        }
        if (auto* standard = dynamic_cast<rendering_engine::standard_material*>(&material))
        {
            if (name == "base_color")
            {
                standard->set_base_color(color());
            }
            else if (name == "emissive")
            {
                standard->set_emissive(color());
            }
            else if (name == "metalness")
            {
                standard->set_metalness(number());
            }
            else if (name == "roughness")
            {
                standard->set_roughness(number());
            }
            else if (name == "emissive_intensity")
            {
                standard->set_emissive_intensity(number());
            }
            else if (name == "occlusion_strength")
            {
                standard->set_occlusion_strength(number());
            }
            else if (name == "ibl_intensity")
            {
                standard->set_ibl_intensity(number());
            }
            else if (name == "ior")
            {
                standard->set_ior(number());
            }
            else if (name == "specular_factor")
            {
                standard->set_specular_factor(number());
            }
            else if (name == "specular_color")
            {
                // Linear, and may exceed 1: a vec3, not a colour of bytes.
                if (!value.is<math::vec3>())
                {
                    raise("material setting 'specular_color' is a vec3");
                }
                standard->set_specular_color(value.as<math::vec3>());
            }
            else if (name == "clearcoat_factor")
            {
                standard->set_clearcoat_factor(number());
            }
            else if (name == "clearcoat_roughness")
            {
                standard->set_clearcoat_roughness(number());
            }
            else if (name == "sheen_color")
            {
                // Linear: a vec3, not a colour of bytes.
                if (!value.is<math::vec3>())
                {
                    raise("material setting 'sheen_color' is a vec3");
                }
                standard->set_sheen_color(value.as<math::vec3>());
            }
            else if (name == "sheen_roughness")
            {
                standard->set_sheen_roughness(number());
            }
            else if (name == "anisotropy_strength")
            {
                standard->set_anisotropy_strength(number());
            }
            else if (name == "anisotropy_rotation")
            {
                standard->set_anisotropy_rotation(number());
            }
            else if (name == "subsurface_color")
            {
                // Fractions of the radius: a vec3, not a colour of bytes.
                if (!value.is<math::vec3>())
                {
                    raise("material setting 'subsurface_color' is a vec3");
                }
                standard->set_subsurface_color(value.as<math::vec3>());
            }
            else if (name == "subsurface_radius")
            {
                standard->set_subsurface_radius(number());
            }
            else if (name == "transmission_factor")
            {
                standard->set_transmission_factor(number());
            }
            else if (name == "thickness")
            {
                standard->set_thickness(number());
            }
            else if (name == "attenuation_distance")
            {
                standard->set_attenuation_distance(number());
            }
            else if (name == "attenuation_color")
            {
                if (!value.is<math::vec3>())
                {
                    raise("material setting 'attenuation_color' is a vec3");
                }
                standard->set_attenuation_color(value.as<math::vec3>());
            }
            else if (name == "diffuse_transmission_factor")
            {
                standard->set_diffuse_transmission_factor(number());
            }
            else if (name == "diffuse_transmission_color")
            {
                if (!value.is<math::vec3>())
                {
                    raise("material setting 'diffuse_transmission_color' is a vec3");
                }
                standard->set_diffuse_transmission_color(value.as<math::vec3>());
            }
            else if (name == "alpha_cutoff")
            {
                standard->set_alpha_cutoff(number());
            }
            else if (name == "instanced")
            {
                if (value.get_type() != sol::type::boolean)
                {
                    raise("material setting 'instanced' is a boolean");
                }
                standard->set_instanced(value.as<bool>());
            }
            else
            {
                return false;
            }
            return true;
        }
        if (auto* phong = dynamic_cast<rendering_engine::phong_material*>(&material))
        {
            if (name == "diffuse")
            {
                phong->set_diffuse(color());
            }
            else if (name == "specular")
            {
                phong->set_specular(color());
            }
            else if (name == "shininess")
            {
                phong->set_shininess(number());
            }
            else
            {
                return false;
            }
            return true;
        }
        if (auto* basic = dynamic_cast<rendering_engine::basic_material*>(&material))
        {
            if (name == "color")
            {
                basic->set_color(color());
                return true;
            }
        }
        if (auto* instanced = dynamic_cast<rendering_engine::instanced_material*>(&material))
        {
            if (name == "color")
            {
                instanced->set_color(color());
                return true;
            }
        }
        if (auto* line = dynamic_cast<rendering_engine::line_material*>(&material))
        {
            if (name == "color")
            {
                line->set_color(color());
                return true;
            }
        }
        if (auto* points = dynamic_cast<rendering_engine::point_cloud_material*>(&material))
        {
            if (name == "color")
            {
                points->set_color(color());
            }
            else if (name == "size")
            {
                points->set_size(number());
            }
            else if (name == "size_attenuation")
            {
                if (value.get_type() != sol::type::boolean)
                {
                    raise("material setting 'size_attenuation' is a boolean");
                }
                points->set_size_attenuation(value.as<bool>());
            }
            else
            {
                return false;
            }
            return true;
        }
        return false;
    }

    // Writes the parameter @p name the template declares; false when it declares none of that name and kind.
    bool set_declared(rendering_engine::material& material, const std::string& name, const sol::object& value)
    {
        if (value.get_type() == sol::type::number)
        {
            const double number = value.as<double>();
            if (material.set_float(name, static_cast<float>(number)))
            {
                return true;
            }
            if (std::floor(number) == number)
            {
                return material.set_int(name, static_cast<std::int32_t>(number)) ||
                       (number >= 0.0 && material.set_uint(name, static_cast<std::uint32_t>(number)));
            }
            return false;
        }
        if (value.is<math::vec2>())
        {
            return material.set_vector(name, value.as<math::vec2>());
        }
        if (value.is<math::vec3>())
        {
            return material.set_vector(name, value.as<math::vec3>());
        }
        if (value.is<math::vec4>())
        {
            return material.set_vector(name, value.as<math::vec4>());
        }
        return false;
    }

    // The standard material's texture maps, each by the name its scene-file field has, with its colour space.
    struct standard_map
    {
        const char* name;
        void (rendering_engine::standard_material::*set)(std::shared_ptr<rendering_engine::texture_asset>);
        assets::color_space space;
    };

    constexpr standard_map k_standard_maps[] = {
        {"albedo_map", &rendering_engine::standard_material::set_albedo_map, assets::color_space::srgb},
        {"normal_map", &rendering_engine::standard_material::set_normal_map, assets::color_space::linear},
        {"metalness_map", &rendering_engine::standard_material::set_metalness_map, assets::color_space::linear},
        {"roughness_map", &rendering_engine::standard_material::set_roughness_map, assets::color_space::linear},
        {"occlusion_map", &rendering_engine::standard_material::set_occlusion_map, assets::color_space::linear},
        {"orm_map", &rendering_engine::standard_material::set_orm_map, assets::color_space::linear},
        {"emissive_map", &rendering_engine::standard_material::set_emissive_map, assets::color_space::srgb},
        {"specular_map", &rendering_engine::standard_material::set_specular_map, assets::color_space::linear},
        {"specular_color_map", &rendering_engine::standard_material::set_specular_color_map, assets::color_space::srgb},
        {"clearcoat_map", &rendering_engine::standard_material::set_clearcoat_map, assets::color_space::linear},
        {"clearcoat_roughness_map",
         &rendering_engine::standard_material::set_clearcoat_roughness_map,
         assets::color_space::linear},
        {"clearcoat_normal_map",
         &rendering_engine::standard_material::set_clearcoat_normal_map,
         assets::color_space::linear},
        {"sheen_color_map", &rendering_engine::standard_material::set_sheen_color_map, assets::color_space::srgb},
        {"sheen_roughness_map",
         &rendering_engine::standard_material::set_sheen_roughness_map,
         assets::color_space::linear},
        {"anisotropy_map", &rendering_engine::standard_material::set_anisotropy_map, assets::color_space::linear},
        {"transmission_map", &rendering_engine::standard_material::set_transmission_map, assets::color_space::linear},
        {"thickness_map", &rendering_engine::standard_material::set_thickness_map, assets::color_space::linear},
        {"diffuse_transmission_map",
         &rendering_engine::standard_material::set_diffuse_transmission_map,
         assets::color_space::linear},
        {"diffuse_transmission_color_map",
         &rendering_engine::standard_material::set_diffuse_transmission_color_map,
         assets::color_space::srgb},
    };

    const standard_map* find_standard_map(const rendering_engine::material& material, const std::string& name)
    {
        if (dynamic_cast<const rendering_engine::standard_material*>(&material) == nullptr)
        {
            return nullptr;
        }
        for (const standard_map& map : k_standard_maps)
        {
            if (name == map.name)
            {
                return &map;
            }
        }
        return nullptr;
    }

    // The texture @p value names: a render texture, a loaded texture asset handle's own texture, or the file a path
    // or handle names, loaded in @p space.
    std::shared_ptr<rendering_engine::texture_asset>
    texture_of(const runtime::engine_services* services, const sol::object& value, assets::color_space space)
    {
        std::string path;
        if (value.is<runtime::scripting::render_texture_handle>())
        {
            // Shares the render texture's ownership, so the material keeps the texture it samples alive.
            const std::shared_ptr<rendering_engine::render_texture>& texture =
                value.as<const runtime::scripting::render_texture_handle&>().texture;
            return std::shared_ptr<rendering_engine::texture_asset>{texture, texture->asset().get()};
        }
        if (value.is<asset_handle>())
        {
            const auto& handle = value.as<const asset_handle&>();
            if (handle.kind != "texture")
            {
                raise("a texture slot takes a texture, not the " + handle.kind + " asset '" + handle.reference + "'");
            }
            if (handle.resource != nullptr)
            {
                // A texture handle's resource is the texture asset it loaded.
                return std::static_pointer_cast<rendering_engine::texture_asset>(
                    std::const_pointer_cast<void>(handle.resource));
            }
            path = handle.reference;
        }
        else if (value.get_type() == sol::type::string)
        {
            path = value.as<std::string>();
        }
        else
        {
            raise("a texture slot takes a texture asset, a render texture or a path, not a " + kind_of(value));
        }
        renderer_of(services);
        try
        {
            return services->assets->load_texture(core::os::utf8_path(path), space);
        }
        catch (const std::exception& error)
        {
            raise("texture '" + path + "' did not load: " + error.what());
        }
    }

    const char* blend_name(rendering_engine::blend_mode mode)
    {
        switch (mode)
        {
        case rendering_engine::blend_mode::none:
            return "none";
        case rendering_engine::blend_mode::normal:
            return "normal";
        case rendering_engine::blend_mode::additive:
            return "additive";
        case rendering_engine::blend_mode::subtractive:
            return "subtractive";
        case rendering_engine::blend_mode::multiply:
            return "multiply";
        }
        return "normal";
    }

    rendering_engine::blend_mode blend_from(const std::string& name)
    {
        for (const auto mode : {rendering_engine::blend_mode::none,
                                rendering_engine::blend_mode::normal,
                                rendering_engine::blend_mode::additive,
                                rendering_engine::blend_mode::subtractive,
                                rendering_engine::blend_mode::multiply})
        {
            if (name == blend_name(mode))
            {
                return mode;
            }
        }
        raise("a blending mode is 'none', 'normal', 'additive', 'subtractive' or 'multiply', not '" + name + "'");
    }

    const char* translucent_shadow_name(rendering_engine::translucent_shadow_mode mode)
    {
        switch (mode)
        {
        case rendering_engine::translucent_shadow_mode::opaque:
            return "opaque";
        case rendering_engine::translucent_shadow_mode::dithered:
            return "dithered";
        case rendering_engine::translucent_shadow_mode::colored:
            return "colored";
        }
        return "opaque";
    }

    rendering_engine::translucent_shadow_mode translucent_shadow_from(const std::string& name)
    {
        for (const auto mode : {rendering_engine::translucent_shadow_mode::opaque,
                                rendering_engine::translucent_shadow_mode::dithered,
                                rendering_engine::translucent_shadow_mode::colored})
        {
            if (name == translucent_shadow_name(mode))
            {
                return mode;
            }
        }
        raise("a translucent shadow is 'opaque', 'dithered' or 'colored', not '" + name + "'");
    }

    // A render-state flag of the material, read and written through its params.
    template<typename Set>
    auto flag_property(bool rendering_engine::material_params::*member, Set set)
    {
        return sol::property([member](const material_handle& self) { return self.instance->params().*member; },
                             [set](const material_handle& self, bool value) { ((*self.instance).*set)(value); });
    }

    void bind_handle(sol::table& types, runtime::script_host::state& host)
    {
        runtime::script_host::state* owner = &host;
        sol::usertype<material_handle> type = types.new_usertype<material_handle>("material", sol::no_constructor);
        type["template"] =
            sol::readonly_property([](const material_handle& self) { return self.instance->get_template().name(); });
        type["set"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const material_handle& self, const std::string& name, const sol::object& value)
            {
                rendering_engine::material& material = *self.instance;
                if (set_declared(material, name, value) || set_builtin(material, name, value))
                {
                    return;
                }
                raise("material template '" + material.get_template().name() + "' has no parameter '" + name +
                      "' that takes a " + kind_of(value));
            });
        type["get"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const material_handle& self, const std::string& name) -> sol::optional<math::vec4>
            {
                if (const auto* eye = dynamic_cast<const rendering_engine::eye_material*>(self.instance.get()))
                {
                    if (const std::optional<math::vec4> setting = rendering_engine::eye_look_setting(eye->look(), name))
                    {
                        return *setting;
                    }
                }
                const std::optional<math::vec4> value = self.instance->parameter(name);
                if (!value.has_value())
                {
                    return sol::nullopt;
                }
                return *value;
            });
        type["set_texture"] = runtime::scripting::function_member(
            type.lua_state(),
            [owner](const material_handle& self, const std::string& slot, const sol::object& value)
            {
                rendering_engine::material& material = *self.instance;
                if (const standard_map* map = find_standard_map(material, slot))
                {
                    (static_cast<rendering_engine::standard_material&>(material).*
                     map->set)(texture_of(owner->services, value, map->space));
                    return;
                }
                if (!material.set_texture(slot, texture_of(owner->services, value, assets::color_space::srgb)))
                {
                    raise("material template '" + material.get_template().name() + "' has no texture slot '" + slot +
                          "'");
                }
            });
        type["clear_texture"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const material_handle& self, const std::string& slot)
            {
                rendering_engine::material& material = *self.instance;
                if (const standard_map* map = find_standard_map(material, slot))
                {
                    (static_cast<rendering_engine::standard_material&>(material).*map->set)(nullptr);
                    return true;
                }
                return material.clear_texture(slot);
            });
        type["set_keyword"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const material_handle& self, const std::string& name, bool enabled)
            {
                if (!self.instance->set_keyword(name, enabled))
                {
                    raise("material template '" + self.instance->get_template().name() + "' has no keyword '" + name +
                          "'");
                }
            });
        type["has_keyword"] = runtime::scripting::function_member(
            type.lua_state(),
            [](const material_handle& self, const std::string& name) { return self.instance->has_keyword(name); });
        type["opacity"] =
            sol::property([](const material_handle& self) { return self.instance->params().opacity; },
                          [](const material_handle& self, float value) { self.instance->set_opacity(value); });
        type["blending"] = sol::property([](const material_handle& self)
                                         { return std::string{blend_name(self.instance->params().blending)}; },
                                         [](const material_handle& self, const std::string& name)
                                         { self.instance->set_blending(blend_from(name)); });
        type["transparent"] = flag_property(&rendering_engine::material_params::transparent,
                                            &rendering_engine::material::set_transparent);
        type["double_sided"] = flag_property(&rendering_engine::material_params::double_sided,
                                             &rendering_engine::material::set_double_sided);
        type["wireframe"] =
            flag_property(&rendering_engine::material_params::wireframe, &rendering_engine::material::set_wireframe);
        type["depth_test"] =
            flag_property(&rendering_engine::material_params::depth_test, &rendering_engine::material::set_depth_test);
        type["depth_write"] = flag_property(&rendering_engine::material_params::depth_write,
                                            &rendering_engine::material::set_depth_write);
        type["fog"] = flag_property(&rendering_engine::material_params::fog, &rendering_engine::material::set_fog);
        type["order_independent"] = flag_property(&rendering_engine::material_params::order_independent,
                                                  &rendering_engine::material::set_order_independent);
        type["translucent_shadow"] =
            sol::property([](const material_handle& self)
                          { return std::string{translucent_shadow_name(self.instance->params().translucent_shadow)}; },
                          [](const material_handle& self, const std::string& name)
                          { self.instance->set_translucent_shadow(translucent_shadow_from(name)); });
        type["reactive"] =
            sol::property([](const material_handle& self) { return self.instance->reactive(); },
                          [](const material_handle& self, float value) { self.instance->set_reactive(value); });
        type[sol::meta_function::equal_to] = [](const material_handle& a, const material_handle& b)
        { return a.instance == b.instance; };
        type[sol::meta_function::to_string] = [](const material_handle& self)
        { return "material '" + self.instance->get_template().name() + "'"; };
    }
} // namespace

void runtime::scripting::bind_materials(script_host::state& host)
{
    script_host::state* owner = &host;
    sol::state& lua = host.lua;

    sol::table types = lua.registry()["alphaengine.script_types"];
    bind_handle(types, host);

    sol::table table = lua.create_named_table("materials");
    table["create"] = [owner](const std::string& template_name)
    {
        rendering_engine::material_library& library = renderer_of(owner->services).materials();
        // The eye's templates register the first time something asks for them.
        if (template_name == rendering_engine::eye_material_names::template_name)
        {
            (void)rendering_engine::eye_material_template(library);
        }
        else if (template_name == rendering_engine::eye_material_names::occlusion_template_name)
        {
            (void)rendering_engine::eye_occlusion_material_template(library);
        }
        std::unique_ptr<rendering_engine::material> instance = library.create_material(template_name);
        if (instance == nullptr)
        {
            std::string names;
            for (const std::string& name : library.template_names())
            {
                names += (names.empty() ? "'" : ", '") + name + "'";
            }
            raise("there is no material template '" + template_name + "'; the templates are " + names);
        }
        return material_handle{std::shared_ptr<rendering_engine::material>{std::move(instance)}};
    };
    table["from_graph"] = [owner](const std::string& graph)
    {
        rendering_engine::material_library& library = renderer_of(owner->services).materials();
        std::string error;
        const std::shared_ptr<rendering_engine::material_template> graph_template = runtime::register_material_graph(
            library, graph, owner->services != nullptr ? owner->services->asset_database : nullptr, error);
        if (graph_template == nullptr)
        {
            raise(error);
        }
        return material_handle{
            std::shared_ptr<rendering_engine::material>{library.create_material(graph_template->name())}};
    };
    table["templates"] = [owner] { return sol::as_table(renderer_of(owner->services).materials().template_names()); };

    sol::usertype<node_ref> node_type = types["node"];
    node_type["material"] =
        runtime::scripting::function_member(node_type.lua_state(),
                                            [](const node_ref& self) -> sol::optional<material_handle>
                                            {
                                                const auto* mesh =
                                                    self.resolve().get_component<runtime::mesh_component>();
                                                if (mesh == nullptr || mesh->owned_material() == nullptr)
                                                {
                                                    return sol::nullopt;
                                                }
                                                return material_handle{mesh->owned_material()};
                                            });
}

void runtime::scripting::give_mesh_material(void* mesh, const material_handle& material)
{
    auto& component = *static_cast<runtime::mesh_component*>(mesh);
    component = runtime::mesh_component{material.instance, component.mesh()};
}
