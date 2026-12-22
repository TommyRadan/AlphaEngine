// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <memory>
#include <numbers>
#include <string>
#include <vector>

#include <assets/strands.hpp>
#include <core/math/aabb.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec3.hpp>
#include <core/math/vec4.hpp>
#include <rendering_engine/gpu/backend/null/null_device.hpp>
#include <rendering_engine/gpu/command_encoder.hpp>
#include <rendering_engine/hair/hair_lod.hpp>
#include <rendering_engine/hair/hair_renderer.hpp>
#include <rendering_engine/hair/hair_shading.hpp>
#include <rendering_engine/hair/hair_simulation.hpp>
#include <rendering_engine/hair/hair_simulator.hpp>
#include <rendering_engine/lighting/light_selection.hpp>
#include <rendering_engine/mesh_lod.hpp>
#include <rendering_engine/passes/frame_resources.hpp>
#include <rendering_engine/passes/pass.hpp>
#include <rendering_engine/passes/resource_store.hpp>
#include <rendering_engine/render_proxies.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/view.hpp>
#include <tests/support/material_fixture.hpp>

namespace
{
    namespace math = core::math;
    namespace re = rendering_engine;

    // The light each lobe scatters toward `to_viewer`, integrated over every light direction on the sphere
    // (a Fibonacci lattice of `samples` directions, each standing for 4π / samples of solid angle).
    re::hair_lobes integrate(const re::hair_shading_params& params,
                             const math::vec3& tangent,
                             const math::vec3& to_viewer,
                             int samples = 200000)
    {
        re::hair_lobes sum;
        const float golden = std::numbers::pi_v<float> * (3.0f - std::sqrt(5.0f));
        const float weight = 4.0f * std::numbers::pi_v<float> / static_cast<float>(samples);
        for (int i = 0; i < samples; ++i)
        {
            const float z = 1.0f - (2.0f * static_cast<float>(i) + 1.0f) / static_cast<float>(samples);
            const float r = std::sqrt(std::max(1.0f - z * z, 0.0f));
            const float phi = golden * static_cast<float>(i);
            const math::vec3 to_light{r * std::cos(phi), r * std::sin(phi), z};
            const re::hair_lobes lobes = re::hair_scattering(params, tangent, to_viewer, to_light);
            sum.r = sum.r + lobes.r * weight;
            sum.tt = sum.tt + lobes.tt * weight;
            sum.trt = sum.trt + lobes.trt * weight;
            sum.multiple = sum.multiple + lobes.multiple * weight;
        }
        return sum;
    }

    float largest(const math::vec3& v)
    {
        return std::max({v.x, v.y, v.z});
    }

    // Strands rising 0.4 m along +z from roots 5 cm apart along y, five points each.
    assets::strand_set row_of_strands(int count, int points = 5)
    {
        assets::strand_set strands;
        for (int s = 0; s < count; ++s)
        {
            std::vector<math::vec3> strand;
            for (int k = 0; k < points; ++k)
            {
                strand.push_back({0.0f,
                                  0.05f * static_cast<float>(s),
                                  0.4f * static_cast<float>(k) / static_cast<float>(points - 1)});
            }
            strands.add(strand, std::vector<float>(static_cast<std::size_t>(points), 0.001f));
        }
        return strands;
    }

    // A view of a camera at the origin with the vertical scale of a 60° field of view at 1080 pixels.
    re::lod_view view_at(float error_pixels = 1.0f)
    {
        re::lod_view view;
        view.enabled = true;
        view.eye = math::vec3{0.0f, 0.0f, 0.0f};
        view.pixels_per_unit = 1.0f / std::tan(std::numbers::pi_v<float> / 6.0f) * 540.0f;
        view.error_pixels = error_pixels;
        return view;
    }

    math::aabb box_at(float distance)
    {
        return math::aabb{math::vec3{distance - 0.1f, -0.1f, -0.1f}, math::vec3{distance + 0.1f, 0.1f, 0.1f}};
    }
} // namespace

