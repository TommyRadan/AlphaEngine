// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <assets/image.hpp>
#include <assets/texture_sampler.hpp>
#include <core/math/math.hpp>
#include <rendering_engine/gpu/backend/null/null_device.hpp>
#include <rendering_engine/gpu/buffer.hpp>
#include <rendering_engine/gpu/shader_bindings.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>
#include <rendering_engine/gpu/shader_hot_reload.hpp>
#include <rendering_engine/gpu/texture.hpp>
#include <rendering_engine/lighting/path_tracing_scene.hpp>
#include <rendering_engine/material_library.hpp>
#include <rendering_engine/materials/material.hpp>
#include <rendering_engine/materials/material_parameters.hpp>
#include <rendering_engine/materials/material_template.hpp>
#include <rendering_engine/materials/pipeline_variant.hpp>
#include <rendering_engine/materials/standard_material.hpp>
#include <rendering_engine/mesh_proxy.hpp>
#include <rendering_engine/passes/local_shadow_pass.hpp>
#include <rendering_engine/passes/pass.hpp>
#include <rendering_engine/passes/scene_pass.hpp>
#include <rendering_engine/passes/shadow_casters.hpp>
#include <rendering_engine/passes/shadow_pass.hpp>
#include <rendering_engine/passes/virtual_shadow_pass.hpp>
#include <rendering_engine/render_proxies.hpp>
#include <rendering_engine/renderables/draw_data.hpp>
#include <rendering_engine/renderables/draw_item.hpp>
#include <rendering_engine/resources/texture_asset.hpp>
#include <rendering_engine/wireframe_edges.hpp>
#include <tests/support/material_fixture.hpp>
#include <tests/support/test_support.hpp>

namespace gpu = rendering_engine::gpu;

namespace
{
    // An alpha-tested graph whose cut-out reads what a caster has to
    // compile: a texture behind its keyword, the clock, the view direction
    // and the world normal, beside a normal map the caster has no tangents
    // for.
    constexpr std::string_view foliage_graph = R"({
        "format": "alphaengine.material_graph",
        "version": 1,
        "name": "foliage",
        "alpha_test": true,
        "nodes": [
            { "id": "tint", "type": "parameter", "name": "tint", "value_type": "float4", "default": [0.4, 0.7, 0.3, 1] },
            { "id": "albedo", "type": "texture", "slot": "albedo", "keyword": "USE_ALBEDO_MAP" },
            { "id": "mapped", "type": "multiply", "inputs": { "a": "tint", "b": "albedo" } },
            { "id": "colour", "type": "keyword_switch", "keyword": "USE_ALBEDO_MAP",
              "inputs": { "on": "mapped", "off": "tint" } },
            { "id": "time", "type": "time" },
            { "id": "sway", "type": "sin", "inputs": { "x": "time" } },
            { "id": "view", "type": "view_direction" },
            { "id": "geometric", "type": "world_normal" },
            { "id": "facing", "type": "dot", "inputs": { "a": "view", "b": "geometric" } },
            { "id": "edge", "type": "multiply", "inputs": { "a": "sway", "b": "facing" } },
            { "id": "cutoff", "type": "parameter", "name": "cutoff", "value_type": "float", "default": 0.5 },
            { "id": "threshold", "type": "add", "inputs": { "a": "cutoff", "b": "edge" } },
            { "id": "bumps", "type": "normal_map", "inputs": { "normal": [0, 0, 1] } }
        ],
        "output": { "base_color": "colour.rgb", "opacity": "colour.a", "alpha_cutoff": "threshold", "normal": "bumps" }
    })";

    constexpr std::string_view foliage_path = "game/foliage.matgraph.json";
    constexpr std::string_view foliage_shader = "game/foliage.matgraph.hlsl";

    // A light function: a window's panes, tinted by a parameter and a
    // texture slot.
    constexpr std::string_view window_graph = R"({
        "format": "alphaengine.material_graph",
        "version": 1,
        "name": "window_light",
        "domain": "light_function",
        "nodes": [
            { "id": "uv", "type": "uv" },
            { "id": "cells", "type": "multiply", "inputs": { "a": "uv", "b": [3, 2] } },
            { "id": "cell", "type": "frac", "inputs": { "x": "cells" } },
            { "id": "glass", "type": "saturate", "inputs": { "x": "cell" } },
            { "id": "tint", "type": "parameter", "name": "tint", "value_type": "float3", "default": [1, 0.9, 0.8] },
            { "id": "gobo", "type": "texture", "slot": "gobo" },
            { "id": "dir", "type": "light_direction" },
            { "id": "lit", "type": "multiply", "inputs": { "a": "tint", "b": "gobo.rgb" } },
            { "id": "shaped", "type": "multiply", "inputs": { "a": "lit", "b": "glass.x" } },
            { "id": "light", "type": "multiply", "inputs": { "a": "shaped", "b": "dir.x" } }
        ],
        "output": { "light": "light" }
    })";

    constexpr std::string_view window_path = "game/window.matgraph.json";
    constexpr std::string_view window_shader = "game/window.matgraph.hlsl";

    // A material library on a device with no GPU behind it, as the
    // renderer brings it up, over a content root holding the foliage
    // graph.
    struct library_fixture
    {
        library_fixture() : layouts{device}, content{{std::string{foliage_shader}, std::string{window_shader}}}
        {
            content.write("shaders/" + std::string{foliage_path}, foliage_graph);
            content.write("shaders/" + std::string{window_path}, window_graph);
            layouts.init(library);
        }

        ~library_fixture()
        {
            library.quit();
        }

        library_fixture(const library_fixture&) = delete;
        library_fixture& operator=(const library_fixture&) = delete;
        library_fixture(library_fixture&&) = delete;
        library_fixture& operator=(library_fixture&&) = delete;

        rendering_engine::gpu::backend::null::null_device device;
        tests::material_layouts layouts;
        tests::mounted_content content;
        rendering_engine::material_library library;
    };

    bool has_define(const gpu::shader_defines& defines, std::string_view name)
    {
        return std::any_of(defines.begin(), defines.end(), [name](const auto& define) { return define.first == name; });
    }

    // The light group's layout of the shadow passes (shadow_light_block at
    // binding 0) and their draw-data layout.
    struct shadow_layouts
    {
        explicit shadow_layouts(gpu::device& on) : device(&on)
        {
            gpu::bind_group_layout_entry entry{0, gpu::binding_kind::uniform_buffer};
            entry.has_dynamic_offset = true;
            gpu::bind_group_layout_descriptor light_descriptor{};
            light_descriptor.entries.push_back(entry);
            light = on.create_bind_group_layout(light_descriptor);
            draw = on.create_bind_group_layout(rendering_engine::draw_data_layout_descriptor());
        }

        ~shadow_layouts()
        {
            device->destroy(light);
            device->destroy(draw);
        }

        shadow_layouts(const shadow_layouts&) = delete;
        shadow_layouts& operator=(const shadow_layouts&) = delete;
        shadow_layouts(shadow_layouts&&) = delete;
        shadow_layouts& operator=(shadow_layouts&&) = delete;

        gpu::device* device;
        gpu::bind_group_layout light{};
        gpu::bind_group_layout draw{};
    };

    rendering_engine::draw_item item_of(rendering_engine::material& mat)
    {
        rendering_engine::draw_item item{};
        item.mat = &mat;
        return item;
    }
} // namespace

TEST_CASE("material library: the standard material builds its pipelines against the layouts its shaders bind")
{
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    library_fixture fixture;

    std::unique_ptr<rendering_engine::material> standard = fixture.library.create_material("standard");
    REQUIRE(standard != nullptr);
    CHECK(standard->pipeline().valid());
    CHECK(standard->pipeline(/*mirrored=*/true).valid());
    CHECK(fixture.device.pipeline_errors().empty());

    // The device holds a pipeline to the shaders' bindings as a backend
    // does: the standard material's stages without the layouts they bind
    // are refused. Without the shader compiler there is no code to read the
    // bindings from.
    if constexpr (gpu::has_shader_compiler)
    {
        gpu::shader_variant vertex = standard->get_template_handle()->descriptor().vertex_shader;
        const gpu::shader_module module =
            gpu::create_library_shader_module(fixture.device, vertex, gpu::shader_stage::vertex);
        REQUIRE(module.valid());
        gpu::pipeline_descriptor bare{};
        bare.vertex_shader = module;
        CHECK_FALSE(fixture.device.create_pipeline(bare).valid());
        CHECK(fixture.device.pipeline_errors().size() == 1);
        fixture.device.destroy(module);
    }
}

