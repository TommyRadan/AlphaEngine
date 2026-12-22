// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <array>
#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <assets/mesh_data.hpp>
#include <assets/vertex.hpp>
#include <core/math/constants.hpp>
#include <core/math/mat4.hpp>
#include <rendering_engine/gpu/backend/null/null_device.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>
#include <rendering_engine/lighting/path_tracing_map_array.hpp>
#include <rendering_engine/lighting/path_tracing_scene.hpp>
#include <rendering_engine/lighting/ray_tracing_scene.hpp>
#include <rendering_engine/mesh_proxy.hpp>
#include <rendering_engine/passes/path_tracer_pass.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/resources/mesh_asset.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    namespace re = rendering_engine;
    using core::math::vec3;

    std::vector<assets::bvh_triangle> quad()
    {
        return {{vec3{0.0f, 0.0f, 0.0f}, vec3{1.0f, 0.0f, 0.0f}, vec3{1.0f, 1.0f, 0.0f}},
                {vec3{0.0f, 0.0f, 0.0f}, vec3{1.0f, 1.0f, 0.0f}, vec3{0.0f, 1.0f, 0.0f}}};
    }

    core::math::mat4 moved(float x)
    {
        return core::math::translate(vec3{x, 0.0f, 0.0f});
    }

    // A lit, indexed triangle mesh as the asset cache places one, its
    // triangles kept for the tracer when @p kept.
    std::shared_ptr<re::mesh_asset> lit_mesh(rendering_engine::gpu::backend::null::null_device& device, bool kept)
    {
        auto mesh = std::make_shared<re::mesh_asset>(device);
        mesh->vertex_buffer.id = 1;
        mesh->index_buffer.id = 2;
        mesh->vertex_count = 4;
        mesh->index_count = 6;
        mesh->format = assets::vertex_format::position_uv_normal_tangent;
        mesh->vertex_stride = assets::vertex_format_stride(mesh->format);
        if (kept)
        {
            mesh->trace_triangles = std::make_shared<const std::vector<assets::bvh_triangle>>(quad());
        }
        return mesh;
    }
} // namespace

TEST_CASE("path tracing scene: instances place their triangles and share equal materials")
{
    const std::vector<assets::bvh_triangle> triangles = quad();
    re::path_tracing_material_record red{};
    red.base_color_metalness = {1.0f, 0.0f, 0.0f, 0.0f};
    re::path_tracing_material_record blue{};
    blue.base_color_metalness = {0.0f, 0.0f, 1.0f, 0.0f};
    const std::vector<re::path_tracing_instance> instances{{&triangles, nullptr, &triangles, moved(0.0f), red},
                                                           {&triangles, nullptr, &triangles, moved(10.0f), blue},
                                                           {&triangles, nullptr, &triangles, moved(20.0f), red}};

    const re::path_tracing_scene_data scene = re::build_path_tracing_scene(instances);
    REQUIRE(scene.triangles.size() == 6);
    CHECK(scene.materials.size() == 2);
    CHECK_FALSE(scene.nodes.empty());

    // Every triangle names one of the materials, and the far copies lie
    // where their instance placed them.
    float far_x = 0.0f;
    uint32_t blue_triangles = 0;
    for (const re::path_tracing_triangle& t : scene.triangles)
    {
        const auto material = static_cast<uint32_t>(t.a[3]);
        REQUIRE(material < scene.materials.size());
        if (scene.materials[material] == blue)
        {
            ++blue_triangles;
            CHECK(t.a[0] >= 10.0f);
            CHECK(t.a[0] <= 11.0f);
        }
        far_x = std::max(far_x, std::max(t.a[0], std::max(t.b[0], t.c[0])));
    }
    CHECK(blue_triangles == 2);
    CHECK(far_x == doctest::Approx(21.0f));

    // The root covers every triangle.
    CHECK(scene.nodes.front().min[0] == doctest::Approx(0.0f));
    CHECK(scene.nodes.front().max[0] == doctest::Approx(21.0f));
}

