// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file renderable_bindings.cpp
 * @brief @c node:add_lines and @c node:add_points: a line strip or line
 *        segments, and a point cloud, built from vertex lists a script
 *        hands over (runtime/scripting/lua_behavior.hpp lists the API).
 *
 * Each becomes the node's @c renderable_component, drawn at the node's
 * pose with the material the script made (@c materials.create("line") or
 * @c ("points")), which the component keeps alive as long as it draws.
 */

#define LOG_CATEGORY "script"

#include <runtime/scripting/lua_state.hpp>

#include <cstddef>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <core/math/math.hpp>
#include <platform/window.hpp>
#include <rendering_engine/materials/line_material.hpp>
#include <rendering_engine/materials/point_cloud_material.hpp>
#include <rendering_engine/renderables/line_mesh.hpp>
#include <rendering_engine/renderables/point_cloud.hpp>
#include <runtime/components/renderable_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>

namespace
{
    namespace math = core::math;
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

    node_type["add_lines"] = [](const node_ref& self, const sol::table& props)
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
        lines->set_mode(mode == "strip" ? rendering_engine::line_mode::strip : rendering_engine::line_mode::segments);
        if (colors.empty())
        {
            lines->set_positions(positions);
        }
        else
        {
            lines->set_positions(positions, colors);
        }
        target.add_component(runtime::renderable_component{std::move(lines), std::move(material)});
    };

    node_type["add_points"] = [](const node_ref& self, const sol::table& props)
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
    };
}
