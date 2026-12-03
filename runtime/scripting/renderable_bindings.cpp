// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file renderable_bindings.cpp
 * @brief @c node:add_lines, @c node:add_points and @c node:add_instances:
 *        a line strip or line segments and a point cloud, built from vertex
 *        lists a script hands over, and many copies of one mesh in one
 *        instanced draw (runtime/scripting/lua_behavior.hpp lists the API).
 *
 * Each becomes the node's @c renderable_component, drawn with the material
 * the script made (@c materials.create("line"), @c ("points") or
 * @c ("instanced")), which the component keeps alive as long as it draws.
 */

#define LOG_CATEGORY "script"

#include <runtime/scripting/lua_state.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <assets/color.hpp>
#include <core/math/math.hpp>
#include <platform/window.hpp>
#include <rendering_engine/materials/instanced_material.hpp>
#include <rendering_engine/materials/line_material.hpp>
#include <rendering_engine/materials/point_cloud_material.hpp>
#include <rendering_engine/materials/standard_material.hpp>
#include <rendering_engine/renderables/instanced_mesh.hpp>
#include <rendering_engine/renderables/line_mesh.hpp>
#include <rendering_engine/renderables/point_cloud.hpp>
#include <rendering_engine/resources/mesh_asset.hpp>
#include <runtime/components/renderable_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>

namespace
{
    namespace math = core::math;
    using runtime::scripting::asset_handle;
    using runtime::scripting::material_handle;
    using runtime::scripting::node_ref;
    using runtime::scripting::raise;

    // The device of @p target's scene, when it belongs to a running engine; an error naming @p what otherwise.
    rendering_engine::gpu::device& device_of(const runtime::node& target, const std::string& what)
    {
        const runtime::engine_services* services = runtime::services_of(target);
        if (services == nullptr || services->renderer == nullptr || services->gpu == nullptr ||
            services->window == nullptr || services->window->sdl_window() == nullptr)
        {
            raise(what + " needs a node of a running engine's scene");
        }
        return *services->gpu;
    }

    // The vec3 list under @p key of @p props; empty when there is none and it is not @p required.
    std::vector<math::vec3> vectors(const sol::table& props, const char* key, const std::string& what, bool required)
    {
        std::vector<math::vec3> out;
        const sol::object list = props[key];
        if (list.get_type() == sol::type::lua_nil && !required)
        {
            return out;
        }
        if (list.get_type() != sol::type::table)
        {
            raise(what + ": '" + key + "' is a list of vec3");
        }
        const sol::table entries = list.as<sol::table>();
        const std::size_t count = entries.size();
        out.reserve(count);
        for (std::size_t i = 1; i <= count; ++i)
        {
            const sol::object entry = entries[i];
            if (!entry.is<math::vec3>())
            {
                raise(what + ": '" + key + "' entry " + std::to_string(i) + " is not a vec3");
            }
            out.push_back(entry.as<math::vec3>());
        }
        return out;
    }

    // The material under "material" of @p props, as an @c M; an error when it is missing or of another type.
    template<typename M>
    std::shared_ptr<rendering_engine::material>
    material_of(const sol::table& props, const std::string& what, const char* template_name)
    {
        const sol::object value = props["material"];
        if (!value.is<material_handle>())
        {
            raise(what + ": 'material' is a material (materials.create(\"" + template_name + "\"))");
        }
        std::shared_ptr<rendering_engine::material> material = value.as<material_handle>().instance;
        if (dynamic_cast<M*>(material.get()) == nullptr)
        {
            raise(what + ": 'material' is a '" + material->get_template().name() + "' material, not a '" +
                  template_name + "' one");
        }
        return material;
    }

    // The instances a node draws (node:add_instances), as a script holds them: its node, checked on every use.
    struct instances_ref
    {
        node_ref owner;