TEST_CASE("path tracing scene: the signature follows the placement and the materials")
{
    const std::vector<assets::bvh_triangle> triangles = quad();
    std::vector<re::path_tracing_instance> instances{{&triangles, nullptr, &triangles, moved(0.0f), {}}};
    const uint64_t base = re::path_tracing_signature(instances);
    CHECK(re::path_tracing_signature(instances) == base);

    instances[0].world = moved(0.5f);
    const uint64_t placed = re::path_tracing_signature(instances);
    CHECK(placed != base);

    instances[0].material.dielectric_f0_roughness[3] = 0.9f;
    CHECK(re::path_tracing_signature(instances) != placed);

    CHECK(re::path_tracing_signature({}) != base);
}

TEST_CASE("path tracing scene: a triangle's texture coordinates come from its corners in the triangles' order")
{
    assets::mesh_data mesh;
    const std::vector<assets::vertex_position_uv_normal> vertices{
        {vec3{0.0f, 0.0f, 0.0f}, core::math::vec2{0.0f, 0.0f}, vec3{0.0f, 0.0f, 1.0f}},
        {vec3{1.0f, 0.0f, 0.0f}, core::math::vec2{1.0f, 0.0f}, vec3{0.0f, 0.0f, 1.0f}},
        {vec3{1.0f, 1.0f, 0.0f}, core::math::vec2{1.0f, 1.0f}, vec3{0.0f, 0.0f, 1.0f}},
        {vec3{0.0f, 1.0f, 0.0f}, core::math::vec2{0.0f, 1.0f}, vec3{0.0f, 0.0f, 1.0f}}};
    mesh.vertex_stride = sizeof(assets::vertex_position_uv_normal);
    mesh.vertex_bytes.resize(vertices.size() * mesh.vertex_stride);
    std::memcpy(mesh.vertex_bytes.data(), vertices.data(), mesh.vertex_bytes.size());
    // The second triangle names a vertex the mesh lacks and is left out,
    // as assets::full_level_triangles leaves it.
    mesh.indices = {0, 1, 2, 0, 2, 9, 0, 2, 3};

    const std::vector<re::path_tracing_triangle_uvs> uvs =
        re::path_tracing_triangle_uvs_of(mesh, assets::vertex_format::position_uv_normal);
    REQUIRE(uvs.size() == 2);
    CHECK(uvs[0] == re::path_tracing_triangle_uvs{0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 1.0f});
    CHECK(uvs[1] == re::path_tracing_triangle_uvs{0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f});

    // A record with no texture coordinates gives none.
    CHECK(re::path_tracing_triangle_uvs_of(mesh, assets::vertex_format::position_normal).empty());
}

TEST_CASE("path tracing scene: a triangle's tangent frame follows its texture coordinates")
{
    // u grows along +x and v along +y over twice the triangle's size.
    vec3 tangent{};
    vec3 bitangent{};
    re::path_tracing_tangent_frame(vec3{0.0f, 0.0f, 0.0f},
                                   vec3{2.0f, 0.0f, 0.0f},
                                   vec3{0.0f, 2.0f, 0.0f},
                                   {0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f},
                                   tangent,
                                   bitangent);
    CHECK(tangent.x == doctest::Approx(2.0f));
    CHECK(tangent.y == doctest::Approx(0.0f));
    CHECK(bitangent.x == doctest::Approx(0.0f));
    CHECK(bitangent.y == doctest::Approx(2.0f));

    // Mirrored coordinates turn the bitangent over.
    re::path_tracing_tangent_frame(vec3{0.0f, 0.0f, 0.0f},
                                   vec3{1.0f, 0.0f, 0.0f},
                                   vec3{0.0f, 1.0f, 0.0f},
                                   {0.0f, 1.0f, 1.0f, 1.0f, 0.0f, 0.0f},
                                   tangent,
                                   bitangent);
    CHECK(tangent.x == doctest::Approx(1.0f));
    CHECK(bitangent.y == doctest::Approx(-1.0f));

    // Coordinates that span no area give no frame.
    re::path_tracing_tangent_frame(vec3{0.0f, 0.0f, 0.0f},
                                   vec3{1.0f, 0.0f, 0.0f},
                                   vec3{0.0f, 1.0f, 0.0f},
                                   {0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f},
                                   tangent,
                                   bitangent);
    CHECK(tangent == vec3{0.0f, 0.0f, 0.0f});
    CHECK(bitangent == vec3{0.0f, 0.0f, 0.0f});
}

