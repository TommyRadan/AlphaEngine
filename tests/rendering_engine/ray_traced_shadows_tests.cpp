// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>

#include <assets/vertex.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec3.hpp>
#include <rendering_engine/gpu/backend/null/null_device.hpp>
#include <rendering_engine/lighting/ray_tracing_scene.hpp>
#include <rendering_engine/mesh_proxy.hpp>
#include <rendering_engine/passes/ray_traced_shadow_pass.hpp>
#include <rendering_engine/resources/mesh_asset.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    namespace re = rendering_engine;

    // A lit, indexed triangle mesh as the asset cache places one.
    std::shared_ptr<re::mesh_asset> lit_mesh(rendering_engine::gpu::backend::null::null_device& device)
    {
        auto mesh = std::make_shared<re::mesh_asset>(device);
        mesh->vertex_buffer.id = 1;
        mesh->index_buffer.id = 2;
        mesh->vertex_count = 4;
        mesh->index_count = 6;
        mesh->format = assets::vertex_format::position_uv_normal_tangent;
        mesh->vertex_stride = assets::vertex_format_stride(mesh->format);
        return mesh;
    }

    re::mesh_proxy placed(std::shared_ptr<const re::mesh_asset> mesh)
    {
        re::mesh_proxy proxy{};
        proxy.source.mesh = std::move(mesh);
        return proxy;
    }
} // namespace

TEST_CASE("ray-traced shadows: a placed, shadow-casting lit mesh is ray traceable")
{
    rendering_engine::gpu::backend::null::null_device device;
    const auto mesh = lit_mesh(device);
    CHECK(re::ray_traceable(placed(mesh)));
}

TEST_CASE("ray-traced shadows: what a ray cannot see as built is left out")
{
    rendering_engine::gpu::backend::null::null_device device;
    const auto mesh = lit_mesh(device);

    re::mesh_proxy hidden = placed(mesh);
    hidden.visible = false;
    CHECK_FALSE(re::ray_traceable(hidden));

    re::mesh_proxy no_shadow = placed(mesh);
    no_shadow.source.casts_shadow = false;
    CHECK_FALSE(re::ray_traceable(no_shadow));
    // The path tracer's scene places it, masked from the others' rays.
    CHECK(re::ray_traceable(no_shadow, true));

    re::mesh_proxy overlay = placed(mesh);
    overlay.source.overlay = true;
    CHECK_FALSE(re::ray_traceable(overlay));

    re::mesh_proxy instanced = placed(mesh);
    instanced.source.instanced = true;
    CHECK_FALSE(re::ray_traceable(instanced));

    re::mesh_proxy unplaced = placed(mesh);
    unplaced.source.placed = false;
    CHECK_FALSE(re::ray_traceable(unplaced));

    re::mesh_proxy skinned = placed(mesh);
    skinned.joints.emplace_back();
    CHECK_FALSE(re::ray_traceable(skinned));

    CHECK_FALSE(re::ray_traceable(placed(nullptr)));

    auto lines = lit_mesh(device);
    lines->format = assets::vertex_format::position_color;
    CHECK_FALSE(re::ray_traceable(placed(lines)));

    auto skin = lit_mesh(device);
    skin->format = assets::vertex_format::position_uv_normal_tangent_skin;
    CHECK_FALSE(re::ray_traceable(placed(skin)));

    auto unindexed = lit_mesh(device);
    unindexed->index_buffer = {};
    CHECK_FALSE(re::ray_traceable(placed(unindexed)));

    auto morphed = lit_mesh(device);
    morphed->morph_target_count = 2;
    CHECK_FALSE(re::ray_traceable(placed(morphed)));
}

TEST_CASE("ray-traced shadows: a geometry's structure goes once no ray has seen it for its lifetime")
{
    CHECK_FALSE(re::ray_tracing_geometry_stale(10, 10));
    CHECK_FALSE(re::ray_tracing_geometry_stale(10, 10 + re::ray_tracing_geometry_lifetime));
    CHECK(re::ray_tracing_geometry_stale(10, 11 + re::ray_tracing_geometry_lifetime));
    // A frame counter behind the last use never releases it.
    CHECK_FALSE(re::ray_tracing_geometry_stale(10, 5));
}