        rendering_engine::instanced_mesh& resolve() const
        {
            runtime::node& target = owner.resolve();
            const auto* drawn = target.get_component<runtime::renderable_component>();
            rendering_engine::instanced_mesh* instances =
                drawn != nullptr ? drawn->get_as<rendering_engine::instanced_mesh>() : nullptr;
            if (instances == nullptr)
            {
                raise("node '" + std::string{target.name().c_str()} + "' draws no instances any more");
            }
            return *instances;
        }

        // The 0-based index of the 1-based instance @p index; an error outside [1, count].
        std::uint32_t slot(std::int64_t index) const
        {
            const std::uint32_t count = resolve().instance_count();
            if (index < 1 || index > static_cast<std::int64_t>(count))
            {
                raise("instance " + std::to_string(index) + " is outside 1 to " + std::to_string(count));
            }
            return static_cast<std::uint32_t>(index - 1);
        }
    };

    std::uint8_t to_byte(float value)
    {
        return static_cast<std::uint8_t>(std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f));
    }

    assets::color to_color(const math::vec4& rgba)
    {
        return assets::color{to_byte(rgba.x), to_byte(rgba.y), to_byte(rgba.z), to_byte(rgba.w)};
    }

    // The colour at the top of @p lua's stack, from a vec3 (opaque) or a vec4; none for anything else.
    std::optional<assets::color> color_at_top(lua_State* lua)
    {
        if (sol::stack::check<math::vec4>(lua, -1, &sol::no_panic))
        {
            return to_color(sol::stack::get<math::vec4>(lua, -1));
        }
        if (sol::stack::check<math::vec3>(lua, -1, &sol::no_panic))
        {
            return to_color(math::vec4{sol::stack::get<math::vec3>(lua, -1), 1.0f});
        }
        return std::nullopt;
    }

    // Puts the Lua stack back to the height it had when built, whether a batch read finished or raised.
    struct stack_restore
    {
        lua_State* lua;
        int top;

        explicit stack_restore(lua_State* state) : lua{state}, top{lua_gettop(state)} {}
        ~stack_restore()
        {
            lua_settop(lua, top);
        }
        stack_restore(const stack_restore&) = delete;
        stack_restore& operator=(const stack_restore&) = delete;
    };

    /**
     * @brief The list a batched write (@c set_transforms, @c set_colors) was handed, pushed on the Lua stack
     *        and read there with raw accesses, so the whole list costs one call into the host.
     *
     * A list is either flat, @c width numbers per instance, or holds one value per instance (a @c mat4, a
     * colour); its first entry tells which.
     */
    struct batch_list
    {
        lua_State* lua{nullptr};
        int index{0};
        bool flat{false};
        std::size_t count{0};

        // Pushes entry @p key (1-based) and returns its Lua type.
        int push(std::size_t key) const
        {
            return lua_rawgeti(lua, index, static_cast<lua_Integer>(key));
        }

        // The @p width numbers of instance @p instance (0-based) of a flat list into @p out; an error naming
        // @p what when an entry is not a number.
        void numbers(std::size_t instance, int width, float* out, const std::string& what) const
        {
            const std::size_t first = instance * static_cast<std::size_t>(width) + 1;
            for (int element = 0; element < width; ++element)
            {
                const std::size_t key = first + static_cast<std::size_t>(element);
                if (push(key) != LUA_TNUMBER)
                {
                    raise(what + ": entry " + std::to_string(key) + " is not a number");
                }
                out[element] = static_cast<float>(lua_tonumber(lua, -1));
                lua_pop(lua, 1);
            }
        }
    };

    // Pushes @p list, a table of @p width numbers per instance or of one value per instance, and counts its
    // instances; an error naming @p what when it is no table, or a flat one of a length @p width does not divide.
    batch_list open_batch(lua_State* lua, const sol::object& list, std::size_t width, const std::string& what)
    {
        if (list.get_type() != sol::type::table)
        {
            raise(what + ": the list is a table");
        }
        list.push(lua);
        batch_list batch{lua, lua_gettop(lua)};
        const std::size_t length = lua_rawlen(lua, batch.index);
        if (length == 0)
        {
            return batch;
        }
        batch.flat = batch.push(1) == LUA_TNUMBER;
        lua_pop(lua, 1);
        if (batch.flat && length % width != 0)
        {
            raise(what + ": " + std::to_string(length) + " numbers are not " + std::to_string(width) + " per instance");
        }
        batch.count = batch.flat ? length / width : length;
        return batch;
    }

    // The 0-based slot of instance @p first (1-based; 1 when nil) where a batch of @p count of @p instances
    // starts; an error naming @p what when @p first is no whole number, or the batch runs outside
    // [1, @p instances].
    std::uint32_t
    batch_slot(std::uint32_t instances, const sol::object& first, std::size_t count, const std::string& what)
    {
        double start = 1.0;
        const sol::type type = first.get_type();
        if (type != sol::type::lua_nil && type != sol::type::none)
        {
            if (type != sol::type::number || std::floor(first.as<double>()) != first.as<double>())
            {
                raise(what + ": 'first' is an instance number");
            }
            start = first.as<double>();
        }
        if (start < 1.0 || start > static_cast<double>(instances))
        {
            raise(what + ": instance " + std::to_string(static_cast<std::int64_t>(start)) + " is outside 1 to " +
                  std::to_string(instances));
        }
        const auto slot = static_cast<std::uint32_t>(start) - 1;
        if (count > instances - slot)
        {
            raise(what + ": " + std::to_string(count) + " instances from " + std::to_string(slot + 1) +
                  " run past instance " + std::to_string(instances));
        }
        return slot;
    }

    // instances:set_transforms(list [, first]): 16 numbers per instance, column by column, or a mat4 each.
    void set_transforms(lua_State* lua,
                        rendering_engine::instanced_mesh& target,
                        const sol::object& list,
                        const sol::object& first)
    {
        const std::string what = "instances:set_transforms";
        const stack_restore restore{lua};
        const batch_list batch = open_batch(lua, list, 16, what);
        const std::uint32_t slot = batch_slot(target.instance_count(), first, batch.count, what);
        // The list is read in full before anything is written, into a buffer kept from one call to the next
        // so a list written every frame costs no allocation.
        thread_local std::vector<math::mat4> transforms;
        transforms.resize(batch.count);
        for (std::size_t i = 0; i < batch.count; ++i)
        {
            math::mat4& transform = transforms[i];
            if (batch.flat)
            {
                batch.numbers(i, 16, transform.m, what);
                continue;
            }
            batch.push(i + 1);
            if (!sol::stack::check<math::mat4>(lua, -1, &sol::no_panic))
            {
                raise(what + ": entry " + std::to_string(i + 1) + " is not a mat4");
            }
            transform = sol::stack::get<math::mat4>(lua, -1);
            lua_pop(lua, 1);
        }
        target.set_instance_transforms(slot, std::span<const math::mat4>{transforms.data(), batch.count});
    }

    // instances:set_colors(list [, first]): 4 numbers per instance (red, green, blue, alpha), or a vec3 or a
    // vec4 each.
    void set_colors(lua_State* lua,
                    rendering_engine::instanced_mesh& target,
                    const sol::object& list,
                    const sol::object& first)
    {
        const std::string what = "instances:set_colors";
        const stack_restore restore{lua};
        const batch_list batch = open_batch(lua, list, 4, what);
        const std::uint32_t slot = batch_slot(target.instance_count(), first, batch.count, what);
        std::vector<assets::color> colors(batch.count);
        for (std::size_t i = 0; i < batch.count; ++i)
        {
            if (batch.flat)
            {
                float rgba[4]{};
                batch.numbers(i, 4, rgba, what);
                colors[i] = to_color(math::vec4{rgba[0], rgba[1], rgba[2], rgba[3]});
                continue;
            }
            batch.push(i + 1);
            const std::optional<assets::color> color = color_at_top(lua);
            if (!color)
            {
                raise(what + ": entry " + std::to_string(i + 1) + " is not a vec3 or a vec4");
            }
            colors[i] = *color;
            lua_pop(lua, 1);
        }
        target.set_instance_colors(slot, colors);
    }

    void require_no_renderable(const runtime::node& target, const std::string& what)
    {
        if (target.has_component<runtime::renderable_component>())
        {
            raise(what + ": node '" + std::string{target.name().c_str()} + "' already draws a renderable");
        }
    }
} // namespace

