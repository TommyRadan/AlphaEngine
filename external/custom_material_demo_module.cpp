// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <alpha/assets.hpp>
#include <alpha/components.hpp>
#include <alpha/log.hpp>
#include <alpha/math.hpp>
#include <alpha/module.hpp>
#include <alpha/rendering.hpp>
#include <alpha/scene.hpp>

#include <cmath>
#include <memory>
#include <optional>
#include <string>
#include <utility>

// A material type the game defines without touching the engine: the
// "rim_scroll" template, a base colour times a scrolling pattern plus a
// rim light, registered from this module with shaders that are assets of
// the game's content (content/shaders/demo/rim_scroll.{vert,frag}.glsl),
// found through their GUIDs in the asset database. Five objects each draw
// with an instance of their own: different colours and rim settings, the
// pattern on some of them, scrolling on some of those, and one whose rim
// colour a behaviour animates by writing the parameter every frame.

namespace
{
    // The shader assets, by the GUIDs in their meta files: a rename or a
    // move of either keeps them found.
    constexpr const char* vertex_shader_guid = "4afc99d4cb30c8ae93684a928af3381b";
    constexpr const char* fragment_shader_guid = "89903df6455cc1637d12f1e910360a18";

    // Where they are when the database cannot say (no database installed).
    constexpr const char* vertex_shader_path = "demo/rim_scroll.vert.glsl";
    constexpr const char* fragment_shader_path = "demo/rim_scroll.frag.glsl";

    // The shader-library path of the shader asset with @p guid_text: its
    // content path without the leading "shaders/", or @p fallback.
    std::string shader_path(const runtime::engine_services& services, const char* guid_text, const char* fallback)
    {
        const std::optional<core::guid> id = core::guid::parse(guid_text);
        if (services.asset_database != nullptr && id.has_value())
        {
            if (const std::optional<std::string> path = services.asset_database->path_of(*id))
            {
                const std::string_view prefix = rendering_engine::gpu::shader_library::asset_directory;
                if (path->compare(0, prefix.size(), prefix) == 0)
                {
                    return path->substr(prefix.size());
                }
            }
        }
        return fallback;
    }

    rendering_engine::material_template_descriptor rim_scroll_descriptor(const runtime::engine_services& services)
    {
        using rendering_engine::material_parameter_type;
        rendering_engine::material_template_descriptor descriptor{};
        descriptor.name = "rim_scroll";
        descriptor.vertex_shader.path = shader_path(services, vertex_shader_guid, vertex_shader_path);
        descriptor.fragment_shader.path = shader_path(services, fragment_shader_guid, fragment_shader_path);
        descriptor.required_vertex_format = assets::vertex_format::position_uv_normal;
        descriptor.parameters = {
            {"base_color", material_parameter_type::float4, {0.8f, 0.8f, 0.8f, 1.0f}},
            {"rim_color", material_parameter_type::float4, {0.3f, 0.6f, 1.0f, 1.0f}},
            {"rim_power", material_parameter_type::float1, {3.0f, 0.0f, 0.0f, 0.0f}},
            {"scroll_speed", material_parameter_type::float2, {0.25f, 0.0f, 0.0f, 0.0f}},
        };
        descriptor.keywords = {"USE_PATTERN", "SCROLL"};
        descriptor.textures = {{"pattern", rendering_engine::gpu::texture_dimension::d2, "USE_PATTERN"}};
        // The variants the objects below use, compiled as the template
        // registers rather than on their first draw.
        descriptor.prewarm = {{"USE_PATTERN"}, {"USE_PATTERN", "SCROLL"}};
        return descriptor;
    }

    // Keeps the objects' materials alive as long as the demo, and pulses
    // the rim colour of one of them by writing its parameter every frame.
    struct rim_scroll_owner final : runtime::behavior
    {
        rendering_engine::material* add(std::unique_ptr<rendering_engine::material> material)
        {
            m_materials.push_back(std::move(material));
            return m_materials.back().get();
        }

        void pulse(rendering_engine::material* material)
        {
            m_pulsing = material;
        }

        void on_update(double delta_time) override
        {
            m_time += static_cast<float>(delta_time);
            if (m_pulsing != nullptr)
            {
                const float wave = 0.5f + 0.5f * std::sin(m_time * 2.0f);
                (void)m_pulsing->set_vector("rim_color", core::math::vec4{1.0f, 0.3f + 0.5f * wave, 0.1f, 1.0f});
            }
        }

    private:
        std::vector<std::unique_ptr<rendering_engine::material>> m_materials;
        rendering_engine::material* m_pulsing{nullptr};
        float m_time{0.0f};
    };
} // namespace

GAME_MODULE(custom_material_demo)
{
    rendering_engine::material_library& materials = services.renderer->materials();
    if (materials.register_template(rim_scroll_descriptor(services)) == nullptr)
    {
        // Logged by the library, with the reason.
        return;
    }

    runtime::node& demo = scene.create_node("custom_material_demo");
    auto* owner = runtime::add_behavior<rim_scroll_owner>(demo);
    if (owner == nullptr)
    {
        return;
    }
    std::shared_ptr<rendering_engine::texture_asset> pattern = services.assets->load_texture("textures/crate.png");

    // One object per instance: position, base colour, rim colour and power,
    // and whether it shows the pattern and scrolls it.
    struct object
    {
        core::math::vec3 position;
        assets::color base;
        assets::color rim;
        float rim_power;
        bool pattern;
        bool scroll;
    };
    const object objects[] = {
        {{6.0f, -4.5f, 0.0f}, {200, 200, 210, 255}, {80, 160, 255, 255}, 2.0f, false, false},
        {{6.0f, -2.25f, 0.0f}, {255, 255, 255, 255}, {255, 255, 255, 255}, 4.0f, true, false},
        {{6.0f, 0.0f, 0.0f}, {255, 230, 200, 255}, {255, 120, 40, 255}, 1.5f, true, true},
        {{6.0f, 2.25f, 0.0f}, {120, 220, 140, 255}, {40, 255, 120, 255}, 3.0f, false, false},
        {{6.0f, 4.5f, 0.0f}, {90, 90, 110, 255}, {255, 200, 60, 255}, 2.5f, true, true},
    };
    auto sphere = services.assets->get_or_create_mesh(assets::mesh_generators::sphere{});
    rendering_engine::material* pulsing = nullptr;
    for (const object& spec : objects)
    {
        rendering_engine::material* material = owner->add(materials.create_material("rim_scroll"));
        (void)material->set_color("base_color", spec.base);
        (void)material->set_color("rim_color", spec.rim);
        (void)material->set_float("rim_power", spec.rim_power);
        if (spec.pattern && pattern != nullptr)
        {
            (void)material->set_texture("pattern", pattern);
        }
        (void)material->set_keyword("SCROLL", spec.scroll);
        runtime::node& ball = scene.create_node({}, &demo);
        ball.transform.set_position(spec.position);
        ball.add_component(runtime::mesh_component{material, sphere});
        pulsing = material;
    }
    owner->pulse(pulsing);
}