TEST_CASE("material library: a wireframe draws a line list only through its edges twin where no polygon is a line")
{
    namespace re = rendering_engine;
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    library_fixture fixture;
    // The null device rasterizes no polygon as lines, as WebGPU does.
    REQUIRE(re::draws_wireframe_as_lines(fixture.device.features()));
    const auto topology = [&fixture](gpu::pipeline pipeline)
    {
        const gpu::pipeline_descriptor* descriptor = fixture.device.find_pipeline(pipeline);
        REQUIRE(descriptor != nullptr);
        return descriptor->topology;
    };

    std::unique_ptr<re::material> wireframe = fixture.library.create_material("standard");
    REQUIRE(wireframe != nullptr);
    wireframe->set_wireframe(true);
    // A draw without edges (instanced, not indexed, or its edges not yet
    // written) keeps the triangle list, which such a device fills.
    for (const bool mirrored : {false, true})
    {
        CHECK(topology(wireframe->pipeline(mirrored)) == gpu::primitive_topology::triangles);
        CHECK(topology(wireframe->depth_prepass_pipeline(mirrored)) == gpu::primitive_topology::triangles);
        CHECK(topology(wireframe->depth_prepassed_pipeline(mirrored)) == gpu::primitive_topology::triangles);
        // A draw with edges draws them as a line list, in every pass's twin.
        CHECK(topology(wireframe->pipeline(mirrored, true)) == gpu::primitive_topology::lines);
        CHECK(topology(wireframe->depth_prepass_pipeline(mirrored, true)) == gpu::primitive_topology::lines);
        CHECK(topology(wireframe->surface_prepass_pipeline(mirrored, true)) == gpu::primitive_topology::lines);
        CHECK(topology(wireframe->depth_prepassed_pipeline(mirrored, true)) == gpu::primitive_topology::lines);
        CHECK(wireframe->pipeline(mirrored, true) != wireframe->pipeline(mirrored));
    }

    // An instance that is no wireframe has no edges twin.
    std::unique_ptr<re::material> solid = fixture.library.create_material("standard");
    REQUIRE(solid != nullptr);
    CHECK(solid->pipeline(false, true) == solid->pipeline(false));
    CHECK(topology(solid->pipeline(false, true)) == gpu::primitive_topology::triangles);
    CHECK(fixture.device.pipeline_errors().empty());
}

TEST_CASE("material library: a standard material with a clear coat draws through the clear coat's variant")
{
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    library_fixture fixture;

    std::unique_ptr<rendering_engine::material> created = fixture.library.create_material("standard");
    auto* standard = dynamic_cast<rendering_engine::standard_material*>(created.get());
    REQUIRE(standard != nullptr);
    const uint64_t clearcoat = rendering_engine::keyword_bit(rendering_engine::material_keyword::use_clearcoat);
    CHECK((standard->variant_key().keywords & clearcoat) == 0);

    // The roughness alone leaves the variant; a factor above 0 selects the
    // clear coat's, whose shaders build against the material's layouts.
    standard->set_clearcoat_roughness(0.3f);
    CHECK((standard->variant_key().keywords & clearcoat) == 0);
    standard->set_clearcoat_factor(0.75f);
    CHECK((standard->variant_key().keywords & clearcoat) != 0);
    CHECK(standard->clearcoat_factor() == 0.75f);
    CHECK(standard->clearcoat_roughness() == 0.3f);
    CHECK(standard->pipeline().valid());
    CHECK(fixture.device.pipeline_errors().empty());

    // Held to 0 to 1; a factor of 0 drops the variant again.
    standard->set_clearcoat_factor(2.0f);
    CHECK(standard->clearcoat_factor() == 1.0f);
    standard->set_clearcoat_roughness(-1.0f);
    CHECK(standard->clearcoat_roughness() == 0.0f);
    standard->set_clearcoat_factor(0.0f);
    CHECK((standard->variant_key().keywords & clearcoat) == 0);

    // set_surface sets the coat with the other scalars, held the same way.
    standard->set_surface({.clearcoat_factor = 0.5f, .clearcoat_roughness = 4.0f});
    CHECK((standard->variant_key().keywords & clearcoat) != 0);
    CHECK(standard->clearcoat_factor() == 0.5f);
    CHECK(standard->clearcoat_roughness() == 1.0f);
    standard->set_surface({});
    CHECK((standard->variant_key().keywords & clearcoat) == 0);
}

TEST_CASE("material library: the clear coat's maps are read only in the clear coat's variant")
{
    namespace re = rendering_engine;
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    library_fixture fixture;

    std::unique_ptr<re::material> created = fixture.library.create_material("standard");
    auto* standard = dynamic_cast<re::standard_material*>(created.get());
    REQUIRE(standard != nullptr);
    const uint64_t maps = re::keyword_bit(re::material_keyword::use_clearcoat_map) |
                          re::keyword_bit(re::material_keyword::use_clearcoat_roughness_map) |
                          re::keyword_bit(re::material_keyword::use_clearcoat_normal_map);
    const assets::image pixel{1, 1, assets::color{255, 255, 255, 255}};
    standard->set_clearcoat_map(pixel);
    standard->set_clearcoat_roughness_map(pixel);
    standard->set_clearcoat_normal_map(pixel);
    // Without a coat, its maps stay bound but unread.
    CHECK((standard->variant_key().keywords & maps) == 0);

    standard->set_clearcoat_factor(1.0f);
    CHECK((standard->variant_key().keywords & maps) == maps);
    CHECK(standard->pipeline().valid());
    CHECK(fixture.device.pipeline_errors().empty());

    // The normal map needs the tangent frame, as the base's does.
    standard->set_tangents(false);
    CHECK((standard->variant_key().keywords & re::keyword_bit(re::material_keyword::use_clearcoat_normal_map)) == 0);
    standard->set_tangents(true);
    standard->clear_clearcoat_roughness_map();
    CHECK((standard->variant_key().keywords & re::keyword_bit(re::material_keyword::use_clearcoat_roughness_map)) == 0);
    CHECK(standard->pipeline().valid());
}

TEST_CASE("material library: a standard material with a sheen draws through the sheen's variant")
{
    namespace re = rendering_engine;
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    library_fixture fixture;

    std::unique_ptr<re::material> created = fixture.library.create_material("standard");
    auto* standard = dynamic_cast<re::standard_material*>(created.get());
    REQUIRE(standard != nullptr);
    const uint64_t sheen = re::keyword_bit(re::material_keyword::use_sheen);
    CHECK((standard->variant_key().keywords & sheen) == 0);

    // The roughness alone leaves the variant; a colour above black selects
    // the sheen's, whose shaders build against the material's layouts.
    standard->set_sheen_roughness(0.4f);
    CHECK((standard->variant_key().keywords & sheen) == 0);
    standard->set_sheen_color({0.0f, 0.0f, 0.5f});
    CHECK((standard->variant_key().keywords & sheen) != 0);
    CHECK(standard->sheen_color().z == 0.5f);
    CHECK(standard->sheen_roughness() == 0.4f);
    CHECK(standard->pipeline().valid());
    CHECK(fixture.device.pipeline_errors().empty());

    // Under a clear coat as well.
    standard->set_clearcoat_factor(1.0f);
    CHECK((standard->variant_key().keywords & sheen) != 0);
    CHECK(standard->pipeline().valid());
    CHECK(fixture.device.pipeline_errors().empty());
    standard->set_clearcoat_factor(0.0f);

    // Held to 0 to 1 a component; black drops the variant again.
    standard->set_sheen_color({2.0f, -1.0f, std::numeric_limits<float>::quiet_NaN()});
    CHECK(standard->sheen_color().x == 1.0f);
    CHECK(standard->sheen_color().y == 0.0f);
    CHECK(standard->sheen_color().z == 0.0f);
    standard->set_sheen_roughness(3.0f);
    CHECK(standard->sheen_roughness() == 1.0f);
    standard->set_sheen_color({0.0f, 0.0f, 0.0f});
    CHECK((standard->variant_key().keywords & sheen) == 0);

    // set_surface sets the sheen with the other scalars, held the same way.
    standard->set_surface({.sheen_color = {0.2f, 0.3f, 0.4f}, .sheen_roughness = -2.0f});
    CHECK((standard->variant_key().keywords & sheen) != 0);
    CHECK(standard->sheen_color().y == 0.3f);
    CHECK(standard->sheen_roughness() == 0.0f);
    standard->set_surface({});
    CHECK((standard->variant_key().keywords & sheen) == 0);
}