TEST_CASE("path tracing scene: each triangle carries its texture coordinates and its placed frame")
{
    const std::vector<assets::bvh_triangle> triangles = quad();
    const std::vector<re::path_tracing_triangle_uvs> uvs{{0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 1.0f},
                                                         {0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f}};
    // Turned a quarter about +z, so +x (where u grows) lies along +y.
    const core::math::mat4 turned = core::math::rotate(core::math::half_pi, vec3{0.0f, 0.0f, 1.0f});
    const std::vector<re::path_tracing_instance> instances{{&triangles, &uvs, &triangles, turned, {}},
                                                           {&triangles, nullptr, &uvs, moved(5.0f), {}}};

    const re::path_tracing_scene_data scene = re::build_path_tracing_scene(instances);
    REQUIRE(scene.triangles.size() == 4);
    REQUIRE(scene.texcoords.size() == 4);
    uint32_t framed = 0;
    for (std::size_t i = 0; i < scene.triangles.size(); ++i)
    {
        const re::path_tracing_texcoord& texcoord = scene.texcoords[i];
        if (scene.triangles[i].a[0] >= 4.0f)
        {
            // The copy with no texture coordinates has no frame.
            CHECK(texcoord.tangent == std::array<float, 4>{});
            continue;
        }
        ++framed;
        CHECK(texcoord.uv_ab[0] == doctest::Approx(0.0f));
        CHECK(texcoord.tangent[0] == doctest::Approx(0.0f).epsilon(1e-5));
        CHECK(texcoord.tangent[1] == doctest::Approx(1.0f));
        CHECK(texcoord.bitangent[0] == doctest::Approx(-1.0f));
    }
    CHECK(framed == 2);
}

TEST_CASE("path tracing scene: a proxy adds an instance only when it is visible, rigid and kept its triangles")
{
    rendering_engine::gpu::backend::null::null_device device;
    auto mesh = lit_mesh(device, false);
    re::mesh_proxy proxy{};
    proxy.source.mesh = mesh;
    proxy.world = moved(3.0f);
    uint32_t skipped = 0;
    re::path_tracing_instance instance{};

    // No triangles kept.
    CHECK_FALSE(re::path_tracing_instance_of(proxy, instance, skipped));
    // A tracer that walks the hardware scene takes it all the same.
    REQUIRE(re::path_tracing_instance_of(proxy, instance, skipped, false));
    CHECK(instance.triangles == nullptr);
    CHECK(instance.geometry == mesh.get());

    mesh->trace_triangles = std::make_shared<const std::vector<assets::bvh_triangle>>(quad());
    REQUIRE(re::path_tracing_instance_of(proxy, instance, skipped));
    CHECK(instance.triangles == mesh->trace_triangles.get());
    CHECK(instance.uvs == nullptr);
    mesh->trace_uvs = std::make_shared<const std::vector<re::path_tracing_triangle_uvs>>(
        std::vector<re::path_tracing_triangle_uvs>(2));
    REQUIRE(re::path_tracing_instance_of(proxy, instance, skipped));
    CHECK(instance.uvs == mesh->trace_uvs.get());
    CHECK(instance.geometry == mesh.get());
    CHECK(instance.world.m[12] == doctest::Approx(3.0f));
    // No material reads as grey diffuse.
    CHECK(instance.material.base_color_metalness[0] == doctest::Approx(0.7f));
    CHECK(skipped == 0);

    proxy.visible = false;
    CHECK_FALSE(re::path_tracing_instance_of(proxy, instance, skipped));
    proxy.visible = true;

    proxy.joints.push_back(core::math::mat4{1.0f});
    CHECK_FALSE(re::path_tracing_instance_of(proxy, instance, skipped));
    CHECK(skipped == 1);
}