TEST_CASE("hair shading: no lobe, nor all of them, scatters more light than reaches the fibre")
{
    const math::vec3 tangent = math::normalize(math::vec3{0.2f, 0.1f, 1.0f});
    const std::vector<math::vec3> viewers{math::vec3{1.0f, 0.0f, 0.0f},
                                          math::normalize(math::vec3{1.0f, 0.5f, 0.8f}),
                                          math::normalize(math::vec3{0.1f, -1.0f, -0.6f}),
                                          math::normalize(math::vec3{0.05f, 0.05f, 1.0f})};
    std::vector<re::hair_shading_params> looks;
    for (const float roughness : {0.15f, 0.35f, 0.8f})
    {
        for (const math::vec3& color :
             {math::vec3{1.0f, 1.0f, 1.0f}, math::vec3{0.9f, 0.7f, 0.4f}, math::vec3{0.05f, 0.03f, 0.02f}})
        {
            re::hair_shading_params look;
            look.color = color;
            look.roughness = roughness;
            looks.push_back(look);
        }
    }
    for (const re::hair_shading_params& look : looks)
    {
        for (const math::vec3& viewer : viewers)
        {
            CAPTURE(look.roughness);
            CAPTURE(look.color.x);
            CAPTURE(viewer.z);
            const re::hair_lobes energy = integrate(look, tangent, viewer);
            // The lattice's quadrature error stays well within the margin.
            constexpr float margin = 1.005f;
            CHECK(largest(energy.r) <= margin);
            CHECK(largest(energy.tt) <= margin);
            CHECK(largest(energy.trt) <= margin);
            CHECK(largest(energy.multiple) <= margin);
            CHECK(largest(energy.total()) <= margin);
            // Each lobe scatters at most its own attenuation (hair_shading.hpp), worked out here from the
            // fibre's Fresnel factor at the viewer's longitudinal angle, in every channel.
            const float sin_o = math::dot(tangent, viewer);
            const float cos_o = std::sqrt(std::max(1.0f - sin_o * sin_o, 0.0f));
            const float f0 = std::pow((re::hair_ior - 1.0f) / (re::hair_ior + 1.0f), 2.0f);
            const float fresnel = f0 + (1.0f - f0) * std::pow(1.0f - cos_o, 5.0f);
            const float share = look.multiple_scattering;
            const auto bounded = [&](const math::vec3& lobe, const math::vec3& attenuation)
            {
                CHECK(lobe.x <= attenuation.x * margin + 1e-4f);
                CHECK(lobe.y <= attenuation.y * margin + 1e-4f);
                CHECK(lobe.z <= attenuation.z * margin + 1e-4f);
            };
            const math::vec3 c = look.color;
            const math::vec3 through = c * ((1.0f - fresnel) * (1.0f - fresnel));
            const math::vec3 inside = c * c * ((1.0f - fresnel) * (1.0f - fresnel) * fresnel);
            const math::vec3 left{std::max(1.0f - fresnel - through.x - inside.x, 0.0f),
                                  std::max(1.0f - fresnel - through.y - inside.y, 0.0f),
                                  std::max(1.0f - fresnel - through.z - inside.z, 0.0f)};
            bounded(energy.r, math::vec3{fresnel, fresnel, fresnel});
            bounded(energy.tt, through * (1.0f - share));
            bounded(energy.trt, inside * (1.0f - share));
            bounded(energy.multiple, (through + inside + left) * c * share);
            // And no lobe is lost: what is scattered is at most the albedo the ambient light is lit by.
            const math::vec3 albedo = re::hair_ambient_albedo(look, sin_o);
            bounded(energy.total(), albedo);
            CHECK(energy.total().x > 0.0f);
        }
    }
}

TEST_CASE("hair shading: white fibres scatter most of the light, dark ones absorb what passes through them")
{
    const math::vec3 tangent{0.0f, 0.0f, 1.0f};
    const math::vec3 viewer{1.0f, 0.0f, 0.0f};
    re::hair_shading_params white;
    white.color = math::vec3{1.0f, 1.0f, 1.0f};
    re::hair_shading_params dark = white;
    dark.color = math::vec3{0.05f, 0.05f, 0.05f};
    const re::hair_lobes bright = integrate(white, tangent, viewer);
    const re::hair_lobes dim = integrate(dark, tangent, viewer);
    // The reflection off the cuticle does not depend on the colour; the light through the fibre does.
    for (int channel = 0; channel < 3; ++channel)
    {
        CAPTURE(channel);
        const auto at = [&](const math::vec3& v) { return channel == 0 ? v.x : channel == 1 ? v.y : v.z; };
        CHECK(at(bright.r) == doctest::Approx(at(dim.r)).epsilon(1e-4));
        CHECK(at(dim.tt) < 0.1f * at(bright.tt));
        CHECK(at(bright.total()) > 0.5f);
        CHECK(at(dim.total()) < 0.25f * at(bright.total()));
    }
    // The albedo the ambient light sees: every lobe's share for white fibres.
    const math::vec3 albedo = re::hair_ambient_albedo(white, 0.0f);
    CHECK(albedo.x == doctest::Approx(1.0f).epsilon(1e-3));
    CHECK(albedo.y == doctest::Approx(1.0f).epsilon(1e-3));
    CHECK(albedo.z == doctest::Approx(1.0f).epsilon(1e-3));
}