TEST_CASE("material library: a standard material with anisotropy draws through the anisotropy's variant")
{
    namespace re = rendering_engine;
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    library_fixture fixture;

    std::unique_ptr<re::material> created = fixture.library.create_material("standard");
    auto* standard = dynamic_cast<re::standard_material*>(created.get());
    REQUIRE(standard != nullptr);
    const uint64_t anisotropy = re::keyword_bit(re::material_keyword::use_anisotropy);
    CHECK((standard->variant_key().keywords & anisotropy) == 0);

    // The rotation alone leaves the variant; a strength above 0 selects the
    // anisotropy's, whose shaders build against the material's layouts.
    standard->set_anisotropy_rotation(1.5f);
    CHECK((standard->variant_key().keywords & anisotropy) == 0);
    standard->set_anisotropy_strength(0.6f);
    CHECK((standard->variant_key().keywords & anisotropy) != 0);
    CHECK(standard->anisotropy_strength() == 0.6f);
    CHECK(standard->anisotropy_rotation() == 1.5f);
    CHECK(standard->pipeline().valid());
    CHECK(fixture.device.pipeline_errors().empty());

    // The block holds the strength and the rotation's cosine and sine, in
    // its eighth row.
    const gpu::bind_group_descriptor* group = fixture.device.find_bind_group(standard->per_material_bind_group());
    REQUIRE(group != nullptr);
    gpu::buffer params{};
    for (const gpu::binding_value& entry : group->entries)
    {
        if (entry.binding == gpu::shader_bindings::material_params && entry.kind == gpu::binding_kind::uniform_buffer)
        {
            params = entry.buffer_value;
        }
    }
    REQUIRE(params.valid());
    std::array<float, 4> row{};
    fixture.device.read_buffer(params, row.data(), sizeof(row), 112);
    CHECK(row[0] == doctest::Approx(0.6f));
    CHECK(row[1] == doctest::Approx(std::cos(1.5f)));
    CHECK(row[2] == doctest::Approx(std::sin(1.5f)));

    // With a clear coat and a sheen as well, and without the tangent frame,
    // which leaves the lobe isotropic.
    standard->set_clearcoat_factor(1.0f);
    standard->set_sheen_color({0.5f, 0.5f, 0.5f});
    CHECK(standard->pipeline().valid());
    standard->set_tangents(false);
    CHECK((standard->variant_key().keywords & anisotropy) != 0);
    CHECK(standard->pipeline().valid());
    CHECK(fixture.device.pipeline_errors().empty());
    standard->set_tangents(true);
    standard->set_clearcoat_factor(0.0f);
    standard->set_sheen_color({0.0f, 0.0f, 0.0f});

    // The strength is held to 0 to 1, the rotation to a finite angle; 0
    // drops the variant again.
    standard->set_anisotropy_strength(4.0f);
    CHECK(standard->anisotropy_strength() == 1.0f);
    standard->set_anisotropy_rotation(std::numeric_limits<float>::infinity());
    CHECK(standard->anisotropy_rotation() == 0.0f);
    standard->set_anisotropy_rotation(-7.0f);
    CHECK(standard->anisotropy_rotation() == -7.0f);
    standard->set_anisotropy_strength(-1.0f);
    CHECK(standard->anisotropy_strength() == 0.0f);
    CHECK((standard->variant_key().keywords & anisotropy) == 0);

    // set_surface sets the anisotropy with the other scalars, held the same way.
    standard->set_surface({.anisotropy_strength = 0.3f, .anisotropy_rotation = 0.25f});
    CHECK((standard->variant_key().keywords & anisotropy) != 0);
    CHECK(standard->anisotropy_strength() == 0.3f);
    CHECK(standard->anisotropy_rotation() == 0.25f);
    standard->set_surface({.anisotropy_strength = std::numeric_limits<float>::quiet_NaN()});
    CHECK(standard->anisotropy_strength() == 0.0f);
    CHECK((standard->variant_key().keywords & anisotropy) == 0);
}

TEST_CASE("material library: a standard material with a scattering profile draws through its variant")
{
    namespace re = rendering_engine;
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    library_fixture fixture;

    std::unique_ptr<re::material> created = fixture.library.create_material("standard");
    auto* standard = dynamic_cast<re::standard_material*>(created.get());
    REQUIRE(standard != nullptr);
    const uint64_t subsurface = re::keyword_bit(re::material_keyword::use_subsurface);
    CHECK((standard->variant_key().keywords & subsurface) == 0);

    // The colour alone, or the radius alone, leaves the variant; both
    // select it, whose shaders build against the material's layouts.
    standard->set_subsurface_color({1.0f, 0.37f, 0.3f});
    CHECK((standard->variant_key().keywords & subsurface) == 0);
    standard->set_subsurface_radius(0.01f);
    CHECK((standard->variant_key().keywords & subsurface) != 0);
    CHECK(standard->subsurface_color().y == 0.37f);
    CHECK(standard->subsurface_radius() == 0.01f);
    CHECK(standard->pipeline().valid());
    CHECK(fixture.device.pipeline_errors().empty());

    // With the sheen and the clear coat as well.
    standard->set_sheen_color({0.2f, 0.2f, 0.2f});
    standard->set_clearcoat_factor(1.0f);
    CHECK(standard->pipeline().valid());
    CHECK(fixture.device.pipeline_errors().empty());

    // The colour is held to 0 to 1 a component, the radius to 0 and up;
    // a radius of 0 drops the variant again.
    standard->set_subsurface_color({2.0f, -1.0f, std::numeric_limits<float>::quiet_NaN()});
    CHECK(standard->subsurface_color().x == 1.0f);
    CHECK(standard->subsurface_color().y == 0.0f);
    CHECK(standard->subsurface_color().z == 0.0f);
    standard->set_subsurface_radius(-3.0f);
    CHECK(standard->subsurface_radius() == 0.0f);
    CHECK((standard->variant_key().keywords & subsurface) == 0);

    // set_surface sets the profile with the other scalars.
    standard->set_surface({.subsurface_color = {1.0f, 0.5f, 0.25f}, .subsurface_radius = 0.02f});
    CHECK((standard->variant_key().keywords & subsurface) != 0);
    CHECK(standard->subsurface_color().z == 0.25f);
    standard->set_surface({});
    CHECK((standard->variant_key().keywords & subsurface) == 0);
}

TEST_CASE("material library: the sheen's maps are read only in the sheen's variant")
{
    namespace re = rendering_engine;
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    library_fixture fixture;

    std::unique_ptr<re::material> created = fixture.library.create_material("standard");
    auto* standard = dynamic_cast<re::standard_material*>(created.get());
    REQUIRE(standard != nullptr);
    const uint64_t maps = re::keyword_bit(re::material_keyword::use_sheen_color_map) |
                          re::keyword_bit(re::material_keyword::use_sheen_roughness_map);
    const assets::image pixel{1, 1, assets::color{255, 255, 255, 255}};
    standard->set_sheen_color_map(pixel);
    standard->set_sheen_roughness_map(pixel);
    // Without a sheen, its maps stay bound but unread.
    CHECK((standard->variant_key().keywords & maps) == 0);

    standard->set_sheen_color({1.0f, 1.0f, 1.0f});
    CHECK((standard->variant_key().keywords & maps) == maps);
    CHECK(standard->pipeline().valid());
    CHECK(fixture.device.pipeline_errors().empty());

    standard->clear_sheen_color_map();
    CHECK((standard->variant_key().keywords & re::keyword_bit(re::material_keyword::use_sheen_color_map)) == 0);
    CHECK((standard->variant_key().keywords & re::keyword_bit(re::material_keyword::use_sheen_roughness_map)) != 0);
    CHECK(standard->pipeline().valid());
    CHECK(fixture.device.pipeline_errors().empty());
}

TEST_CASE("material library: the anisotropy's map is read only in the anisotropy's variant")
{
    namespace re = rendering_engine;
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    library_fixture fixture;

    std::unique_ptr<re::material> created = fixture.library.create_material("standard");
    auto* standard = dynamic_cast<re::standard_material*>(created.get());
    REQUIRE(standard != nullptr);
    const uint64_t map = re::keyword_bit(re::material_keyword::use_anisotropy_map);
    const assets::image pixel{1, 1, assets::color{255, 128, 255, 255}};
    standard->set_anisotropy_map(pixel);
    // Without anisotropy, its map stays bound but unread.
    CHECK((standard->variant_key().keywords & map) == 0);

    standard->set_anisotropy_strength(1.0f);
    CHECK((standard->variant_key().keywords & map) == map);
    CHECK(standard->pipeline().valid());
    CHECK(fixture.device.pipeline_errors().empty());

    standard->clear_anisotropy_map();
    CHECK((standard->variant_key().keywords & map) == 0);
    CHECK((standard->variant_key().keywords & re::keyword_bit(re::material_keyword::use_anisotropy)) != 0);
    CHECK(standard->pipeline().valid());
    CHECK(fixture.device.pipeline_errors().empty());
}