TEST_CASE("path tracing scene: both traversals take the meshes the hardware scene places for the tracer")
{
    rendering_engine::gpu::backend::null::null_device device;
    const auto proxy_of = [&device](const std::function<void(re::mesh_proxy&, re::mesh_asset&)>& change)
    {
        auto mesh = lit_mesh(device, true);
        re::mesh_proxy proxy{};
        change(proxy, *mesh);
        proxy.source.mesh = mesh;
        return proxy;
    };
    const std::vector<re::mesh_proxy> proxies{
        proxy_of([](re::mesh_proxy&, re::mesh_asset&) {}),
        proxy_of([](re::mesh_proxy& p, re::mesh_asset&) { p.source.casts_shadow = false; }),
        proxy_of([](re::mesh_proxy& p, re::mesh_asset&) { p.visible = false; }),
        proxy_of([](re::mesh_proxy& p, re::mesh_asset&) { p.source.overlay = true; }),
        proxy_of([](re::mesh_proxy& p, re::mesh_asset&) { p.source.instanced = true; }),
        proxy_of([](re::mesh_proxy& p, re::mesh_asset&) { p.source.placed = false; }),
        proxy_of([](re::mesh_proxy& p, re::mesh_asset&) { p.joints.emplace_back(1.0f); }),
        proxy_of([](re::mesh_proxy&, re::mesh_asset& m) { m.morph_target_count = 2; }),
        proxy_of([](re::mesh_proxy&, re::mesh_asset& m) { m.format = assets::vertex_format::position_color; }),
        proxy_of([](re::mesh_proxy&, re::mesh_asset& m) { m.index_buffer = {}; }),
    };
    uint32_t taken = 0;
    for (std::size_t i = 0; i < proxies.size(); ++i)
    {
        CAPTURE(i);
        const re::mesh_proxy& proxy = proxies[i];
        // The hardware scene made for the tracer places what ray_traceable
        // takes with its shadowless; the software hierarchy, and the
        // hardware traversal's signature, take the same.
        const bool placed = re::ray_traceable(proxy, true);
        uint32_t skipped = 0;
        re::path_tracing_instance instance{};
        CHECK(re::path_tracing_instance_of(proxy, instance, skipped) == placed);
        CHECK(re::path_tracing_instance_of(proxy, instance, skipped, false) == placed);
        taken += placed ? 1 : 0;
    }
    // The plain mesh and the one that casts no shadow, which the other
    // effects' rays pass by.
    CHECK(taken == 2);
    CHECK(re::ray_traceable(proxies[0]));
    CHECK_FALSE(re::ray_traceable(proxies[1]));
}

TEST_CASE("path tracing scene: an empty scene has no hierarchy")
{
    const re::path_tracing_scene_data scene = re::build_path_tracing_scene({});
    CHECK(scene.triangles.empty());
    CHECK(scene.nodes.empty());
    CHECK(scene.materials.empty());
}

TEST_CASE("path tracing scene: the tracer, through either traversal with or without its maps, and its resolve compile "
          "to SPIR-V and DXIL" *
          doctest::skip(!rendering_engine::gpu::has_shader_compiler))
{
    namespace gpu = rendering_engine::gpu;
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    for (const gpu::shader_target target : {gpu::shader_target::spirv, gpu::shader_target::dxil})
    {
        CAPTURE(static_cast<int>(target));
        CHECK_FALSE(
            gpu::compile_library_shader("passes/path_trace.hlsl", gpu::shader_stage::compute, {}, target).empty());
        CHECK_FALSE(gpu::compile_library_shader(
                        "passes/path_trace.hlsl", gpu::shader_stage::compute, {{"PATH_TRACE_RAY_QUERY", "1"}}, target)
                        .empty());
        CHECK_FALSE(gpu::compile_library_shader(
                        "passes/path_trace.hlsl", gpu::shader_stage::compute, {{"PATH_TRACE_MAPS", "1"}}, target)
                        .empty());
        CHECK_FALSE(gpu::compile_library_shader("passes/path_trace.hlsl",
                                                gpu::shader_stage::compute,
                                                {{"PATH_TRACE_RAY_QUERY", "1"}, {"PATH_TRACE_MAPS", "1"}},
                                                target)
                        .empty());
        CHECK_FALSE(gpu::compile_library_shader("passes/path_trace.hlsl",
                                                gpu::shader_stage::compute,
                                                {{"PATH_TRACE_MAPS", "1"}, {"PATH_TRACE_MAP_ARRAY", "1"}},
                                                target)
                        .empty());
        CHECK_FALSE(gpu::compile_library_shader(
                        "passes/path_trace.hlsl",
                        gpu::shader_stage::compute,
                        {{"PATH_TRACE_RAY_QUERY", "1"}, {"PATH_TRACE_MAPS", "1"}, {"PATH_TRACE_MAP_ARRAY", "1"}},
                        target)
                        .empty());
        CHECK_FALSE(
            gpu::compile_library_shader(
                "passes/ray_tracing_normals.hlsl", gpu::shader_stage::compute, {{"RAY_TRACING_TEXCOORDS", "1"}}, target)
                .empty());
        CHECK_FALSE(
            gpu::compile_library_shader("passes/path_trace_resolve.hlsl", gpu::shader_stage::fragment, {}, target)
                .empty());
    }
}

