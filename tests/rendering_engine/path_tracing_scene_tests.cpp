// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <memory>
#include <string>
#include <vector>

#include <core/math/mat4.hpp>
#include <rendering_engine/gpu/backend/null/null_device.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>
#include <rendering_engine/lighting/path_tracing_scene.hpp>
#include <rendering_engine/mesh_proxy.hpp>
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
} // namespace

TEST_CASE("path tracing scene: instances place their triangles and share equal materials")
{
    const std::vector<assets::bvh_triangle> triangles = quad();
    re::path_tracing_material_record red{};
    red.base_color_metalness = {1.0f, 0.0f, 0.0f, 0.0f};
    re::path_tracing_material_record blue{};
    blue.base_color_metalness = {0.0f, 0.0f, 1.0f, 0.0f};
    const std::vector<re::path_tracing_instance> instances{{&triangles, &triangles, moved(0.0f), red},
                                                           {&triangles, &triangles, moved(10.0f), blue},
                                                           {&triangles, &triangles, moved(20.0f), red}};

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
    std::vector<re::path_tracing_instance> instances{{&triangles, &triangles, moved(0.0f), {}}};
    const uint64_t base = re::path_tracing_signature(instances);
    CHECK(re::path_tracing_signature(instances) == base);

    instances[0].world = moved(0.5f);
    const uint64_t placed = re::path_tracing_signature(instances);
    CHECK(placed != base);

    instances[0].material.dielectric_f0_roughness[3] = 0.9f;
    CHECK(re::path_tracing_signature(instances) != placed);

    CHECK(re::path_tracing_signature({}) != base);
}

TEST_CASE("path tracing scene: a proxy adds an instance only when it is visible, rigid and kept its triangles")
{
    rendering_engine::gpu::backend::null::null_device device;
    auto mesh = std::make_shared<re::mesh_asset>(device);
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

TEST_CASE("path tracing scene: an empty scene has no hierarchy")
{
    const re::path_tracing_scene_data scene = re::build_path_tracing_scene({});
    CHECK(scene.triangles.empty());
    CHECK(scene.nodes.empty());
    CHECK(scene.materials.empty());
}

TEST_CASE("path tracing scene: the tracer, through either traversal, and its resolve compile to SPIR-V and DXIL")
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
        CHECK_FALSE(
            gpu::compile_library_shader("passes/path_trace_resolve.hlsl", gpu::shader_stage::fragment, {}, target)
                .empty());
    }
}