TEST_CASE("material library: a transmissive standard material reads the scene colour, after the opaque queue")
{
    namespace re = rendering_engine;
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    library_fixture fixture;

    std::unique_ptr<re::material> created = fixture.library.create_material("standard");
    auto* standard = dynamic_cast<re::standard_material*>(created.get());
    REQUIRE(standard != nullptr);
    const uint64_t transmission = re::keyword_bit(re::material_keyword::use_transmission);
    const uint64_t volume = re::keyword_bit(re::material_keyword::use_volume);
    CHECK_FALSE(standard->reads_scene_color());
    CHECK(standard->draws_in_depth_prepass());

    // A thickness alone draws no volume: it is read only through the
    // transmission.
    standard->set_thickness(0.5f);
    CHECK((standard->variant_key().keywords & (transmission | volume)) == 0);

    // A factor above 0 selects the transmission's variant, which reads the
    // scene colour copy and so stays out of the depth pre-pass, and with
    // the thickness the volume's; both build against the material's
    // layouts and the scene pass's.
    standard->set_transmission_factor(0.8f);
    CHECK((standard->variant_key().keywords & transmission) != 0);
    CHECK((standard->variant_key().keywords & volume) != 0);
    CHECK(standard->reads_scene_color());
    CHECK_FALSE(standard->draws_in_depth_prepass());
    CHECK(standard->transmission_factor() == 0.8f);
    CHECK(standard->pipeline().valid());
    CHECK(fixture.device.pipeline_errors().empty());

    // A thin wall: no volume.
    standard->set_thickness(0.0f);
    CHECK((standard->variant_key().keywords & transmission) != 0);
    CHECK((standard->variant_key().keywords & volume) == 0);
    CHECK(standard->pipeline().valid());
    CHECK(fixture.device.pipeline_errors().empty());

    // Under a clear coat and a sheen as well, skinned and instanced.
    standard->set_thickness(1.0f);
    standard->set_clearcoat_factor(1.0f);
    standard->set_sheen_color({0.5f, 0.5f, 0.5f});
    CHECK(standard->pipeline().valid());
    standard->set_skinned(true);
    CHECK(standard->pipeline().valid());
    standard->set_skinned(false);
    standard->set_instanced(true);
    CHECK(standard->pipeline().valid());
    CHECK(fixture.device.pipeline_errors().empty());
    standard->set_instanced(false);

    // The values are held to their ranges: the factor 0 to 1, the
    // thickness 0 or more, the attenuation distance above 0 (infinite, no
    // attenuation, otherwise) and the colour 0 to 1 a component.
    standard->set_transmission_factor(4.0f);
    CHECK(standard->transmission_factor() == 1.0f);
    standard->set_thickness(-1.0f);
    CHECK(standard->thickness() == 0.0f);
    standard->set_attenuation_distance(0.25f);
    CHECK(standard->attenuation_distance() == 0.25f);
    standard->set_attenuation_distance(0.0f);
    CHECK(std::isinf(standard->attenuation_distance()));
    standard->set_attenuation_color({2.0f, 0.5f, std::numeric_limits<float>::quiet_NaN()});
    CHECK(standard->attenuation_color().x == 1.0f);
    CHECK(standard->attenuation_color().y == 0.5f);
    CHECK(standard->attenuation_color().z == 1.0f);

    // A transparent material keeps its queue: the scene pass draws it after
    // the transmissive ones, though its variant reads the copy too.
    standard->set_transparent(true);
    CHECK(standard->reads_scene_color());
    CHECK_FALSE(standard->draws_in_depth_prepass());
    standard->set_transparent(false);

    // set_surface sets them with the other scalars; a factor of 0 drops the
    // variant again.
    standard->set_surface({.transmission_factor = 0.5f, .thickness = 2.0f, .attenuation_distance = -1.0f});
    CHECK((standard->variant_key().keywords & (transmission | volume)) == (transmission | volume));
    CHECK(std::isinf(standard->attenuation_distance()));
    standard->set_surface({});
    CHECK((standard->variant_key().keywords & (transmission | volume)) == 0);
    CHECK_FALSE(standard->reads_scene_color());
}

TEST_CASE("material library: a blended surface that refracts has the scene pass copy the scene colour")
{
    namespace re = rendering_engine;
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    library_fixture fixture;

    std::unique_ptr<re::material> plain = fixture.library.create_material("standard");
    std::unique_ptr<re::material> glass_created = fixture.library.create_material("standard");
    auto* glass = dynamic_cast<re::standard_material*>(glass_created.get());
    REQUIRE(glass != nullptr);
    glass->set_transmission_factor(1.0f);
    glass->set_transparent(true);
    // Blended glass reads the copy too, and its variant builds.
    CHECK(glass->reads_scene_color());
    CHECK(glass->pipeline().valid());
    CHECK(fixture.device.pipeline_errors().empty());

    // The list as the scene pass sorts it: the opaque queue, then the
    // blended glass alone, with no transmissive item between them.
    std::vector<re::draw_item> items(3);
    items[0].mat = plain.get();
    items[1].mat = plain.get();
    items[2].mat = glass;
    CHECK(re::scene_pass::reads_scene_color_after(items, 2));
    CHECK_FALSE(re::scene_pass::reads_scene_color_after(items, 3));

    // Without a reader after the opaque queue there is nothing to copy for.
    items[2].mat = plain.get();
    CHECK_FALSE(re::scene_pass::reads_scene_color_after(items, 2));
    CHECK_FALSE(re::scene_pass::reads_scene_color_after({}, 0));
}

TEST_CASE("material library: a template that reads the scene colour reads it from every instance, keyword or not")
{
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    library_fixture fixture;
    rendering_engine::material_template_descriptor descriptor =
        fixture.library.get_standard_material_template()->descriptor();
    descriptor.name = "seen_through";
    descriptor.reads_scene_color = true;
    REQUIRE(fixture.library.register_template(std::move(descriptor)) != nullptr);

    std::unique_ptr<rendering_engine::material> created = fixture.library.create_material("seen_through");
    REQUIRE(created != nullptr);
    CHECK((created->variant_key().keywords &
           rendering_engine::keyword_bit(rendering_engine::material_keyword::use_transmission)) == 0);
    // Opaque, it draws after the copy, in the transmissive queue, and so
    // out of the depth pre-pass; transparent, it reads the copy from the
    // transparent queue.
    CHECK(created->reads_scene_color());
    CHECK_FALSE(created->draws_in_depth_prepass());
    created->set_transparent(true);
    CHECK(created->reads_scene_color());
    CHECK(created->pipeline().valid());
    CHECK(fixture.device.pipeline_errors().empty());

    std::unique_ptr<rendering_engine::material> standard = fixture.library.create_material("standard");
    REQUIRE(standard != nullptr);
    CHECK_FALSE(standard->reads_scene_color());
}

TEST_CASE("material library: a standard material with a diffuse transmission stays in the opaque queue")
{
    namespace re = rendering_engine;
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    library_fixture fixture;

    std::unique_ptr<re::material> created = fixture.library.create_material("standard");
    auto* standard = dynamic_cast<re::standard_material*>(created.get());
    REQUIRE(standard != nullptr);
    const uint64_t diffuse = re::keyword_bit(re::material_keyword::use_diffuse_transmission);
    standard->set_diffuse_transmission_color({0.4f, 0.9f, 0.1f});
    CHECK((standard->variant_key().keywords & diffuse) == 0);
    standard->set_diffuse_transmission_factor(0.6f);
    CHECK((standard->variant_key().keywords & diffuse) != 0);
    CHECK(standard->diffuse_transmission_factor() == 0.6f);
    CHECK(standard->diffuse_transmission_color().y == 0.9f);
    CHECK_FALSE(standard->reads_scene_color());
    CHECK(standard->draws_in_depth_prepass());
    CHECK(standard->pipeline().valid());
    CHECK(fixture.device.pipeline_errors().empty());

    // With the transmission as well.
    standard->set_transmission_factor(0.5f);
    CHECK(standard->pipeline().valid());
    CHECK(fixture.device.pipeline_errors().empty());
    standard->set_transmission_factor(0.0f);

    standard->set_diffuse_transmission_factor(-1.0f);
    CHECK((standard->variant_key().keywords & diffuse) == 0);
}

TEST_CASE(
    "material library: the transmission's, the volume's and the diffuse transmission's maps are read in their variants")
{
    namespace re = rendering_engine;
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    library_fixture fixture;

    std::unique_ptr<re::material> created = fixture.library.create_material("standard");
    auto* standard = dynamic_cast<re::standard_material*>(created.get());
    REQUIRE(standard != nullptr);
    const uint64_t transmission_map = re::keyword_bit(re::material_keyword::use_transmission_map);
    const uint64_t thickness_map = re::keyword_bit(re::material_keyword::use_thickness_map);
    const uint64_t diffuse_maps = re::keyword_bit(re::material_keyword::use_diffuse_transmission_map) |
                                  re::keyword_bit(re::material_keyword::use_diffuse_transmission_color_map);
    const assets::image pixel{1, 1, assets::color{255, 255, 255, 255}};
    standard->set_transmission_map(pixel);
    standard->set_thickness_map(pixel);
    standard->set_diffuse_transmission_map(pixel);
    standard->set_diffuse_transmission_color_map(pixel);
    // Without their lobes, the maps stay bound but unread.
    CHECK((standard->variant_key().keywords & (transmission_map | thickness_map | diffuse_maps)) == 0);

    standard->set_transmission_factor(1.0f);
    CHECK((standard->variant_key().keywords & transmission_map) != 0);
    // The thickness map waits for a volume.
    CHECK((standard->variant_key().keywords & thickness_map) == 0);
    standard->set_thickness(0.1f);
    CHECK((standard->variant_key().keywords & thickness_map) != 0);
    standard->set_diffuse_transmission_factor(0.5f);
    CHECK((standard->variant_key().keywords & diffuse_maps) == diffuse_maps);
    CHECK(standard->pipeline().valid());
    CHECK(fixture.device.pipeline_errors().empty());

    standard->clear_thickness_map();
    CHECK((standard->variant_key().keywords & thickness_map) == 0);
    standard->clear_diffuse_transmission_color_map();
    CHECK((standard->variant_key().keywords & diffuse_maps) ==
          re::keyword_bit(re::material_keyword::use_diffuse_transmission_map));
    CHECK(standard->pipeline().valid());
    CHECK(fixture.device.pipeline_errors().empty());
}

