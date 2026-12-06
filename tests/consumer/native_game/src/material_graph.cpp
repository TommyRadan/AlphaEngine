// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file material_graph.cpp
 * @brief The native consumer game's game module @c consumer_material_graph (see ../CMakeLists.txt): a row of spheres
 *        below the startup scene's camera, drawn with the material graph in the game's content that reproduces the
 *        standard material (content/shaders/consumer/standard.matgraph.json), under an environment of the module's
 *        own, so their image-based ambient, local reflections and screen-space reflections run through the graph.
 *        The spheres cover the graph's inputs: plain, metal, a base-colour and normal map, metalness, roughness and
 *        occlusion maps, and an emissive map. The startup scene's lightmapped crate is drawn with the graph too,
 *        so its baked light runs through the graph's template. With the settings flag
 *        @c consumer_material_graph.standard_reference (@c --consumer-standard-reference) the spheres and the crate
 *        are drawn with standard materials of the same values, so a capture of each run shows whether the graph
 *        renders as the standard material does. The game's
 *        variants.json lists the graph's variants and not those standard materials', so the reference runs in the
 *        tools builds (Debug, Development), which compile at run time a shader the build did not precompile.
 *        With @c consumer_material_graph.edit_graph (@c --consumer-graph-edit) the module checks that the spheres'
 *        materials take an edit of the graph's declarations made while the game runs, keeping their values
 *        (scripts/check_material_graph_edit.sh makes the edit).
 */

