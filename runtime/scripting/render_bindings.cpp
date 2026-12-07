// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file render_bindings.cpp
 * @brief The @c render table: the renderer's scene-wide settings a script
 *        sets — the distance fog and the image-based-lighting environment
 *        with its sky background —, the render textures cameras render
 *        into and what the graphics device renders on
 *        (runtime/scripting/lua_behavior.hpp lists the API).
 *
 * The renderer holds the environment it draws with by pointer, so the host
 * keeps the one a script set alive until another replaces it, and clears it
 * from the renderer when the host goes down.
 */

#define LOG_CATEGORY "script"

#include <runtime/scripting/lua_state.hpp>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>

#include <core/math/math.hpp>
#include <platform/window.hpp>
#include <rendering_engine/fog.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/lighting/environment_probe.hpp>
#include <rendering_engine/lighting/procedural_sky.hpp>
#include <rendering_engine/render_texture.hpp>
#include <rendering_engine/renderer.hpp>
#include <runtime/engine_services.hpp>

namespace
{
    namespace math = core::math;
    using runtime::scripting::raise;
    using runtime::scripting::render_texture_handle;

    // The handle render.create_sky returns: shares ownership of the environment it built.
    struct environment_handle
    {
        std::shared_ptr<rendering_engine::environment_probe> probe;
    };

    // Whether the engine renders: its renderer and GPU device are up, on a window.
    bool renderer_running(const runtime::engine_services* services)
    {
        return services != nullptr && services->renderer != nullptr && services->gpu != nullptr &&
               services->window != nullptr && services->window->sdl_window() != nullptr;
    }

    // The renderer, when the engine renders; an error naming @p what otherwise.
    rendering_engine::renderer& renderer_of(const runtime::engine_services* services, const char* what)
    {
        if (!renderer_running(services))
        {
            raise(std::string{what} + " needs a running renderer");
        }
        return *services->renderer;
    }

    // Reads the optional entry @p key of @p table into @p out, as a @p T; an error when it holds something else.
    template<typename T>
    void read_entry(const sol::table& table, const char* function, const char* key, T& out)
    {
        const sol::object value = table[key];
        if (value.get_type() == sol::type::lua_nil)
        {
            return;
        }
        if (!value.is<T>())
        {
            raise(std::string{function} + ": '" + key + "' is a " +
                  (std::is_same_v<T, float>         ? "number"
                   : std::is_same_v<T, std::string> ? "string"
                                                    : "vec3"));
        }
        out = value.as<T>();
    }

    const char* backend_name(rendering_engine::gpu::backend_type backend)
    {
        switch (backend)
        {
        case rendering_engine::gpu::backend_type::d3d12:
            return "d3d12";
        case rendering_engine::gpu::backend_type::metal:
            return "metal";
        case rendering_engine::gpu::backend_type::vulkan:
            break;
        }
        return "vulkan";
    }

    rendering_engine::fog_settings fog_from(const sol::table& table)
    {
        rendering_engine::fog_settings fog{};
        std::string mode = "linear";
        read_entry(table, "render.set_fog", "mode", mode);
        if (mode == "none")
        {
            fog.mode = rendering_engine::fog_mode::none;
        }
        else if (mode == "linear")
        {
            fog.mode = rendering_engine::fog_mode::linear;
        }
        else if (mode == "exponential")
        {
            fog.mode = rendering_engine::fog_mode::exponential;
        }
        else
        {
            raise("render.set_fog: mode '" + mode + "' is none of \"none\", \"linear\" and \"exponential\"");
        }
        read_entry(table, "render.set_fog", "color", fog.color);
        read_entry(table, "render.set_fog", "near", fog.near_distance);
        read_entry(table, "render.set_fog", "far", fog.far_distance);
        read_entry(table, "render.set_fog", "density", fog.density);
        read_entry(table, "render.set_fog", "height_density", fog.height_density);
        read_entry(table, "render.set_fog", "height_falloff", fog.height_falloff);
        read_entry(table, "render.set_fog", "reference_height", fog.reference_height);
        return fog;
    }