TEST_CASE("material library: an alpha-tested graph's instances start cut out, with a shadow caster of the graph")
{
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    library_fixture fixture;

    const std::shared_ptr<rendering_engine::material_template> tmpl = fixture.library.register_graph(foliage_path);
    REQUIRE(tmpl != nullptr);
    CHECK(tmpl->name() == "foliage");
    CHECK(tmpl->has_shadow_caster());
    CHECK(tmpl->descriptor().shadow_caster.path == foliage_shader);
    CHECK(has_define(tmpl->descriptor().shadow_caster.defines, "AE_SHADOW_CASTER"));

    std::unique_ptr<rendering_engine::material> leaf = fixture.library.create_material("foliage");
    REQUIRE(leaf != nullptr);
    CHECK(leaf->is_alpha_tested());
    CHECK(leaf->has_keyword("HAS_TANGENTS"));
    CHECK(leaf->pipeline().valid());
    rendering_engine::material_params wire = leaf->params();
    wire.wireframe = true;
    leaf->set_params(wire);
    CHECK(leaf->pipeline().valid());
    CHECK(fixture.device.pipeline_errors().empty());

    // The caster keeps the keywords its graph reads and drops those of the
    // vertex stream and the shading, and binds the instance's own group.
    const gpu::shader_variant caster = tmpl->shadow_caster_variant(leaf->variant_key().keywords);
    CHECK(caster.path == foliage_shader);
    CHECK(has_define(caster.defines, "AE_SHADOW_CASTER"));
    CHECK(has_define(caster.defines, "ALPHA_TEST"));
    CHECK_FALSE(has_define(caster.defines, "HAS_TANGENTS"));
    CHECK_FALSE(has_define(caster.defines, "WIREFRAME"));
    CHECK_FALSE(has_define(caster.defines, "AE_MATERIAL_BY_INDEX"));

    // The keyword is the instance's: clearing it draws the graph opaque.
    CHECK(leaf->set_keyword("ALPHA_TEST", false));
    CHECK_FALSE(leaf->is_alpha_tested());

    // The standard material names no caster of its own.
    const std::shared_ptr<rendering_engine::material_template> standard = fixture.library.find_template("standard");
    CHECK_FALSE(standard->has_shadow_caster());
    CHECK(standard->shadow_caster_variant(leaf->variant_key().keywords).path.empty());
}

TEST_CASE("material library: a light function graph registers a fullscreen template with no per-frame group")
{
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    library_fixture fixture;

    const std::shared_ptr<rendering_engine::material_template> tmpl = fixture.library.register_graph(window_path);
    REQUIRE(tmpl != nullptr);
    CHECK(tmpl->name() == "window_light");
    CHECK(tmpl->descriptor().fullscreen);
    CHECK_FALSE(tmpl->has_frame_layout());
    CHECK_FALSE(tmpl->draws_by_index());
    CHECK_FALSE(tmpl->has_shadow_caster());
    CHECK(tmpl->per_draw_slot() == 0);
    CHECK(tmpl->per_material_slot() == 1);
    CHECK(tmpl->descriptor().vertex_layouts.empty());

    std::unique_ptr<rendering_engine::material> window = fixture.library.create_material("window_light");
    REQUIRE(window != nullptr);
    CHECK(window->set_vector("tint", core::math::vec3{0.5f, 0.5f, 0.5f}));
    CHECK_FALSE(window->params().depth_test);
    CHECK(window->pipeline().valid());
    CHECK(window->per_material_bind_group().valid());
    CHECK(fixture.device.pipeline_errors().empty());
}

TEST_CASE("material library: the surface pre-pass twins write the surface target where the template has one")
{
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    library_fixture fixture;

    // The standard material and every material graph write it through
    // their fragment stage compiled for it.
    std::unique_ptr<rendering_engine::material> standard = fixture.library.create_material("standard");
    REQUIRE(standard != nullptr);
    CHECK(standard->get_template().descriptor().surface_prepass);
    CHECK(standard->surface_prepass_pipeline(false).valid());
    CHECK(standard->surface_prepass_pipeline(true).valid());
    CHECK(standard->surface_prepass_pipeline(false) != standard->depth_prepass_pipeline(false));
    REQUIRE(fixture.library.register_graph(foliage_path) != nullptr);
    std::unique_ptr<rendering_engine::material> leaf = fixture.library.create_material("foliage");
    REQUIRE(leaf != nullptr);
    CHECK(leaf->get_template().descriptor().surface_prepass);
    CHECK(leaf->surface_prepass_pipeline(false).valid());

    // A template without one draws its twin depth-only.
    std::unique_ptr<rendering_engine::material> phong = fixture.library.create_material("phong");
    REQUIRE(phong != nullptr);
    CHECK_FALSE(phong->get_template().descriptor().surface_prepass);
    CHECK(phong->surface_prepass_pipeline(false).valid());
    CHECK(fixture.device.pipeline_errors().empty());
}

TEST_CASE("material library: an order-independent transparent material draws into the order-independent targets")
{
    namespace re = rendering_engine;
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    library_fixture fixture;
    REQUIRE(fixture.library.register_graph(foliage_path) != nullptr);

    for (const char* name : {"standard", "basic", "foliage"})
    {
        CAPTURE(name);
        std::unique_ptr<re::material> created = fixture.library.create_material(name);
        REQUIRE(created != nullptr);
        CHECK(created->get_template().order_independent());
        if (created->is_alpha_tested())
        {
            CHECK(created->set_keyword("ALPHA_TEST", false));
        }
        re::material_params params = created->params();
        params.transparent = true;
        params.order_independent = true;
        created->set_params(params);
        CHECK(created->draws_order_independent());

        // The variant writes the two targets, both adding up, over the
        // scene depth, and its shaders build against its layouts.
        const gpu::pipeline_descriptor* descriptor = fixture.device.find_pipeline(created->pipeline());
        REQUIRE(descriptor != nullptr);
        CHECK(descriptor->attachment_blend.empty());
        CHECK(descriptor->blend.enabled);
        CHECK(descriptor->blend.src == gpu::blend_factor::one);
        CHECK(descriptor->blend.dst == gpu::blend_factor::one);
        REQUIRE(descriptor->attachments.size() == 1);
        CHECK(descriptor->attachments[0].color_count == 2);
        CHECK(descriptor->attachments[0].has_depth);
        CHECK_FALSE(descriptor->depth.write_enabled);
        CHECK(created->pipeline(/*mirrored=*/true).valid());

        // Turned off, it blends in the sorted queue again.
        created->set_order_independent(false);
        CHECK_FALSE(created->draws_order_independent());
        const gpu::pipeline_descriptor* sorted = fixture.device.find_pipeline(created->pipeline());
        REQUIRE(sorted != nullptr);
        CHECK(sorted->attachments.empty());
        CHECK(sorted->blend.enabled);
        CHECK(sorted->blend.dst == gpu::blend_factor::one_minus_src_alpha);
    }
    CHECK(fixture.device.pipeline_errors().empty());

    // A template whose shaders cannot write the targets keeps the sorted queue.
    std::unique_ptr<re::material> phong = fixture.library.create_material("phong");
    REQUIRE(phong != nullptr);
    CHECK_FALSE(phong->get_template().order_independent());
    re::material_params params = phong->params();
    params.transparent = true;
    params.order_independent = true;
    phong->set_params(params);
    CHECK_FALSE(phong->draws_order_independent());
    CHECK(phong->params().order_independent);
}

TEST_CASE("material library: a template's own keyword compiles shaders of its own")
{
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    library_fixture fixture;
    rendering_engine::material_template_descriptor descriptor =
        fixture.library.get_standard_material_template()->descriptor();
    descriptor.name = "scrolled";
    descriptor.keywords = {"SCROLL"};
    const std::shared_ptr<rendering_engine::material_template> tmpl =
        fixture.library.register_template(std::move(descriptor));
    REQUIRE(tmpl != nullptr);

    // SCROLL is the template's first keyword, above the engine's 32 bits:
    // an instance that differs from another in it alone compiles a keyword
    // set of its own.
    std::unique_ptr<rendering_engine::material> plain = fixture.library.create_material("scrolled");
    REQUIRE(plain != nullptr);
    CHECK(plain->pipeline().valid());
    const std::size_t plain_sets = tmpl->shader_set_count();
    std::unique_ptr<rendering_engine::material> scrolled = fixture.library.create_material("scrolled");
    REQUIRE(scrolled != nullptr);
    REQUIRE(scrolled->set_keyword("SCROLL", true));
    REQUIRE((scrolled->variant_key().keywords & rendering_engine::template_keyword_bit(0)) != 0);
    CHECK(scrolled->pipeline().valid());
    CHECK(tmpl->shader_set_count() == plain_sets + 1);
    CHECK(scrolled->pipeline() != plain->pipeline());
    CHECK(fixture.device.pipeline_errors().empty());
}