TEST_CASE("hair shading: the reflection peaks at the mirror direction about the fibre, shifted by the cuticle")
{
    re::hair_shading_params look;
    look.roughness = 0.2f;
    look.cuticle_tilt = 0.0f;
    look.color = math::vec3{0.0f, 0.0f, 0.0f};
    look.multiple_scattering = 0.0f;
    const math::vec3 tangent{0.0f, 0.0f, 1.0f};
    const math::vec3 viewer = math::normalize(math::vec3{1.0f, 0.0f, 0.5f});
    // The longitudinal mirror of the viewer: the same azimuth, the opposite angle along the fibre.
    const math::vec3 mirror = math::normalize(math::vec3{1.0f, 0.0f, -0.5f});
    const float at_mirror = re::hair_scattering(look, tangent, viewer, mirror).r.x;
    const float off_mirror =
        re::hair_scattering(look, tangent, viewer, math::normalize(math::vec3{1.0f, 0.0f, 0.5f})).r.x;
    CHECK(at_mirror > 4.0f * off_mirror);
    look.cuticle_tilt = 0.1f;
    CHECK(re::hair_scattering(look, tangent, viewer, mirror).r.x < at_mirror);
}

TEST_CASE("hair lod: a hair draws its strands near and cards far, keeping its level within the hysteresis")
{
    const float card_error = 0.01f;
    const re::lod_view view = view_at();
    // The cards' error covers 1 pixel at about 9.4 m (0.01 * 935 / d), less the box's reach.
    CHECK(re::select_hair_level(box_at(2.0f), card_error, view, re::hair_level::strands) == re::hair_level::strands);
    CHECK(re::select_hair_level(box_at(30.0f), card_error, view, re::hair_level::strands) == re::hair_level::cards);
    // Just inside the threshold a hair at cards stays at cards; one at strands turns only past the hysteresis.
    CHECK(re::select_hair_level(box_at(10.0f), card_error, view, re::hair_level::cards) == re::hair_level::cards);
    CHECK(re::select_hair_level(box_at(10.0f), card_error, view, re::hair_level::strands) == re::hair_level::strands);
    CHECK(re::select_hair_level(box_at(5.0f), card_error, view, re::hair_level::cards) == re::hair_level::strands);
    // A smaller error turns it to cards nearer; none, or no view, keeps the strands.
    CHECK(re::select_hair_level(box_at(5.0f), 0.002f, view, re::hair_level::strands) == re::hair_level::cards);
    CHECK(re::select_hair_level(box_at(500.0f), 0.0f, view, re::hair_level::strands) == re::hair_level::strands);
    CHECK(re::select_hair_level(box_at(500.0f), card_error, re::lod_view{}, re::hair_level::cards) ==
          re::hair_level::strands);
    // The camera inside the box draws the strands.
    CHECK(re::select_hair_level(box_at(0.0f), card_error, view, re::hair_level::cards) == re::hair_level::strands);
}

TEST_CASE("hair lod: the guides' spacing and the box every strand stays inside")
{
    const assets::strand_asset strands = assets::make_strand_asset(row_of_strands(8), 4);
    CHECK(re::hair_guide_spacing(strands) > 0.049f);

    re::hair_proxy proxy;
    proxy.strands = std::make_shared<const assets::strand_asset>(strands);
    proxy.frames.assign(strands.guides.count(), math::translate(math::vec3{1.0f, 2.0f, 3.0f}));
    const math::aabb bounds = re::hair_bounds(proxy);
    // A strand 0.4 m long can swing anywhere within its length of its root.
    for (const math::vec3& point : strands.render.points)
    {
        CHECK(bounds.contains(point + math::vec3{1.0f, 2.0f, 3.0f}));
        CHECK(bounds.contains(math::vec3{1.0f, 2.0f, 3.0f} + math::vec3{point.x, point.y, -point.z}));
    }
    re::hair_proxy empty;
    CHECK(re::hair_bounds(empty).min.x > re::hair_bounds(empty).max.x);
}