TEST_CASE("path tracing scene: the map array gives each texture a layer and frees it once no map asks for it")
{
    re::path_tracing_map_layers layers{3};
    std::vector<uint32_t> dirty;
    std::vector<uint32_t> freed;

    CHECK(layers.acquire(11, 1) == 0);
    CHECK(layers.acquire(22, 1) == 1);
    // The same texture keeps its layer.
    CHECK(layers.acquire(11, 1) == 0);
    CHECK(layers.layer_count() == 2);
    CHECK(layers.key(1) == 22);
    layers.take_dirty(dirty);
    CHECK(dirty == std::vector<uint32_t>{0, 1});
    layers.take_dirty(dirty);
    CHECK(dirty.empty());

    // The first layer goes once its texture has been idle long enough, and
    // the next texture takes it.
    CHECK(layers.acquire(22, 5) == 1);
    layers.retire(5, 2, freed);
    CHECK(freed == std::vector<uint32_t>{0});
    CHECK(layers.key(0) == 0);
    CHECK(layers.acquire(33, 5) == 0);
    CHECK(layers.acquire(44, 5) == 2);
    // Every layer is taken.
    CHECK(layers.acquire(55, 5) == re::path_tracing_map_layers::no_layer);
    layers.take_dirty(dirty);
    CHECK(dirty == std::vector<uint32_t>{0, 2});

    // A new array draws every live layer again.
    layers.mark_all_dirty();
    layers.take_dirty(dirty);
    CHECK(dirty == std::vector<uint32_t>{0, 1, 2});

    // The trailing free layers are not counted.
    freed.clear();
    layers.retire(100, 2, freed);
    CHECK(freed == std::vector<uint32_t>{0, 1, 2});
    CHECK(layers.layer_count() == 0);
}

TEST_CASE("path tracing scene: the map array tells a map apart by its texture and its sampling")
{
    const rendering_engine::gpu::texture texture{42};
    const assets::texture_sampler plain;
    assets::texture_sampler pixelated;
    pixelated.mag_filter = assets::texture_filter::nearest;
    const uint64_t key = re::path_tracing_map_key(texture, plain);
    CHECK(key != 0);
    CHECK(re::path_tracing_map_key(texture, plain) == key);
    // Another filter is another layer, so the sum restarts with the record.
    CHECK(re::path_tracing_map_key(texture, pixelated) != key);
    CHECK(re::path_tracing_map_key(rendering_engine::gpu::texture{43}, plain) != key);
}

TEST_CASE("path tracing scene: a map's coordinate wraps as its sampling reads one outside the map")
{
    using assets::texture_wrap;
    CHECK(re::path_tracing_wrap_coordinate(0.25f, texture_wrap::repeat) == doctest::Approx(0.25f));
    CHECK(re::path_tracing_wrap_coordinate(1.25f, texture_wrap::repeat) == doctest::Approx(0.25f));
    CHECK(re::path_tracing_wrap_coordinate(-0.25f, texture_wrap::repeat) == doctest::Approx(0.75f));
    CHECK(re::path_tracing_wrap_coordinate(1.25f, texture_wrap::clamp_to_edge) == doctest::Approx(1.0f));
    CHECK(re::path_tracing_wrap_coordinate(-0.25f, texture_wrap::clamp_to_edge) == doctest::Approx(0.0f));
    // Every other tile mirrored: 1.25 lies a quarter into a mirrored tile.
    CHECK(re::path_tracing_wrap_coordinate(1.25f, texture_wrap::mirrored_repeat) == doctest::Approx(0.75f));
    CHECK(re::path_tracing_wrap_coordinate(2.25f, texture_wrap::mirrored_repeat) == doctest::Approx(0.25f));
    CHECK(re::path_tracing_wrap_coordinate(-0.25f, texture_wrap::mirrored_repeat) == doctest::Approx(0.25f));
}