TEST_CASE("shadow casters: an alpha-tested graph casts through its own caster, the standard material the shared one")
{
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    library_fixture fixture;
    REQUIRE(fixture.library.register_graph(foliage_path) != nullptr);
    const shadow_layouts layouts{fixture.device};
    rendering_engine::alpha_tested_shadow_pipeline alpha =
        rendering_engine::make_alpha_tested_shadow_pipeline(layouts.light, layouts.draw, {}, {}, {}, {});

    std::unique_ptr<rendering_engine::material> leaf = fixture.library.create_material("foliage");
    std::unique_ptr<rendering_engine::material> wire_leaf = fixture.library.create_material("foliage");
    rendering_engine::material_params wire = wire_leaf->params();
    wire.wireframe = true;
    wire_leaf->set_params(wire);
    std::unique_ptr<rendering_engine::material> mapped_leaf = fixture.library.create_material("foliage");
    REQUIRE(mapped_leaf->set_keyword("USE_ALBEDO_MAP", true));
    std::unique_ptr<rendering_engine::material> solid_leaf = fixture.library.create_material("foliage");
    REQUIRE(solid_leaf->set_keyword("ALPHA_TEST", false));
    std::unique_ptr<rendering_engine::material> standard = fixture.library.create_material("standard");
    REQUIRE(standard->set_keyword("ALPHA_TEST", true));

    // The graph's caster is built on its first caster, and the instances
    // whose caster keywords agree share it, a wireframe one among them.
    rendering_engine::prepare_alpha_tested_shadow_pipeline(fixture.device, alpha, item_of(*leaf));
    REQUIRE(alpha.template_casters.size() == 1);
    const gpu::pipeline graph_caster = alpha.template_casters.front().pipeline;
    CHECK(graph_caster.valid());
    CHECK(fixture.device.pipeline_errors().empty());
    rendering_engine::prepare_alpha_tested_shadow_pipeline(fixture.device, alpha, item_of(*wire_leaf));
    CHECK(alpha.template_casters.size() == 1);
    CHECK(rendering_engine::alpha_tested_shadow_pipeline_for(alpha, item_of(*leaf)) == graph_caster);
    CHECK(rendering_engine::alpha_tested_shadow_pipeline_for(alpha, item_of(*wire_leaf)) == graph_caster);
    // The standard material's caster is not built for the graph.
    CHECK_FALSE(alpha.pipeline.valid());

    // Another keyword the graph reads makes another caster.
    CHECK_FALSE(rendering_engine::alpha_tested_shadow_pipeline_for(alpha, item_of(*mapped_leaf)).valid());
    rendering_engine::prepare_alpha_tested_shadow_pipeline(fixture.device, alpha, item_of(*mapped_leaf));
    REQUIRE(alpha.template_casters.size() == 2);
    const gpu::pipeline mapped_caster =
        rendering_engine::alpha_tested_shadow_pipeline_for(alpha, item_of(*mapped_leaf));
    CHECK(mapped_caster.valid());
    CHECK(mapped_caster != graph_caster);

    // A graph instance without the alpha test casts opaque.
    rendering_engine::prepare_alpha_tested_shadow_pipeline(fixture.device, alpha, item_of(*solid_leaf));
    CHECK(alpha.template_casters.size() == 2);
    CHECK_FALSE(rendering_engine::alpha_tested_shadow_pipeline_for(alpha, item_of(*solid_leaf)).valid());

    // An instanced draw of the graph casts through a caster of its own,
    // which reads its instances' placement from the per-instance stream;
    // the standard material's instanced draws cast opaque.
    std::unique_ptr<rendering_engine::material> instanced_leaf = fixture.library.create_material("foliage");
    REQUIRE(instanced_leaf->set_keyword("INSTANCED", true));
    CHECK((rendering_engine::material_template::shadow_caster_keywords(instanced_leaf->variant_key().keywords) &
           rendering_engine::keyword_bit(rendering_engine::material_keyword::instanced)) != 0);
    gpu::buffer_descriptor stream{};
    stream.size = 4 * sizeof(rendering_engine::mesh_instance);
    stream.usage = gpu::buffer_usage_vertex;
    rendering_engine::draw_item instanced_item = item_of(*instanced_leaf);
    instanced_item.instance_buffer = fixture.device.create_buffer(stream);
    REQUIRE(instanced_item.instance_buffer.valid());
    rendering_engine::prepare_alpha_tested_shadow_pipeline(fixture.device, alpha, instanced_item);
    REQUIRE(alpha.template_casters.size() == 3);
    const gpu::pipeline instanced_caster = rendering_engine::alpha_tested_shadow_pipeline_for(alpha, instanced_item);
    CHECK(instanced_caster.valid());
    CHECK(instanced_caster != graph_caster);
    CHECK(fixture.device.pipeline_errors().empty());
    rendering_engine::draw_item instanced_standard = item_of(*standard);
    instanced_standard.instance_buffer = instanced_item.instance_buffer;
    CHECK_FALSE(rendering_engine::alpha_tested_shadow_pipeline_for(alpha, instanced_standard).valid());
    fixture.device.destroy(instanced_item.instance_buffer);

    // The standard material casts through the shared pipeline, built
    // against its layout.
    rendering_engine::prepare_alpha_tested_shadow_pipeline(fixture.device, alpha, item_of(*standard));
    CHECK(alpha.pipeline.valid());
    CHECK(rendering_engine::alpha_tested_shadow_pipeline_for(alpha, item_of(*standard)) == alpha.pipeline);
    CHECK(fixture.device.pipeline_errors().empty());

    // GPU culling batches a caster with those of its own pipeline alone.
    const rendering_engine::cull_batch_key leaf_key = rendering_engine::shadow_batch_key(item_of(*leaf), &alpha);
    const rendering_engine::cull_batch_key standard_key =
        rendering_engine::shadow_batch_key(item_of(*standard), &alpha);
    const rendering_engine::cull_batch_key mapped_key =
        rendering_engine::shadow_batch_key(item_of(*mapped_leaf), &alpha);
    CHECK(leaf_key[0] == 2);
    CHECK(standard_key[0] == 2);
    CHECK(leaf_key != standard_key);
    CHECK(leaf_key != mapped_key);
    CHECK(rendering_engine::shadow_batch_key(item_of(*solid_leaf), &alpha)[0] == 0);

    const std::size_t before = fixture.device.pipeline_count();
    rendering_engine::destroy_alpha_tested_shadow_pipeline(fixture.device, alpha);
    CHECK(alpha.template_casters.empty());
    CHECK(fixture.device.pipeline_count() == before - 4);
}