void runtime::scripting::bind_renderables(script_host::state& host)
{
    sol::table types = host.lua.registry()["alphaengine.script_types"];
    sol::usertype<node_ref> node_type = types["node"];

    sol::usertype<instances_ref> instances_type = types.new_usertype<instances_ref>("instances", sol::no_constructor);
    instances_type["count"] =
        sol::readonly_property([](const instances_ref& self) { return self.resolve().instance_count(); });
    instances_type["set_transform"] = runtime::scripting::function_member(
        instances_type.lua_state(),
        [](const instances_ref& self, std::int64_t index, const math::mat4& transform)
        { self.resolve().set_instance_transform(self.slot(index), transform); });
    instances_type["set_color"] =
        runtime::scripting::function_member(instances_type.lua_state(),
                                            [](const instances_ref& self, std::int64_t index, const sol::object& color)
                                            {
                                                math::vec4 rgba{1.0f, 1.0f, 1.0f, 1.0f};
                                                if (color.is<math::vec4>())
                                                {
                                                    rgba = color.as<math::vec4>();
                                                }
                                                else if (color.is<math::vec3>())
                                                {
                                                    rgba = math::vec4{color.as<math::vec3>(), 1.0f};
                                                }
                                                else
                                                {
                                                    raise("an instance's colour is a vec3 or a vec4");
                                                }
                                                self.resolve().set_instance_color(self.slot(index), to_color(rgba));
                                            });
    instances_type["set_transforms"] = runtime::scripting::function_member(
        instances_type.lua_state(),
        [](const instances_ref& self, const sol::object& list, const sol::object& first, sol::this_state lua)
        { set_transforms(lua, self.resolve(), list, first); });
    instances_type["set_colors"] = runtime::scripting::function_member(
        instances_type.lua_state(),
        [](const instances_ref& self, const sol::object& list, const sol::object& first, sol::this_state lua)
        { set_colors(lua, self.resolve(), list, first); });
    node_type["instances"] = runtime::scripting::function_member(
        node_type.lua_state(),
        [](const node_ref& self) -> sol::optional<instances_ref>
        {
            const auto* drawn = self.resolve().get_component<runtime::renderable_component>();
            if (drawn == nullptr || drawn->get_as<rendering_engine::instanced_mesh>() == nullptr)
            {
                return sol::nullopt;
            }
            return instances_ref{self};
        });

    // The instances carry world transforms, so the node's pose does not move them.
    node_type["add_instances"] = runtime::scripting::function_member(
        node_type.lua_state(),
        [](const node_ref& self, const sol::table& props)
        {
            const std::string what = "node:add_instances";
            runtime::node& target = self.resolve();
            require_no_renderable(target, what);
            const sol::object mesh = props["mesh"];
            if (!mesh.is<asset_handle>() || mesh.as<const asset_handle&>().kind != "mesh")
            {
                raise(what + ": 'mesh' is a mesh asset (assets.mesh)");
            }
            const sol::optional<std::int64_t> count = props["count"];
            if (!count || *count < 1 || *count > 1'000'000)
            {
                raise(what + ": 'count' is a number of instances from 1 to 1000000");
            }
            // The unlit "instanced" template, or a standard material set to draw instances, lit and shadowed.
            const sol::object given = props["material"];
            const auto* standard = given.is<material_handle>()
                                       ? dynamic_cast<const rendering_engine::standard_material*>(
                                             given.as<const material_handle&>().instance.get())
                                       : nullptr;
            std::shared_ptr<rendering_engine::material> material =
                standard != nullptr && standard->instanced()
                    ? given.as<const material_handle&>().instance
                    : material_of<rendering_engine::instanced_material>(props, what, "instanced");
            std::shared_ptr<rendering_engine::mesh_asset> geometry =
                std::static_pointer_cast<rendering_engine::mesh_asset>(
                    std::const_pointer_cast<void>(mesh.as<const asset_handle&>().resource));
            if (geometry == nullptr)
            {
                raise(what + ": mesh '" + mesh.as<const asset_handle&>().reference + "' is not loaded");
            }
            auto instances = std::make_unique<rendering_engine::instanced_mesh>(
                device_of(target, what), material.get(), static_cast<std::uint32_t>(*count));
            instances->set_geometry(std::move(geometry));
            target.add_component(runtime::renderable_component{std::move(instances), std::move(material)});
            return instances_ref{self};
        });

    node_type["add_lines"] = runtime::scripting::function_member(
        node_type.lua_state(),
        [](const node_ref& self, const sol::table& props)
        {
            const std::string what = "node:add_lines";
            runtime::node& target = self.resolve();
            require_no_renderable(target, what);
            const std::vector<math::vec3> positions = vectors(props, "positions", what, true);
            const std::vector<math::vec3> colors = vectors(props, "colors", what, false);
            if (positions.size() < 2)
            {
                raise(what + ": a line needs two positions or more");
            }
            if (!colors.empty() && colors.size() != positions.size())
            {
                raise(what + ": 'colors' has " + std::to_string(colors.size()) + " entries for " +
                      std::to_string(positions.size()) + " positions");
            }
            const std::string mode = props.get_or<std::string>("mode", "strip");
            if (mode != "strip" && mode != "segments")
            {
                raise(what + ": mode '" + mode + "' is neither \"strip\" nor \"segments\"");
            }
            std::shared_ptr<rendering_engine::material> material =
                material_of<rendering_engine::line_material>(props, what, "line");
            auto lines = std::make_unique<rendering_engine::line_mesh>(device_of(target, what), material.get());
            lines->set_mode(mode == "strip" ? rendering_engine::line_mode::strip
                                            : rendering_engine::line_mode::segments);
            if (colors.empty())
            {
                lines->set_positions(positions);
            }
            else
            {
                lines->set_positions(positions, colors);
            }
            target.add_component(runtime::renderable_component{std::move(lines), std::move(material)});
        });

    node_type["add_points"] = runtime::scripting::function_member(
        node_type.lua_state(),
        [](const node_ref& self, const sol::table& props)
        {
            const std::string what = "node:add_points";
            runtime::node& target = self.resolve();
            require_no_renderable(target, what);
            const std::vector<math::vec3> positions = vectors(props, "positions", what, true);
            const std::vector<math::vec3> colors = vectors(props, "colors", what, false);
            if (positions.empty())
            {
                raise(what + ": a point cloud needs a position or more");
            }
            if (!colors.empty() && colors.size() != positions.size())
            {
                raise(what + ": 'colors' has " + std::to_string(colors.size()) + " entries for " +
                      std::to_string(positions.size()) + " positions");
            }
            std::shared_ptr<rendering_engine::material> material =
                material_of<rendering_engine::point_cloud_material>(props, what, "points");
            auto points = std::make_unique<rendering_engine::point_cloud>(device_of(target, what), material.get());
            if (colors.empty())
            {
                points->set_positions(positions);
            }
            else
            {
                points->set_positions(positions, colors);
            }
            target.add_component(runtime::renderable_component{std::move(points), std::move(material)});
        });
}