TEST_CASE("hair drawing: each point carries its radius, its share of its strand and whether it ends it")
{
    const assets::strand_asset strands = assets::make_strand_asset(row_of_strands(3, 4), 2);
    const std::vector<math::vec4> info = re::pack_hair_point_info(strands, false);
    REQUIRE(info.size() == 12);
    for (std::size_t p = 0; p < info.size(); ++p)
    {
        CHECK(info[p].x == doctest::Approx(0.001f));
        CHECK(info[p].y == doctest::Approx(static_cast<float>(p % 4) / 3.0f));
        CHECK(info[p].z == (p % 4 == 3 ? 1.0f : 0.0f));
        CHECK(info[p].w >= 0.0f);
        CHECK(info[p].w < 1.0f);
    }
    // A strand's points share its hash.
    CHECK(info[0].w == info[3].w);
    // The cards over the guides are their share of the guides' spacing wide.
    const std::vector<math::vec4> cards = re::pack_hair_point_info(strands, true);
    REQUIRE(cards.size() == strands.guides.points.size());
    CHECK(cards[0].x == doctest::Approx(0.5f * re::hair_card_width * re::hair_guide_spacing(strands)));
}

TEST_CASE("hair drawing: a card covers the share of its width the strands it stands for would")
{
    // Three strands 2 mm across over two guides 10 cm apart: 6 mm of strands to two cards of 7 cm.
    const assets::strand_asset strands = assets::make_strand_asset(row_of_strands(3, 4), 2);
    const float spacing = re::hair_guide_spacing(strands);
    REQUIRE(spacing == doctest::Approx(0.1f));
    const float expected = 3.0f * 0.002f / (2.0f * re::hair_card_width * spacing);
    CHECK(re::hair_card_coverage(strands, 1.0f) == doctest::Approx(expected));
    // Wider strands cover more of it, up to all of it.
    CHECK(re::hair_card_coverage(strands, 2.0f) == doctest::Approx(2.0f * expected));
    CHECK(re::hair_card_coverage(strands, 1000.0f) == 1.0f);
}

TEST_CASE("hair drawing: the opacity map's box holds the hair, its front toward the light")
{
    const math::aabb bounds{math::vec3{-0.2f, 1.0f, 0.5f}, math::vec3{0.3f, 1.4f, 1.1f}};
    float depth_range = 0.0f;
    float pixels_per_unit = 0.0f;
    const math::vec3 direction = math::normalize(math::vec3{0.3f, -0.4f, -1.0f});
    const math::mat4 view_projection =
        re::hair_opacity_view_projection(bounds, direction, depth_range, pixels_per_unit);
    CHECK(depth_range > 0.0f);
    CHECK(pixels_per_unit > 0.0f);
    float nearest = 2.0f;
    math::vec3 nearest_corner{};
    for (int corner = 0; corner < 8; ++corner)
    {
        const math::vec3 point{(corner & 1) != 0 ? bounds.max.x : bounds.min.x,
                               (corner & 2) != 0 ? bounds.max.y : bounds.min.y,
                               (corner & 4) != 0 ? bounds.max.z : bounds.min.z};
        const math::vec4 clip = view_projection * math::vec4{point.x, point.y, point.z, 1.0f};
        const math::vec3 ndc{clip.x / clip.w, clip.y / clip.w, clip.z / clip.w};
        CHECK(std::fabs(ndc.x) <= 1.0f + 1e-4f);
        CHECK(std::fabs(ndc.y) <= 1.0f + 1e-4f);
        CHECK(ndc.z >= 0.0f);
        CHECK(ndc.z <= 1.0f);
        if (ndc.z < nearest)
        {
            nearest = ndc.z;
            nearest_corner = point;
        }
    }
    // The corner nearest the map's front is the one furthest toward the light.
    float most = -1e9f;
    for (int corner = 0; corner < 8; ++corner)
    {
        const math::vec3 point{(corner & 1) != 0 ? bounds.max.x : bounds.min.x,
                               (corner & 2) != 0 ? bounds.max.y : bounds.min.y,
                               (corner & 4) != 0 ? bounds.max.z : bounds.min.z};
        most = std::max(most, math::dot(point, -direction));
    }
    CHECK(math::dot(nearest_corner, -direction) == doctest::Approx(most));
}