TEST_CASE("shadow casters: a transparent material casts dithered, or coloured into a coloured target")
{
    using rendering_engine::translucent_shadow_mode;
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    library_fixture fixture;
    REQUIRE(fixture.library.register_graph(foliage_path) != nullptr);
    const shadow_layouts layouts{fixture.device};
    rendering_engine::alpha_tested_shadow_pipeline depth =
        rendering_engine::make_alpha_tested_shadow_pipeline(layouts.light, layouts.draw, {}, {}, {}, {});
    rendering_engine::alpha_tested_shadow_pipeline colored =
        rendering_engine::make_colored_shadow_pipeline(layouts.light, layouts.draw);
    CHECK(colored.colored);
    CHECK(colored.blend.op == gpu::blend_op::min);
    CHECK_FALSE(colored.depth.test_enabled);

    const auto translucent = [&fixture](const char* name, bool transparent, translucent_shadow_mode mode)
    {
        std::unique_ptr<rendering_engine::material> instance = fixture.library.create_material(name);
        REQUIRE(instance != nullptr);
        rendering_engine::material_params params = instance->params();
        params.transparent = transparent;
        params.translucent_shadow = mode;
        instance->set_params(params);
        return instance;
    };

    // Coloured glass casts dithered into a depth target, and draws its
    // transmittance into a coloured one, each through its own stages.
    std::unique_ptr<rendering_engine::material> glass = translucent("standard", true, translucent_shadow_mode::colored);
    CHECK(glass->translucent_shadow() == translucent_shadow_mode::colored);
    rendering_engine::prepare_alpha_tested_shadow_pipeline(fixture.device, depth, item_of(*glass));
    CHECK(depth.dithered_pipeline.valid());
    CHECK_FALSE(depth.pipeline.valid());
    CHECK(rendering_engine::alpha_tested_shadow_pipeline_for(depth, item_of(*glass)) == depth.dithered_pipeline);
    rendering_engine::prepare_alpha_tested_shadow_pipeline(fixture.device, colored, item_of(*glass));
    CHECK(colored.pipeline.valid());
    CHECK_FALSE(colored.dithered_pipeline.valid());
    CHECK(rendering_engine::alpha_tested_shadow_pipeline_for(colored, item_of(*glass)) == colored.pipeline);
    CHECK(fixture.device.pipeline_errors().empty());

    // A dithered caster is no coloured target's.
    std::unique_ptr<rendering_engine::material> fading =
        translucent("standard", true, translucent_shadow_mode::dithered);
    rendering_engine::prepare_alpha_tested_shadow_pipeline(fixture.device, colored, item_of(*fading));
    CHECK_FALSE(rendering_engine::alpha_tested_shadow_pipeline_for(colored, item_of(*fading)).valid());
    CHECK(rendering_engine::alpha_tested_shadow_pipeline_for(depth, item_of(*fading)) == depth.dithered_pipeline);
    CHECK(rendering_engine::shadow_batch_key(item_of(*fading), &depth)[0] == 2);

    // An opaque surface, a transparent one that asks for none, and one of
    // a template without translucent shadows cast opaque.
    for (const auto& opaque : {translucent("standard", false, translucent_shadow_mode::colored),
                               translucent("standard", true, translucent_shadow_mode::opaque),
                               translucent("basic", true, translucent_shadow_mode::colored)})
    {
        CHECK(opaque->translucent_shadow() == translucent_shadow_mode::opaque);
        rendering_engine::prepare_alpha_tested_shadow_pipeline(fixture.device, depth, item_of(*opaque));
        rendering_engine::prepare_alpha_tested_shadow_pipeline(fixture.device, colored, item_of(*opaque));
        CHECK_FALSE(rendering_engine::alpha_tested_shadow_pipeline_for(depth, item_of(*opaque)).valid());
        CHECK_FALSE(rendering_engine::alpha_tested_shadow_pipeline_for(colored, item_of(*opaque)).valid());
    }

    // A graph casts its translucent shadow through its own caster,
    // compiled for it, and an alpha-tested instance is cut out instead.
    std::unique_ptr<rendering_engine::material> leaf = translucent("foliage", true, translucent_shadow_mode::colored);
    REQUIRE(leaf->set_keyword("ALPHA_TEST", false));
    CHECK(leaf->translucent_shadow() == translucent_shadow_mode::colored);
    rendering_engine::prepare_alpha_tested_shadow_pipeline(fixture.device, depth, item_of(*leaf));
    rendering_engine::prepare_alpha_tested_shadow_pipeline(fixture.device, colored, item_of(*leaf));
    REQUIRE(depth.template_casters.size() == 1);
    REQUIRE(colored.template_casters.size() == 1);
    CHECK(depth.template_casters.front().translucent == translucent_shadow_mode::dithered);
    CHECK(colored.template_casters.front().translucent == translucent_shadow_mode::colored);
    CHECK(depth.template_casters.front().pipeline.valid());
    CHECK(colored.template_casters.front().pipeline.valid());
    CHECK(rendering_engine::alpha_tested_shadow_pipeline_for(depth, item_of(*leaf)) ==
          depth.template_casters.front().pipeline);
    CHECK(rendering_engine::alpha_tested_shadow_pipeline_for(colored, item_of(*leaf)) ==
          colored.template_casters.front().pipeline);
    std::unique_ptr<rendering_engine::material> cut = translucent("foliage", true, translucent_shadow_mode::colored);
    REQUIRE(cut->is_alpha_tested());
    CHECK(cut->translucent_shadow() == translucent_shadow_mode::opaque);
    rendering_engine::prepare_alpha_tested_shadow_pipeline(fixture.device, depth, item_of(*cut));
    REQUIRE(depth.template_casters.size() == 2);
    CHECK(depth.template_casters.back().translucent == translucent_shadow_mode::opaque);
    CHECK_FALSE(rendering_engine::alpha_tested_shadow_pipeline_for(colored, item_of(*cut)).valid());
    CHECK(fixture.device.pipeline_errors().empty());

    rendering_engine::destroy_alpha_tested_shadow_pipeline(fixture.device, colored);
    rendering_engine::destroy_alpha_tested_shadow_pipeline(fixture.device, depth);
    CHECK_FALSE(depth.dithered_pipeline.valid());
    CHECK_FALSE(colored.pipeline.valid());
}

TEST_CASE("shadow casters: the light block carries the camera's position and the clock beside the light's matrix")
{
    rendering_engine::camera_proxy camera{};
    camera.view = core::math::look_at(
        core::math::vec3{3.0f, 4.0f, 5.0f}, core::math::vec3{0.0f, 0.0f, 0.0f}, core::math::vec3{0.0f, 1.0f, 0.0f});
    rendering_engine::frame_context ctx{};
    ctx.active_camera = &camera;
    ctx.time_seconds = 12.5f;
    ctx.delta_seconds = 0.25f;
    const core::math::mat4 light = core::math::perspective(1.0f, 1.0f, 0.1f, 10.0f);

    const rendering_engine::shadow_light_block block = rendering_engine::make_shadow_light_block(light, ctx);
    CHECK(block.light_view_projection == light);
    CHECK(block.camera_position.x == doctest::Approx(3.0f));
    CHECK(block.camera_position.y == doctest::Approx(4.0f));
    CHECK(block.camera_position.z == doctest::Approx(5.0f));
    CHECK(block.camera_position.w == 1.0f);
    CHECK(block.time.x == 12.5f);
    CHECK(block.time.y == 0.25f);

    ctx.active_camera = nullptr;
    const rendering_engine::shadow_light_block no_camera = rendering_engine::make_shadow_light_block(light, ctx);
    CHECK(no_camera.camera_position.x == 0.0f);
    CHECK(no_camera.camera_position.y == 0.0f);
    CHECK(no_camera.camera_position.z == 0.0f);
    CHECK(no_camera.camera_position.w == 1.0f);
}

TEST_CASE("shadow casters: the shadow passes' pipelines bind what their shaders read of the light block")
{
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    rendering_engine::gpu::backend::null::null_device device;
    const rendering_engine::shadow_settings settings{};
    {
        const rendering_engine::shadow_pass directional{device, settings};
        const rendering_engine::local_shadow_pass local{device, settings};
        const rendering_engine::virtual_shadow_pass virtual_map{device, settings, true};
        // The single-draw, instanced and skinned pipelines of each.
        CHECK(device.pipeline_count() >= 9);
    }
    CHECK(device.pipeline_errors().empty());
}