#include <alpha/alpha.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace
{
    /** @brief The module's settings section, @c consumer_material_graph. */
    struct material_graph_settings
    {
        /** @brief Draws the spheres with standard materials in place of the graph's. */
        bool standard_reference{false};
        /** @brief Checks that the materials take an edit of the graph made while the game runs (tools builds). */
        bool edit_graph{false};
    };

    material_graph_settings g_settings;

    /** @brief The graph, under the game's content's shaders/. */
    constexpr const char* graph_path = "consumer/standard.matgraph.json";

    /** @brief The startup scene's lightmapped crate (content/scenes/main.scene.json) and the texture it samples. */
    constexpr const char* crate_node = "lightmapped_crate";
    constexpr const char* crate_texture = "textures/crate.png";

    /** @brief The side of the module's textures and of its environment's cube faces, in texels. */
    constexpr uint32_t texture_size = 64;
    constexpr uint32_t environment_face_size = 32;

    /** @brief 2 pi, for the textures' waves. */
    constexpr float two_pi = 6.2831853f;

    /** @brief Owns the environment the spheres are lit by, and takes it off the renderer when its node goes. */
    struct environment_owner final : runtime::behavior
    {
        rendering_engine::renderer* renderer{nullptr};
        std::unique_ptr<rendering_engine::environment_probe> probe;

        void on_destroy() override
        {
            if (renderer != nullptr)
            {
                renderer->set_environment(nullptr);
            }
            probe.reset();
        }
    };

    /**
     * @brief Waits, with @c --consumer-graph-edit, for an edit of the graph
     *        that adds a parameter @c gain (scripts/check_material_graph_edit.sh
     *        makes it in a copy of the project while the game runs) to
     *        reach the spheres' materials through the shader library's hot
     *        reload, which registers the graph's template again in place; then
     *        checks that they kept the values, textures and keywords they had.
     */
    struct graph_edit_check final : runtime::behavior
    {
        std::vector<std::shared_ptr<rendering_engine::material>> materials;
        bool done{false};

        void on_update(double) override
        {
            if (done || materials.size() < 3 || !materials.front()->parameter("gain").has_value())
            {
                return;
            }
            done = true;
            // Sphere 0 wrote a roughness of 0.5, which the edit's new default of 0.9 leaves, and a base colour of
            // its own; sphere 2 bound an albedo map, whose keyword it keeps.
            const std::optional<core::math::vec4> roughness = materials[0]->parameter("roughness");
            const std::optional<core::math::vec4> base_color = materials[0]->parameter("base_color");
            const std::optional<core::math::vec4> gain = materials[0]->parameter("gain");
            const bool kept = roughness.has_value() && std::abs(roughness->x - 0.5f) < 1e-6f &&
                              base_color.has_value() && std::abs(base_color->x - 200.0f / 255.0f) < 1e-6f &&
                              gain.has_value() && gain->x == 1.0f && materials[2]->has_keyword("USE_ALBEDO_MAP") &&
                              !materials[0]->has_keyword("USE_ALBEDO_MAP");
            if (!kept)
            {
                LOG_ERR("Consumer material graph: the materials did not keep their values through the graph's edit");
                return;
            }
            LOG_INF("Consumer material graph: %zu materials took the graph's edit and kept their values",
                    materials.size());
        }
    };

    /** @brief A sky over a darker ground, about the engine's +Z up axis, in linear radiance. */
    std::array<std::vector<float>, 6> environment_faces()
    {
        std::array<std::vector<float>, 6> faces;
        for (int face = 0; face < 6; ++face)
        {
            std::vector<float>& texels = faces[static_cast<std::size_t>(face)];
            texels.reserve(std::size_t{environment_face_size} * environment_face_size * 4);
            for (uint32_t y = 0; y < environment_face_size; ++y)
            {
                for (uint32_t x = 0; x < environment_face_size; ++x)
                {
                    const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(environment_face_size);
                    const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(environment_face_size);
                    const core::math::vec3 direction = rendering_engine::cube_face_direction(face, u, v);
                    const float up = direction.z;
                    const float sky = up > 0.0f ? std::sqrt(up) : 0.0f;
                    const float ground = up < 0.0f ? std::sqrt(-up) : 0.0f;
                    // A warm patch toward +Y gives the reflections something to show.
                    const float patch = std::pow(std::max(direction.y, 0.0f), 8.0f) * 3.0f;
                    texels.push_back(0.55f - 0.40f * sky - 0.35f * ground + patch);
                    texels.push_back(0.62f - 0.30f * sky - 0.40f * ground + patch * 0.7f);
                    texels.push_back(0.75f + 0.10f * sky - 0.50f * ground + patch * 0.3f);
                    texels.push_back(1.0f);
                }
            }
        }
        return faces;
    }

    /** @brief A @ref texture_size square image whose every texel @p texel gives from its coordinates in [0, 1]. */
    template<typename Texel>
    assets::image make_image(Texel texel)
    {
        assets::image image{texture_size, texture_size, assets::color{0, 0, 0, 255}};
        for (uint32_t y = 0; y < texture_size; ++y)
        {
            for (uint32_t x = 0; x < texture_size; ++x)
            {
                const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(texture_size);
                const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(texture_size);
                image.set_pixel(x, y, texel(u, v));
            }
        }
        return image;
    }

    /** @brief A 0 to 1 value as an 8-bit channel. */
    uint8_t channel(float value)
    {
        return static_cast<uint8_t>(std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f));
    }

    /** @brief A grey of @p value. */
    assets::color grey(float value)
    {
        const uint8_t level = channel(value);
        return assets::color{level, level, level, 255};
    }

    /** @brief The textures the spheres sample, each in the colour space the standard material reads its map in. */
    struct sphere_textures
    {
        std::shared_ptr<rendering_engine::texture_asset> albedo;
        std::shared_ptr<rendering_engine::texture_asset> normal;
        std::shared_ptr<rendering_engine::texture_asset> metalness;
        std::shared_ptr<rendering_engine::texture_asset> roughness;
        std::shared_ptr<rendering_engine::texture_asset> occlusion;
        std::shared_ptr<rendering_engine::texture_asset> emissive;
    };

    sphere_textures make_textures(rendering_engine::asset_cache& assets)
    {
        sphere_textures textures;
        textures.albedo = assets.load_texture_from_image(
            "consumer_material_graph:albedo",
            make_image(
                [](float u, float v)
                {
                    const bool light = (static_cast<int>(u * 8.0f) + static_cast<int>(v * 8.0f)) % 2 == 0;
                    return light ? assets::color{235, 220, 190, 255} : assets::color{60, 110, 170, 255};
                }),
            assets::color_space::srgb);
        // Ridges across u: the slope of sin(u) tilts the normal along the tangent.
        textures.normal = assets.load_texture_from_image(
            "consumer_material_graph:normal",
            make_image(
                [](float u, float)
                {
                    const float slope = 0.6f * std::cos(u * two_pi * 6.0f);
                    const float length = std::sqrt(1.0f + slope * slope);
                    return assets::color{
                        channel(-slope / length * 0.5f + 0.5f), 128, channel(1.0f / length * 0.5f + 0.5f), 255};
                }),
            assets::color_space::linear);
        textures.metalness = assets.load_texture_from_image(
            "consumer_material_graph:metalness",
            make_image([](float u, float) { return grey(static_cast<int>(u * 6.0f) % 2 == 0 ? 1.0f : 0.0f); }),
            assets::color_space::linear);
        textures.roughness =
            assets.load_texture_from_image("consumer_material_graph:roughness",
                                           make_image([](float, float v) { return grey(0.15f + 0.85f * v); }),
                                           assets::color_space::linear);
        textures.occlusion = assets.load_texture_from_image(
            "consumer_material_graph:occlusion",
            make_image([](float u, float v)
                       { return grey(0.6f + 0.4f * std::sin(u * two_pi * 4.0f) * std::sin(v * two_pi * 4.0f)); }),
            assets::color_space::linear);
        textures.emissive = assets.load_texture_from_image(
            "consumer_material_graph:emissive",
            make_image(
                [](float u, float v)
                {
                    const bool line = std::fmod(u * 10.0f, 1.0f) < 0.15f || std::fmod(v * 10.0f, 1.0f) < 0.15f;
                    return line ? assets::color{255, 180, 60, 255} : assets::color{20, 20, 20, 255};
                }),
            assets::color_space::srgb);
        return textures;
    }

    /** @brief What one sphere's material holds; a map left empty is not bound. */
    struct sphere_look
    {
        assets::color base_color{255, 255, 255, 255};
        float metalness{0.0f};
        float roughness{1.0f};
        float occlusion_strength{1.0f};
        assets::color emissive{0, 0, 0, 255};
        float emissive_intensity{1.0f};
        std::shared_ptr<rendering_engine::texture_asset> albedo_map;
        std::shared_ptr<rendering_engine::texture_asset> normal_map;
        std::shared_ptr<rendering_engine::texture_asset> metalness_map;
        std::shared_ptr<rendering_engine::texture_asset> roughness_map;
        std::shared_ptr<rendering_engine::texture_asset> occlusion_map;
        std::shared_ptr<rendering_engine::texture_asset> emissive_map;
    };

    /** @brief A material of the graph's template holding @p look. */
    std::shared_ptr<rendering_engine::material> make_graph_material(rendering_engine::material_library& materials,
                                                                    const rendering_engine::material_template& graph,
                                                                    const sphere_look& look)
    {
        std::shared_ptr<rendering_engine::material> material = materials.create_shared_material(graph.name());
        if (material == nullptr)
        {
            return nullptr;
        }
        bool written = material->set_color("base_color", look.base_color);
        written = material->set_float("metalness", look.metalness) && written;
        written = material->set_float("roughness", look.roughness) && written;
        written = material->set_float("occlusion_strength", look.occlusion_strength) && written;
        written = material->set_color("emissive", look.emissive) && written;
        written = material->set_float("emissive_intensity", look.emissive_intensity) && written;
        const std::array<std::pair<const char*, const std::shared_ptr<rendering_engine::texture_asset>*>, 6> maps = {{
            {"albedo_map", &look.albedo_map},
            {"normal_map", &look.normal_map},
            {"metalness_map", &look.metalness_map},
            {"roughness_map", &look.roughness_map},
            {"occlusion_map", &look.occlusion_map},
            {"emissive_map", &look.emissive_map},
        }};
        for (const auto& [slot, texture] : maps)
        {
            if (*texture != nullptr)
            {
                written = material->set_texture(slot, *texture) && written;
            }
        }
        if (!written)
        {
            LOG_ERR("Consumer material graph: the graph '%s' lacks a parameter or texture slot of the standard "
                    "material's",
                    graph_path);
        }
        return material;
    }

    /** @brief A standard material holding @p look. */
    std::shared_ptr<rendering_engine::material> make_standard_material(rendering_engine::material_library& materials,
                                                                       const sphere_look& look)
    {
        std::shared_ptr<rendering_engine::standard_material> material =
            materials.create_shared_material_as<rendering_engine::standard_material>("standard");
        if (material == nullptr)
        {
            return nullptr;
        }
        material->set_base_color(look.base_color);
        material->set_metalness(look.metalness);
        material->set_roughness(look.roughness);
        material->set_occlusion_strength(look.occlusion_strength);
        material->set_emissive(look.emissive);
        material->set_emissive_intensity(look.emissive_intensity);
        if (look.albedo_map != nullptr)
        {
            material->set_albedo_map(look.albedo_map);
        }
        if (look.normal_map != nullptr)
        {
            material->set_normal_map(look.normal_map);
        }
        if (look.metalness_map != nullptr)
        {
            material->set_metalness_map(look.metalness_map);
        }
        if (look.roughness_map != nullptr)
        {
            material->set_roughness_map(look.roughness_map);
        }
        if (look.occlusion_map != nullptr)
        {
            material->set_occlusion_map(look.occlusion_map);
        }
        if (look.emissive_map != nullptr)
        {
            material->set_emissive_map(look.emissive_map);
        }
        return material;
    }

    /**
     * @brief Draws the lightmapped crate of @p scene with @p material in place of its own, keeping its mesh, its
     *        lightmap and the lightmap's placement, so its baked light runs through @p material's template. False
     *        when the scene has no such crate.
     */
    bool redraw_crate(runtime::scene& scene, std::shared_ptr<rendering_engine::material> material)
    {
        runtime::node* crate = scene.find(core::string_id{crate_node});
        const runtime::mesh_component* drawn =
            crate != nullptr ? crate->get_component<runtime::mesh_component>() : nullptr;
        if (drawn == nullptr || drawn->mesh() == nullptr || drawn->lightmap() == nullptr)
        {
            return false;
        }
        std::shared_ptr<rendering_engine::mesh_asset> mesh = drawn->mesh();
        std::shared_ptr<const runtime::lightmap_asset> lightmap = drawn->lightmap();
        const core::math::vec4 scale_offset = drawn->lightmap_scale_offset();
        runtime::mesh_component* redrawn =
            crate->add_component(runtime::mesh_component{std::move(material), std::move(mesh)});
        if (redrawn == nullptr)
        {
            return false;
        }
        redrawn->set_lightmap(std::move(lightmap));
        redrawn->set_lightmap_scale_offset(scale_offset);
        return true;
    }
} // namespace