TEST_CASE("ray-traced shadows: the top-level capacity is a power of two with a floor")
{
    CHECK(re::ray_tracing_instance_capacity(0) == re::ray_tracing_min_instance_capacity);
    CHECK(re::ray_tracing_instance_capacity(1) == re::ray_tracing_min_instance_capacity);
    CHECK(re::ray_tracing_instance_capacity(64) == 64);
    CHECK(re::ray_tracing_instance_capacity(65) == 128);
    CHECK(re::ray_tracing_instance_capacity(1000) == 1024);
}

TEST_CASE("ray-traced shadows: the parameter block holds the matrices, the way to the light and the ray")
{
    core::math::mat4 inverse_projection{2.0f};
    core::math::mat4 view_to_world{3.0f};
    // A light travelling straight down: the way to it is straight up.
    const auto params =
        re::pack_ray_traced_shadow_params(inverse_projection, view_to_world, core::math::vec3{0.0f, -4.0f, 0.0f}, 2);
    CHECK(params[0] == 2.0f);
    CHECK(params[15] == 2.0f);
    CHECK(params[16] == 3.0f);
    CHECK(params[31] == 3.0f);
    CHECK(params[32] == doctest::Approx(0.0f));
    CHECK(params[33] == doctest::Approx(1.0f));
    CHECK(params[34] == doctest::Approx(0.0f));
    CHECK(params[35] == 2.0f);
    CHECK(params[36] == re::ray_traced_shadow_normal_offset);
    CHECK(params[37] == re::ray_traced_shadow_min_offset);
    CHECK(params[38] == re::ray_traced_shadow_ray_length);
}

TEST_CASE("ray-traced shadows: without ray queries the scene makes no structure and the pass never runs")
{
    rendering_engine::gpu::backend::null::null_device device;
    REQUIRE_FALSE(device.features().ray_query);
    re::ray_traced_shadow_pass pass{device};
    re::ray_tracing_scene scene{device};
    CHECK_FALSE(scene.top_level().valid());
    CHECK(scene.instance_count() == 0);
}

TEST_CASE("ray-traced shadows: a shadow caster carries both instance masks, any other mesh the path tracer's alone")
{
    rendering_engine::gpu::backend::null::null_device device;
    const auto mesh = lit_mesh(device);
    re::mesh_proxy caster = placed(mesh);
    CHECK(re::ray_tracing_instance_mask(caster) == (re::ray_tracing_casters_mask | re::ray_tracing_every_mask));
    re::mesh_proxy shadowless = placed(mesh);
    shadowless.source.casts_shadow = false;
    CHECK(re::ray_tracing_instance_mask(shadowless) == re::ray_tracing_every_mask);
    // The effects that trace the casters' bit never meet the second.
    CHECK((re::ray_tracing_instance_mask(shadowless) & re::ray_tracing_casters_mask) == 0);
}

TEST_CASE("ray-traced shadows: the shaders' instance masks are the ones the scene places instances under")
{
    const std::string header =
        tests::read_file(std::filesystem::path{ALPHAENGINE_SOURCE_DIR} / "shaders/include/ray_tracing_masks.hlsli");
    REQUIRE_FALSE(header.empty());
    // The value a #define gives @p name, read as an integer.
    const auto defined = [&header](const std::string& name) -> long
    {
        const std::string marker = "#define " + name + " ";
        const std::size_t at = header.find(marker);
        REQUIRE(at != std::string::npos);
        return std::strtol(header.c_str() + at + marker.size(), nullptr, 0);
    };
    CHECK(defined("RAY_TRACING_CASTERS") == re::ray_tracing_casters_mask);
    CHECK(defined("RAY_TRACING_EVERY") == re::ray_tracing_every_mask);
}