TEST_CASE("hair drawing: the pipelines are made against their layouts; without the simulation the hair draws cards")
{
    re::gpu::backend::null::null_device device;
    const tests::material_layouts layouts{device};
    re::hair_renderer renderer{device, layouts.scene_frame_layout(), 1024};
    for (const std::string& error : device.pipeline_errors())
    {
        FAIL_CHECK(error);
    }
    REQUIRE(renderer.supported());

    re::render_world world;
    re::hair_proxy proxy;
    proxy.strands = std::make_shared<const assets::strand_asset>(assets::make_strand_asset(row_of_strands(6), 3));
    proxy.frames.assign(3, math::mat4{});
    const re::hair_proxy_handle handle = world.create_hair(proxy);

    renderer.update(world, nullptr);
    REQUIRE(renderer.drawn() == 1);
    CHECK(renderer.level(0) == re::hair_level::cards);

    // With the simulation, the hair draws the strands it stepped.
    device.set_runs_compute(true);
    re::hair_simulator simulator{device};
    REQUIRE(simulator.supported());
    auto encoder = device.create_command_encoder();
    simulator.update(world, *encoder);
    device.submit(std::move(encoder));
    re::hair_renderer stepped{device, layouts.scene_frame_layout(), 1024};
    stepped.update(world, &simulator);
    REQUIRE(stepped.drawn() == 1);
    CHECK(stepped.level(0) == re::hair_level::strands);

    // A hair that is not drawn is not gathered (its buffers' release is checked through its opacity map below).
    world.hair(handle)->enabled = false;
    renderer.update(world, nullptr);
    CHECK(renderer.drawn() == 0);
}

TEST_CASE("hair drawing: strands without radii are drawn at a hair's width, and one guide's cards have a width")
{
    assets::strand_set bare;
    for (int s = 0; s < 4; ++s)
    {
        bare.add(std::vector<math::vec3>{math::vec3{0.0f, 0.03f * static_cast<float>(s), 0.0f},
                                         math::vec3{0.0f, 0.03f * static_cast<float>(s), 0.2f}});
    }
    const assets::strand_asset strands = assets::make_strand_asset(bare, 1);
    REQUIRE(strands.render.radii.empty());
    for (const math::vec4& point : re::pack_hair_point_info(strands, false))
    {
        CHECK(point.x == re::hair_default_radius);
    }
    // One guide has no spacing of its own: its cards span the roots it stands for.
    CHECK(re::hair_card_spacing(strands) == doctest::Approx(0.09f));
    for (const math::vec4& point : re::pack_hair_point_info(strands, true))
    {
        CHECK(point.x == doctest::Approx(0.5f * re::hair_card_width * 0.09f));
    }
    CHECK(re::hair_card_coverage(strands, 1.0f) > 0.0f);
    CHECK(re::hair_card_coverage(strands, 1.0f) < 1.0f);
}

TEST_CASE("hair drawing: an empty strand adds no root to the spread one guide's cards span")
{
    assets::strand_asset strands;
    // A strand, an empty one between, another 9 cm away and an empty one at the end of the points.
    strands.render.points = {math::vec3{0.0f, 0.0f, 0.0f},
                             math::vec3{0.0f, 0.0f, 0.2f},
                             math::vec3{0.0f, 0.09f, 0.0f},
                             math::vec3{0.0f, 0.09f, 0.2f}};
    strands.render.offsets = {0, 2, 2, 4, 4};
    CHECK(re::hair_card_spacing(strands) == doctest::Approx(0.09f));
    // Strands that are all empty span nothing: the cards take the least spacing.
    strands.render.points.clear();
    strands.render.offsets = {0, 0, 0};
    CHECK(re::hair_card_spacing(strands) == re::hair_min_card_spacing);
}