GAME_MODULE(consumer_material_graph)
{
    rendering_engine::renderer& renderer = *services.renderer;
    rendering_engine::material_library& materials = renderer.materials();
    std::shared_ptr<rendering_engine::material_template> graph;
    if (!g_settings.standard_reference)
    {
        graph = materials.register_graph(graph_path);
        if (graph == nullptr)
        {
            LOG_ERR("Consumer material graph: the graph '%s' did not register", graph_path);
            return;
        }
    }

    runtime::node& environment = scene.create_node("material_graph_environment");
    environment_owner* owner = runtime::add_behavior<environment_owner>(environment);
    owner->renderer = &renderer;
    owner->probe = std::make_unique<rendering_engine::environment_probe>(
        *services.gpu, environment_face_size, environment_faces());
    renderer.set_environment(owner->probe.get());

    const sphere_textures textures = make_textures(*services.assets);
    std::array<sphere_look, 5> looks{};
    looks[0].base_color = assets::color{200, 70, 55, 255};
    looks[0].roughness = 0.5f;
    looks[1].base_color = assets::color{240, 205, 140, 255};
    looks[1].metalness = 1.0f;
    looks[1].roughness = 0.2f;
    looks[2].roughness = 0.6f;
    looks[2].albedo_map = textures.albedo;
    looks[2].normal_map = textures.normal;
    looks[3].base_color = assets::color{180, 190, 200, 255};
    looks[3].metalness = 1.0f;
    looks[3].roughness = 0.9f;
    looks[3].occlusion_strength = 0.8f;
    looks[3].metalness_map = textures.metalness;
    looks[3].roughness_map = textures.roughness;
    looks[3].occlusion_map = textures.occlusion;
    looks[4].base_color = assets::color{40, 40, 45, 255};
    looks[4].roughness = 0.4f;
    looks[4].emissive = assets::color{255, 230, 200, 255};
    looks[4].emissive_intensity = 2.0f;
    looks[4].emissive_map = textures.emissive;

    graph_edit_check* edit_check = nullptr;
    if (g_settings.edit_graph && !g_settings.standard_reference)
    {
        edit_check = runtime::add_behavior<graph_edit_check>(scene.create_node("material_graph_edit_check"));
    }
    const std::shared_ptr<rendering_engine::mesh_asset> mesh =
        services.assets->get_or_create_mesh(assets::mesh_generators::sphere{});
    for (std::size_t index = 0; index < looks.size(); ++index)
    {
        std::shared_ptr<rendering_engine::material> material =
            g_settings.standard_reference ? make_standard_material(materials, looks[index])
                                          : make_graph_material(materials, *graph, looks[index]);
        if (material == nullptr)
        {
            LOG_ERR("Consumer material graph: a material of sphere %zu did not create", index);
            return;
        }
        if (edit_check != nullptr)
        {
            edit_check->materials.push_back(material);
        }
        runtime::node& sphere = scene.create_node("material_graph_sphere_" + std::to_string(index));
        sphere.transform.set_position(core::math::vec3{0.0f, (static_cast<float>(index) - 2.0f) * 1.5f, -1.7f});
        sphere.transform.set_scale(core::math::vec3{0.6f, 0.6f, 0.6f});
        sphere.add_component(runtime::mesh_component{std::move(material), mesh});
    }

    // The crate keeps the scene's values (content/scenes/main.scene.json), which both runs draw it with.
    sphere_look crate_look;
    crate_look.roughness = 0.8f;
    crate_look.albedo_map = services.assets->load_texture(crate_texture);
    std::shared_ptr<rendering_engine::material> crate_material =
        g_settings.standard_reference ? make_standard_material(materials, crate_look)
                                      : make_graph_material(materials, *graph, crate_look);
    if (crate_material == nullptr || !redraw_crate(services.scenes->active_scene(), std::move(crate_material)))
    {
        LOG_ERR("Consumer material graph: the startup scene's lightmapped crate could not be drawn with %s",
                g_settings.standard_reference ? "a standard material" : "the material graph");
        return;
    }
    LOG_INF("Consumer material graph: %zu spheres and the lightmapped crate drawn with %s",
            looks.size(),
            g_settings.standard_reference ? "standard materials" : "the material graph");
}

namespace consumer_material_graph
{
    /** @brief Offers the module and its settings section (game.cpp). */
    void register_module(alpha::application& application)
    {
        register_consumer_material_graph_module(application.modules());
        alpha::settings_section& section = application.add_settings("consumer_material_graph");
        section.add_flag("standard_reference", g_settings.standard_reference)
            .with_cli("--consumer-standard-reference")
            .with_help("draw the material graph's spheres with standard materials of the same values (tools builds)");
        section.add_flag("edit_graph", g_settings.edit_graph)
            .with_cli("--consumer-graph-edit")
            .with_help("check that the materials take an edit of the graph's declarations made while the game runs "
                       "(tools builds)");
    }
} // namespace consumer_material_graph