    rendering_engine::procedural_sky sky_from(const sol::table& table)
    {
        rendering_engine::procedural_sky sky{};
        const char* function = "render.create_sky";
        read_entry(table, function, "horizon", sky.horizon);
        read_entry(table, function, "zenith", sky.zenith);
        read_entry(table, function, "ground", sky.ground);
        read_entry(table, function, "zenith_exponent", sky.zenith_exponent);
        read_entry(table, function, "ground_exponent", sky.ground_exponent);
        read_entry(table, function, "sun_direction", sky.sun_direction);
        read_entry(table, function, "sun_color", sky.sun_color);
        read_entry(table, function, "sun_sharpness", sky.sun_sharpness);
        read_entry(table, function, "sun_intensity", sky.sun_intensity);
        read_entry(table, function, "glow_sharpness", sky.glow_sharpness);
        read_entry(table, function, "glow_intensity", sky.glow_intensity);
        if (math::length(sky.sun_direction) <= 0.0f)
        {
            raise("render.create_sky: 'sun_direction' has no direction");
        }
        return sky;
    }
} // namespace

void runtime::scripting::bind_render(script_host::state& host)
{
    sol::state& lua = host.lua;
    script_host::state* owner = &host;

    sol::table types = lua.registry()["alphaengine.script_types"];
    sol::usertype<environment_handle> type = types.new_usertype<environment_handle>("environment", sol::no_constructor);
    type[sol::meta_function::to_string] = [](const environment_handle&) { return std::string{"environment"}; };

    sol::usertype<render_texture_handle> texture_type =
        types.new_usertype<render_texture_handle>("render_texture", sol::no_constructor);
    texture_type["width"] =
        sol::readonly_property([](const render_texture_handle& self) { return self.texture->width(); });
    texture_type["height"] =
        sol::readonly_property([](const render_texture_handle& self) { return self.texture->height(); });
    texture_type[sol::meta_function::to_string] = [](const render_texture_handle& self) {
        return "render texture " + std::to_string(self.texture->width()) + "x" + std::to_string(self.texture->height());
    };

    sol::table render = lua.create_named_table("render");
    // A texture a camera renders into (camera.target) and a material samples (material:set_texture); each holder
    // keeps it alive.
    render["create_texture"] = [owner](int width, int height)
    {
        if (width < 1 || height < 1 || width > 8192 || height > 8192)
        {
            raise("render.create_texture: a render texture is from 1 to 8192 pixels on each side");
        }
        renderer_of(owner->services, "render.create_texture");
        return render_texture_handle{std::make_shared<rendering_engine::render_texture>(
            *owner->services->gpu, static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height))};
    };
    render["set_fog"] = [owner](const sol::object& settings)
    {
        rendering_engine::fog_settings fog{};
        if (settings.get_type() == sol::type::table)
        {
            fog = fog_from(settings.as<sol::table>());
        }
        else if (settings.get_type() != sol::type::lua_nil)
        {
            raise("render.set_fog takes a table of fog settings, or nil for none");
        }
        renderer_of(owner->services, "render.set_fog").set_fog(fog);
    };
    render["create_sky"] = [owner](sol::optional<sol::table> settings)
    {
        const rendering_engine::procedural_sky sky =
            settings ? sky_from(*settings) : rendering_engine::procedural_sky{};
        std::uint32_t face_size = 256;
        if (settings)
        {
            float requested = static_cast<float>(face_size);
            read_entry(*settings, "render.create_sky", "face_size", requested);
            if (requested < 1.0f || requested > 4096.0f)
            {
                raise("render.create_sky: 'face_size' is from 1 to 4096 texels");
            }
            face_size = static_cast<std::uint32_t>(requested);
        }
        renderer_of(owner->services, "render.create_sky");
        return environment_handle{std::make_shared<rendering_engine::environment_probe>(
            *owner->services->gpu, face_size, rendering_engine::generate_sky_faces(sky, face_size))};
    };
    render["set_environment"] = [owner](const sol::object& environment)
    {
        std::shared_ptr<rendering_engine::environment_probe> probe;
        if (environment.is<environment_handle>())
        {
            probe = environment.as<environment_handle>().probe;
        }
        else if (environment.get_type() != sol::type::lua_nil)
        {
            raise("render.set_environment takes an environment (render.create_sky), or nil for none");
        }
        renderer_of(owner->services, "render.set_environment").set_environment(probe.get());
        owner->environment = std::move(probe);
    };
    // What the graphics device renders on, or nil when the engine does not render (a headless host).
    render["device"] = [owner](sol::this_state state) -> sol::object
    {
        if (!renderer_running(owner->services))
        {
            return sol::make_object(state, sol::lua_nil);
        }
        const rendering_engine::gpu::device_info& info = owner->services->gpu->info();
        sol::state_view lua{state};
        sol::table device = lua.create_table(0, 3);
        device["backend"] = backend_name(info.backend);
        device["software"] = info.software;
        device["validation"] = info.validation;
        return device;
    };
}