TEST_CASE("hair drawing: a view draws a hair, its opacity map once a frame and its depth into each cascade")
{
    re::gpu::backend::null::null_device device;
    // A device that records, so the views' and the shadow's encoders exist.
    device.set_runs_compute(true);
    const tests::material_layouts layouts{device};
    re::hair_renderer renderer{device, layouts.scene_frame_layout(), 1024};
    REQUIRE(renderer.supported());

    re::render_world world;
    re::hair_proxy proxy;
    // Strands without radii are drawn too.
    assets::strand_set bare;
    for (int s = 0; s < 6; ++s)
    {
        bare.add(std::vector<math::vec3>{math::vec3{0.0f, 0.05f * static_cast<float>(s), 0.0f},
                                         math::vec3{0.0f, 0.05f * static_cast<float>(s), 0.3f}});
    }
    proxy.strands = std::make_shared<const assets::strand_asset>(assets::make_strand_asset(bare, 3));
    proxy.frames.assign(3, math::translate(math::vec3{3.0f, 0.0f, 0.0f}));
    const re::hair_proxy_handle handle = world.create_hair(proxy);
    renderer.update(world, nullptr);
    REQUIRE(renderer.drawn() == 1);

    re::camera_proxy camera;
    camera.projection = math::perspective_reversed(1.0f, 16.0f / 9.0f, 0.1f, 100.0f);
    re::light_proxy sun;
    sun.direction = math::normalize(math::vec3{0.2f, 0.1f, -1.0f});
    re::view_lights lights;
    lights.directional.push_back(&sun);
    lights.directional_shadow_caster = 0;
    re::resource_store store;
    store.publish(re::frame_resources::scene_view, re::scene_view_data{});
    re::gpu::render_target_descriptor target{};
    target.width = 64;
    target.height = 64;
    target.color.push_back({re::gpu::texture_format::rgba16_float});
    store.publish(re::frame_resources::scene_color, re::color_target{device.create_render_target(target), {}});

    re::frame_context ctx{};
    ctx.active_camera = &camera;
    ctx.selected_lights = &lights;
    ctx.resources = &store;
    ctx.viewport_width = 64;
    ctx.viewport_height = 64;
    ctx.frame_index = 7;

    const std::size_t textures = device.texture_count();
    REQUIRE(renderer.prepare_view(ctx));
    // The hair's opacity map: its front depth and its layers, which the view draws.
    CHECK(device.texture_count() == textures + 2);
    CHECK(renderer.opacity_draw_count() == 1);
    auto encoder = device.create_command_encoder();
    renderer.record_view(*encoder);
    // A second view of the frame reads the map the first drew; the next frame's first view draws it again.
    REQUIRE(renderer.prepare_view(ctx));
    CHECK(renderer.opacity_draw_count() == 0);
    renderer.record_view(*encoder);
    ctx.frame_index = 8;
    REQUIRE(renderer.prepare_view(ctx));
    CHECK(renderer.opacity_draw_count() == 1);
    renderer.record_view(*encoder);
    device.submit(std::move(encoder));
    CHECK(device.texture_count() == textures + 2);

    // Its depth goes into each active cascade of the directional shadow.
    re::directional_shadow_data shadow;
    re::gpu::texture_descriptor map{};
    map.dimension = re::gpu::texture_dimension::d2_array;
    map.format = re::gpu::texture_format::depth32_float;
    map.width = 1024;
    map.height = 1024;
    map.array_layers = 2;
    map.usage = re::gpu::texture_usage_default | re::gpu::texture_usage_render_attachment;
    shadow.map = device.create_texture(map);
    shadow.active = true;
    shadow.cascade_count = 2;
    shadow.light_index = 0;
    renderer.prepare_shadow(ctx, shadow);
    CHECK(renderer.shadow_draw_count() == 2);
    encoder = device.create_command_encoder();
    renderer.record_shadow(*encoder);
    device.submit(std::move(encoder));
    // A hair that casts none is left out of them.
    world.hair(handle)->appearance.casts_shadows = false;
    renderer.update(world, nullptr);
    renderer.prepare_shadow(ctx, shadow);
    CHECK(renderer.shadow_draw_count() == 0);

    // A hair that is no longer drawn lets go of its opacity map.
    world.hair(handle)->enabled = false;
    renderer.update(world, nullptr);
    CHECK(renderer.drawn() == 0);
    CHECK(device.texture_count() == textures + 1);
    device.destroy(shadow.map);
}