TEST_CASE("path tracing scene: a map's wrap word holds its wrap along u and v")
{
    assets::texture_sampler sampling;
    CHECK(re::path_tracing_wrap_word(sampling) == 0);
    sampling.wrap_u = assets::texture_wrap::clamp_to_edge;
    sampling.wrap_v = assets::texture_wrap::mirrored_repeat;
    CHECK(re::path_tracing_wrap_word(sampling) == (1u | (2u << 2u)));
}

TEST_CASE("path tracing scene: without the bindless tier the tracer reads its maps from the map array")
{
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    rendering_engine::gpu::backend::null::null_device device;
    device.set_runs_compute(true);
    re::render_world world;
    re::path_tracer_pass tracer{device, world, re::path_tracer_settings{}};
    CHECK(tracer.supported());
    CHECK(tracer.reads_maps());
    CHECK(tracer.reads_map_array());
    CHECK(device.pipeline_errors().empty());
}

TEST_CASE("path tracing scene: the hardware traversal reads its maps from the map array too")
{
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    rendering_engine::gpu::backend::null::null_device device;
    device.set_runs_compute(true);
    device.set_ray_queries(true);
    re::render_world world;
    re::path_tracer_pass tracer{device, world, re::path_tracer_settings{}, true};
    CHECK(tracer.supported());
    CHECK(tracer.can_use_hardware());
    CHECK(tracer.reads_map_array());
    // Until the renderer hands it the scene, its rays walk the software hierarchy.
    CHECK_FALSE(tracer.uses_hardware());
    CHECK(device.pipeline_errors().empty());
}

TEST_CASE("path tracing scene: a mesh uploaded from mesh data keeps its triangles while the tracer asks for them")
{
    rendering_engine::gpu::backend::null::null_device device;
    assets::mesh_data mesh;
    const std::vector<assets::vertex_position_uv_normal> vertices{
        {vec3{0.0f, 0.0f, 0.0f}, core::math::vec2{0.0f, 0.0f}, vec3{0.0f, 0.0f, 1.0f}},
        {vec3{1.0f, 0.0f, 0.0f}, core::math::vec2{1.0f, 0.0f}, vec3{0.0f, 0.0f, 1.0f}},
        {vec3{1.0f, 1.0f, 0.0f}, core::math::vec2{1.0f, 1.0f}, vec3{0.0f, 0.0f, 1.0f}}};
    mesh.vertex_stride = sizeof(assets::vertex_position_uv_normal);
    mesh.vertex_bytes.resize(vertices.size() * mesh.vertex_stride);
    std::memcpy(mesh.vertex_bytes.data(), vertices.data(), mesh.vertex_bytes.size());
    mesh.indices = {0, 1, 2};
    mesh.format = assets::vertex_format::position_uv_normal;

    // As a component's private mesh, a deformed mesh or a debris piece
    // uploads it, outside the asset cache.
    REQUIRE_FALSE(re::trace_geometry_kept());
    const std::shared_ptr<re::mesh_asset> before = re::upload_mesh(device, mesh, mesh.format);
    REQUIRE(before != nullptr);
    CHECK(before->trace_triangles == nullptr);

    re::set_trace_geometry_kept(true);
    const std::shared_ptr<re::mesh_asset> kept = re::upload_mesh(device, mesh, mesh.format);
    re::set_trace_geometry_kept(false);
    REQUIRE(kept != nullptr);
    REQUIRE(kept->trace_triangles != nullptr);
    CHECK(kept->trace_triangles->size() == 1);
    REQUIRE(kept->trace_uvs != nullptr);
    CHECK((*kept->trace_uvs)[0] == re::path_tracing_triangle_uvs{0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 1.0f});

    // Geometry the hardware scene does not build keeps none either.
    re::set_trace_geometry_kept(true);
    assets::mesh_data unindexed = mesh;
    unindexed.indices.clear();
    const std::shared_ptr<re::mesh_asset> loose = re::upload_mesh(device, unindexed, unindexed.format);
    re::set_trace_geometry_kept(false);
    REQUIRE(loose != nullptr);
    CHECK(loose->trace_triangles == nullptr);
}