TEST_CASE("material library: a standard material map read with a sampling of its own binds a sampler beside it")
{
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    library_fixture fixture;
    fixture.device.set_texture_anisotropy(4.0f);
    std::unique_ptr<rendering_engine::material> made = fixture.library.create_material("standard");
    auto* const standard = dynamic_cast<rendering_engine::standard_material*>(made.get());
    REQUIRE(standard != nullptr);

    const auto cached_texture = [&fixture]
    {
        auto asset = std::make_shared<rendering_engine::texture_asset>(fixture.device);
        gpu::texture_descriptor descriptor{};
        descriptor.width = 4;
        descriptor.height = 4;
        asset->texture = fixture.device.create_texture(descriptor);
        return asset;
    };
    // The sampler the material's group binds at @p binding, or none.
    const auto sampler_at = [&](uint32_t binding)
    {
        const gpu::bind_group_descriptor* group = fixture.device.find_bind_group(standard->per_material_bind_group());
        REQUIRE(group != nullptr);
        gpu::sampler found{};
        for (const gpu::binding_value& entry : group->entries)
        {
            if (entry.binding == binding && entry.kind == gpu::binding_kind::sampler)
            {
                found = entry.sampler_value;
            }
        }
        return found;
    };

    // The default sampling binds no sampler: the map reads its texture's own.
    const std::size_t samplers_before = fixture.device.sampler_count();
    standard->set_albedo_map(cached_texture(), assets::texture_sampler{});
    CHECK_FALSE(sampler_at(gpu::shader_bindings::material_albedo_map).valid());
    CHECK(fixture.device.sampler_count() == samplers_before);

    assets::texture_sampler pixelated;
    pixelated.wrap_u = assets::texture_wrap::clamp_to_edge;
    pixelated.mag_filter = assets::texture_filter::nearest;
    standard->set_albedo_map(cached_texture(), pixelated);
    const gpu::sampler albedo = sampler_at(gpu::shader_bindings::material_albedo_map);
    REQUIRE(albedo.valid());
    const gpu::sampler_descriptor* descriptor = fixture.device.find_sampler(albedo);
    REQUIRE(descriptor != nullptr);
    CHECK(*descriptor == rendering_engine::standard_material::map_sampler_descriptor(
                             pixelated, 4.0f, fixture.device.texture_lod_bias()));

    // The extension maps share the specular slot's sampler: the first
    // bound one's, here the specular map's; the others bind none of their own.
    assets::texture_sampler clamped;
    clamped.wrap_v = assets::texture_wrap::clamp_to_edge;
    standard->set_specular_map(cached_texture(), clamped);
    standard->set_specular_color_map(cached_texture(), pixelated);
    standard->set_clearcoat_map(cached_texture(), pixelated);
    standard->set_clearcoat_roughness_map(cached_texture(), pixelated);
    standard->set_clearcoat_normal_map(cached_texture(), pixelated);
    standard->set_sheen_color_map(cached_texture(), pixelated);
    standard->set_sheen_roughness_map(cached_texture(), pixelated);
    standard->set_anisotropy_map(cached_texture(), pixelated);
    const gpu::sampler specular = sampler_at(gpu::shader_bindings::material_specular_map);
    REQUIRE(specular.valid());
    CHECK(fixture.device.find_sampler(specular)->address_v == gpu::address_mode::clamp_edge);
    for (const uint32_t binding : {gpu::shader_bindings::material_specular_color_map,
                                   gpu::shader_bindings::material_clearcoat_map,
                                   gpu::shader_bindings::material_clearcoat_roughness_map,
                                   gpu::shader_bindings::material_clearcoat_normal_map,
                                   gpu::shader_bindings::material_sheen_color_map,
                                   gpu::shader_bindings::material_sheen_roughness_map,
                                   gpu::shader_bindings::material_anisotropy_map})
    {
        CHECK_FALSE(sampler_at(binding).valid());
    }

    // Without the specular maps, the clear coat map comes first: the
    // specular slot carries its sampler.
    standard->clear_specular_map();
    standard->clear_specular_color_map();
    const gpu::sampler clearcoat = sampler_at(gpu::shader_bindings::material_specular_map);
    REQUIRE(clearcoat.valid());
    CHECK(fixture.device.find_sampler(clearcoat)->mag_filter == gpu::filter_mode::nearest);

    // Binding the map again with the default, or clearing it, frees its sampler.
    standard->set_albedo_map(cached_texture());
    CHECK_FALSE(sampler_at(gpu::shader_bindings::material_albedo_map).valid());
    CHECK(fixture.device.find_sampler(albedo) == nullptr);
    standard->clear_clearcoat_map();
    standard->clear_clearcoat_roughness_map();
    standard->clear_clearcoat_normal_map();

    // Without the clear coat's maps, the sheen colour map comes first.
    assets::texture_sampler mirrored;
    mirrored.wrap_u = assets::texture_wrap::mirrored_repeat;
    standard->set_sheen_color_map(cached_texture(), mirrored);
    const gpu::sampler sheen = sampler_at(gpu::shader_bindings::material_specular_map);
    REQUIRE(sheen.valid());
    CHECK(fixture.device.find_sampler(sheen)->address_u == gpu::address_mode::mirrored_repeat);
    CHECK_FALSE(sampler_at(gpu::shader_bindings::material_sheen_color_map).valid());
    standard->clear_sheen_color_map();
    standard->clear_sheen_roughness_map();
    standard->clear_anisotropy_map();
    made.reset();
    CHECK(fixture.device.sampler_count() == samplers_before);
}

TEST_CASE("material library: a material builds its variant at the first draw that asks, once for all its maps")
{
    namespace re = rendering_engine;
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    library_fixture fixture;

    std::unique_ptr<re::material> created = fixture.library.create_material("standard");
    auto* standard = dynamic_cast<re::standard_material*>(created.get());
    REQUIRE(standard != nullptr);
    REQUIRE(standard->pipeline().valid());
    const std::size_t pipelines = fixture.device.pipeline_count();
    const uint64_t maps = re::keyword_bit(re::material_keyword::use_albedo_map) |
                          re::keyword_bit(re::material_keyword::use_normal_map) |
                          re::keyword_bit(re::material_keyword::use_orm_map);
    const assets::image pixel{1, 1, assets::color{255, 255, 255, 255}};
    standard->set_albedo_map(pixel);
    standard->set_normal_map(pixel);
    standard->set_orm_map(pixel);
    // The key follows each map at once; nothing is built until a pass asks for the pipeline.
    CHECK((standard->variant_key().keywords & maps) == maps);
    CHECK(fixture.device.pipeline_count() == pipelines);
    // Then the variant of all three maps is built once.
    CHECK(standard->pipeline().valid());
    CHECK(fixture.device.pipeline_count() == pipelines + 1);
    CHECK(standard->pipeline(/*mirrored=*/false) == standard->pipeline());
    CHECK(fixture.device.pipeline_count() == pipelines + 1);
    CHECK(fixture.device.pipeline_errors().empty());

    // A change back to a variant the template holds builds nothing new.
    standard->clear_normal_map();
    standard->set_normal_map(pixel);
    CHECK(standard->pipeline().valid());
    CHECK(fixture.device.pipeline_count() == pipelines + 1);
}

TEST_CASE("material library: a standard material hands the path tracer the slots of the maps it reads")
{
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    library_fixture fixture;
    std::unique_ptr<rendering_engine::material> made = fixture.library.create_material("standard");
    auto* const standard = dynamic_cast<rendering_engine::standard_material*>(made.get());
    REQUIRE(standard != nullptr);

    const auto cached_texture = [&fixture](bool loaded)
    {
        auto asset = std::make_shared<rendering_engine::texture_asset>(fixture.device);
        if (loaded)
        {
            gpu::texture_descriptor descriptor{};
            descriptor.width = 4;
            descriptor.height = 4;
            asset->texture = fixture.device.create_texture(descriptor);
        }
        return asset;
    };
    // A texture's slot is its id plus 100; a sampler of its own its id plus
    // 1000, else the texture's id plus 2000; the unslotted texture has none.
    const auto unslotted = cached_texture(true);
    rendering_engine::path_tracing_map_resolver resolver{};
    resolver.texture = [&unslotted](gpu::texture texture, const assets::texture_sampler&)
    {
        return texture == unslotted->texture ? rendering_engine::path_tracing_no_slot
                                             : static_cast<uint32_t>(texture.id + 100);
    };
    resolver.sampler = [](gpu::texture texture, gpu::sampler sampler, const assets::texture_sampler&)
    { return static_cast<uint32_t>(sampler.valid() ? sampler.id + 1000 : texture.id + 2000); };
    const auto slot = [](const rendering_engine::path_tracing_material_record& record,
                         rendering_engine::path_tracing_map map,
                         uint32_t which) { return record.maps[2 * static_cast<uint32_t>(map) + which]; };
    using map = rendering_engine::path_tracing_map;

    // Without a resolver, or without maps, nothing is read.
    CHECK(rendering_engine::pack_path_tracing_material(standard).maps[rendering_engine::path_tracing_map_flags] == 0);
    CHECK(rendering_engine::pack_path_tracing_material(standard, &resolver)
              .maps[rendering_engine::path_tracing_map_flags] == 0);

    const auto albedo = cached_texture(true);
    standard->set_albedo_map(albedo);
    assets::texture_sampler pixelated;
    pixelated.mag_filter = assets::texture_filter::nearest;
    const auto orm = cached_texture(true);
    standard->set_orm_map(orm, pixelated);
    standard->set_roughness_map(cached_texture(true));
    // Still loading: read as unbound.
    standard->set_emissive_map(cached_texture(false));

    const rendering_engine::path_tracing_material_record record =
        rendering_engine::pack_path_tracing_material(standard, &resolver);
    const uint32_t flags = record.maps[rendering_engine::path_tracing_map_flags];
    CHECK(flags == (rendering_engine::path_tracing_map_bit(map::albedo) |
                    rendering_engine::path_tracing_map_bit(map::metalness) | rendering_engine::path_tracing_map_orm));
    CHECK(slot(record, map::albedo, 0) == albedo->texture.id + 100);
    CHECK(slot(record, map::albedo, 1) == albedo->texture.id + 2000);
    // The packed map rides the metalness slot, with its own sampler, and
    // keeps the roughness map from being read.
    CHECK(slot(record, map::metalness, 0) == orm->texture.id + 100);
    CHECK(slot(record, map::metalness, 1) > 1000);
    CHECK(slot(record, map::metalness, 1) < 2000);
    CHECK(slot(record, map::roughness, 0) == 0);

    // A texture the tables hold no slot for is read as unbound.
    standard->clear_orm_map();
    standard->set_normal_map(unslotted);
    const rendering_engine::path_tracing_material_record without =
        rendering_engine::pack_path_tracing_material(standard, &resolver);
    CHECK((without.maps[rendering_engine::path_tracing_map_flags] &
           rendering_engine::path_tracing_map_bit(map::normal)) == 0);
    CHECK((without.maps[rendering_engine::path_tracing_map_flags] &
           rendering_engine::path_tracing_map_bit(map::roughness)) != 0);
    CHECK((without.maps[rendering_engine::path_tracing_map_flags] & rendering_engine::path_tracing_map_orm) == 0);
    standard->clear_normal_map();
}