TEST_CASE("hair drawing: the cascades take the view's level, which a probe's capture view leaves as it is")
{
    re::gpu::backend::null::null_device device;
    device.set_runs_compute(true);
    const tests::material_layouts layouts{device};
    re::hair_renderer renderer{device, layouts.scene_frame_layout(), 1024};
    REQUIRE(renderer.supported());

    re::render_world world;
    re::hair_proxy proxy;
    assets::strand_set bare;
    for (int s = 0; s < 6; ++s)
    {
        bare.add(std::vector<math::vec3>{math::vec3{0.0f, 0.05f * static_cast<float>(s), 0.0f},
                                         math::vec3{0.0f, 0.05f * static_cast<float>(s), 0.3f}});
    }
    proxy.strands = std::make_shared<const assets::strand_asset>(assets::make_strand_asset(bare, 3));
    proxy.frames.assign(3, math::translate(math::vec3{3.0f, 0.0f, 0.0f}));
    // Cards whose error is too small to see: the view draws them.
    proxy.appearance.card_error = 1.0e-6f;
    const re::hair_proxy_handle handle = world.create_hair(proxy);
    // The simulation's strands, which the hair draws near.
    re::hair_simulator simulator{device};
    REQUIRE(simulator.supported());
    auto encoder = device.create_command_encoder();
    simulator.update(world, *encoder);
    device.submit(std::move(encoder));
    renderer.update(world, &simulator);
    REQUIRE(renderer.drawn() == 1);
    REQUIRE(renderer.level(0) == re::hair_level::strands);

    re::camera_proxy camera;
    camera.projection = math::perspective_reversed(1.0f, 16.0f / 9.0f, 0.1f, 100.0f);
    re::light_proxy sun;
    sun.direction = math::normalize(math::vec3{0.2f, 0.1f, -1.0f});
    re::view_lights lights;
    lights.directional.push_back(&sun);
    lights.directional_shadow_caster = 0;
    re::frame_context ctx{};
    ctx.active_camera = &camera;
    ctx.selected_lights = &lights;
    ctx.viewport_width = 64;
    ctx.viewport_height = 64;

    re::directional_shadow_data shadow;
    re::gpu::texture_descriptor map{};
    map.dimension = re::gpu::texture_dimension::d2_array;
    map.format = re::gpu::texture_format::depth32_float;
    map.width = 1024;
    map.height = 1024;
    map.array_layers = 1;
    map.usage = re::gpu::texture_usage_default | re::gpu::texture_usage_render_attachment;
    shadow.map = device.create_texture(map);
    shadow.active = true;
    shadow.cascade_count = 1;
    shadow.light_index = 0;

    // The shadow stage runs before the view's scene draw and casts the level that draw picks.
    renderer.prepare_shadow(ctx, shadow);
    CHECK(renderer.level(0) == re::hair_level::cards);
    CHECK(renderer.shadow_draw_count() == 1);

    // Cards whose error covers the screen: a probe's capture view keeps the level, the next view picks the strands.
    world.hair(handle)->appearance.card_error = 1000.0f;
    re::view capture;
    capture.capture = true;
    ctx.current_view = &capture;
    renderer.prepare_shadow(ctx, shadow);
    CHECK(renderer.level(0) == re::hair_level::cards);
    re::view drawn_view;
    ctx.current_view = &drawn_view;
    renderer.prepare_shadow(ctx, shadow);
    CHECK(renderer.level(0) == re::hair_level::strands);

    world.hair(handle)->enabled = false;
    renderer.update(world, &simulator);
    device.destroy(shadow.map);
}

TEST_CASE("hair drawing: a hair of no guide is not drawn")
{
    re::gpu::backend::null::null_device device;
    const tests::material_layouts layouts{device};
    re::hair_renderer renderer{device, layouts.scene_frame_layout(), 1024};
    re::render_world world;
    re::hair_proxy proxy;
    proxy.strands = std::make_shared<const assets::strand_asset>();
    world.create_hair(proxy);
    renderer.update(world, nullptr);
    CHECK(renderer.drawn() == 0);
}
