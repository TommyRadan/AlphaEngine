// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <assets/mesh_generators.hpp>
#include <assets/surface_cards.hpp>
#include <assets/vertex.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec4.hpp>
#include <rendering_engine/gpu/backend/null/null_device.hpp>
#include <rendering_engine/lighting/surface_cache.hpp>
#include <rendering_engine/lighting/surface_cache_lighting.hpp>
#include <rendering_engine/lighting/surface_cache_plan.hpp>
#include <rendering_engine/material_library.hpp>
#include <rendering_engine/materials/material.hpp>
#include <rendering_engine/mesh_proxy.hpp>
#include <rendering_engine/passes/post/surface_cache_debug_pass.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/resources/mesh_asset.hpp>
#include <tests/support/material_fixture.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    namespace math = core::math;
    namespace re = rendering_engine;

    std::vector<assets::surface_card> cards_of(uint32_t count, uint32_t width, uint32_t height)
    {
        std::vector<assets::surface_card> cards(count);
        for (uint32_t i = 0; i < count; ++i)
        {
            cards[i].face = i % assets::surface_card_faces;
            cards[i].max = math::vec3{1.0f, 1.0f, 1.0f};
            cards[i].width = width;
            cards[i].height = height;
            cards[i].coverage = 1.0f;
        }
        return cards;
    }

    math::vec4 clip_of(const math::mat4& m, const math::vec3& p)
    {
        return m * math::vec4{p, 1.0f};
    }
} // namespace

TEST_CASE("surface cache plan: each card takes a tile, and a budget of cards is captured a frame")
{
    re::surface_cache_plan plan;
    plan.configure(256, 4, 4);
    const std::vector<assets::surface_card> cards = cards_of(6, 16, 8);
    const std::vector<re::surface_cache_instance> instances = {{1, 7, cards, 1.0f}};

    plan.update(instances);
    REQUIRE(plan.captures().size() == 4);
    CHECK(plan.captures()[0].card == 0);
    CHECK(plan.captures()[3].card == 3);
    REQUIRE(plan.tiles(1).size() == 6);
    // A card takes the power of two over its longer side.
    CHECK(plan.tiles(1)[0].size == 16);
    CHECK(plan.counts().cards == 6);
    CHECK(plan.counts().pending == 2);
    CHECK(plan.counts().texels == 6u * 16u * 16u);

    // The rest the next frame, then nothing; the tiles stay.
    plan.update(instances);
    REQUIRE(plan.captures().size() == 2);
    CHECK(plan.captures()[0].card == 4);
    plan.update(instances);
    CHECK(plan.captures().empty());
    CHECK(plan.counts().pending == 0);
    CHECK(plan.tiles(1)[5] == plan.tiles(1)[5]);
}

TEST_CASE("surface cache plan: the nearest instance is captured first, a new revision again, and one that goes frees "
          "its tiles")
{
    re::surface_cache_plan plan;
    plan.configure(256, 4, 1);
    const std::vector<assets::surface_card> cards = cards_of(1, 32, 32);
    std::vector<re::surface_cache_instance> instances = {{1, 0, cards, 9.0f}, {2, 0, cards, 2.0f}};
    plan.update(instances);
    REQUIRE(plan.captures().size() == 1);
    CHECK(plan.captures()[0].key == 2);
    plan.update(instances);
    REQUIRE(plan.captures().size() == 1);
    CHECK(plan.captures()[0].key == 1);
    plan.update(instances);
    CHECK(plan.captures().empty());

    // A new mesh or material: captured again.
    instances[0].revision = 5;
    plan.update(instances);
    REQUIRE(plan.captures().size() == 1);
    CHECK(plan.captures()[0].key == 1);

    // Gone: its tile is free again.
    plan.update(std::span<const re::surface_cache_instance>{instances.data() + 1, 1});
    CHECK(plan.tiles(1).empty());
    CHECK(plan.counts().instances == 1);
    CHECK(plan.counts().texels == 32u * 32u);
}

TEST_CASE("surface cache plan: an instance the atlas has no room for keeps nothing and is counted")
{
    re::surface_cache_plan plan;
    plan.configure(64, 4, 16);
    const std::vector<assets::surface_card> big = cards_of(6, 32, 32);
    const std::vector<assets::surface_card> small = cards_of(2, 8, 8);
    const std::vector<re::surface_cache_instance> instances = {{1, 0, big, 1.0f}, {2, 0, small, 2.0f}};
    plan.update(instances);
    CHECK(plan.tiles(1).empty());
    CHECK(plan.tiles(2).size() == 2);
    CHECK(plan.counts().without_room == 1);
    CHECK(plan.captures().size() == 2);
}

TEST_CASE("surface cache: a card's projection maps its box across the clip square, from its face into the mesh")
{
    assets::surface_card card{};
    card.min = math::vec3{0.0f, 0.0f, 0.0f};
    card.max = math::vec3{2.0f, 1.0f, 0.5f};
    card.width = 32;
    card.height = 16;

    // +Z: x across, y down the card, the top face nearest.
    card.face = 4;
    math::mat4 projection = re::surface_card_projection(card);
    math::vec4 low = clip_of(projection, {0.0f, 0.0f, 0.5f});
    math::vec4 high = clip_of(projection, {2.0f, 1.0f, 0.0f});
    CHECK(low.x == doctest::Approx(-1.0f));
    CHECK(low.y == doctest::Approx(-1.0f));
    CHECK(high.x == doctest::Approx(1.0f));
    CHECK(high.y == doctest::Approx(1.0f));
    CHECK(low.z > 0.0f);
    CHECK(low.z < 0.01f);
    CHECK(high.z > 0.99f);
    CHECK(high.z < 1.0f);
    CHECK(low.w == doctest::Approx(1.0f));

    // -X: y across, z down, the face at x = 0 nearest.
    card.face = 1;
    projection = re::surface_card_projection(card);
    low = clip_of(projection, {0.0f, 0.0f, 0.0f});
    high = clip_of(projection, {2.0f, 1.0f, 0.5f});
    CHECK(low.x == doctest::Approx(-1.0f));
    CHECK(low.y == doctest::Approx(-1.0f));
    CHECK(high.x == doctest::Approx(1.0f));
    CHECK(high.y == doctest::Approx(1.0f));
    CHECK(low.z < 0.01f);
    CHECK(high.z > 0.99f);
}

TEST_CASE("surface cache: the atlas and the capture twin are made against their layouts, and the proxies take tiles")
{
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    re::gpu::backend::null::null_device device;
    tests::material_layouts layouts{device};
    re::material_library library;
    layouts.init(library);
    re::surface_cache cache{device, layouts.scene_frame_layout(), 512, 4, 8};
    REQUIRE(cache.supported());
    // The tools' view of the radiance atlas is made against its layout too.
    const re::surface_cache_debug_pass debug{device};
    CHECK(cache.memory_bytes() == 512u * 512u * 32u);
    CHECK(cache.radiance_texture().valid());
    for (uint32_t i = 0; i < 3; ++i)
    {
        CHECK(cache.atlas_texture(i).valid());
    }
    CHECK_FALSE(cache.atlas_texture(3).valid());

    std::unique_ptr<re::material> standard = library.create_material("standard");
    REQUIRE(standard != nullptr);
    CHECK(standard->surface_capture_pipeline().valid());
    std::unique_ptr<re::material> clear = library.create_material("standard");
    re::material_params transparent = clear->params();
    transparent.transparent = true;
    clear->set_params(transparent);
    CHECK_FALSE(clear->surface_capture_pipeline().valid());
    for (const std::string& error : device.pipeline_errors())
    {
        FAIL_CHECK(error);
    }

    re::render_world world;
    auto mesh = std::make_shared<re::mesh_asset>(device);
    mesh->vertex_buffer.id = 1;
    mesh->index_buffer.id = 2;
    mesh->vertex_count = 24;
    mesh->index_count = 36;
    mesh->format = assets::vertex_format::position_uv_normal_tangent;
    mesh->vertex_stride = sizeof(assets::vertex_position_uv_normal_tangent);
    const assets::mesh_data box = assets::mesh_generators::generate(assets::mesh_generators::box{});
    mesh->surface_cards =
        std::make_shared<const std::vector<assets::surface_card>>(assets::build_mesh_surface_cards(box));
    re::mesh_description description{};
    description.mesh = mesh;
    description.mat = standard.get();
    world.create_mesh(description, math::translate(math::vec3{3.0f, 0.0f, 0.0f}));
    // A proxy whose material is not captured takes no tile.
    re::mesh_description skipped = description;
    skipped.mat = clear.get();
    world.create_mesh(skipped, math::mat4{1.0f});

    cache.update(world, math::vec3{0.0f, 0.0f, 0.0f});
    CHECK(cache.plan().counts().instances == 1);
    CHECK(cache.plan().counts().cards == assets::surface_card_faces);
    CHECK(cache.plan().captures().size() == 4);
    // The cards captured this frame are the ones lit first.
    REQUIRE(cache.lighting().lit().size() == 4);
    CHECK(cache.lighting().lit()[0].card == 0);
    CHECK(device.pipeline_errors().empty());
}

TEST_CASE("surface cache lighting: cards never lit come first, then a moved instance's, then the oldest")
{
    re::surface_cache_lighting_schedule schedule;
    schedule.configure(2);
    std::vector<re::surface_cache_lighting_instance> instances = {{1, 2, 5.0f, false}, {2, 2, 1.0f, false}};

    // Nothing lit yet: the nearest instance's cards first.
    schedule.update(instances);
    REQUIRE(schedule.lit().size() == 2);
    CHECK(schedule.lit()[0] == re::surface_cache_lit_card{2, 0});
    CHECK(schedule.lit()[1] == re::surface_cache_lit_card{2, 1});
    schedule.update(instances);
    CHECK(schedule.lit()[0] == re::surface_cache_lit_card{1, 0});
    CHECK(schedule.lit()[1] == re::surface_cache_lit_card{1, 1});

    // Settled: the oldest first, so the nearer instance's cards come round again.
    schedule.update(instances);
    CHECK(schedule.lit()[0].key == 2);
    CHECK(schedule.lit()[1].key == 2);

    // A moved instance's cards go before the oldest.
    instances[0].changed = true;
    schedule.update(instances);
    CHECK(schedule.lit()[0].key == 1);
    CHECK(schedule.lit()[1].key == 1);

    // A card captured since is lit before the moved ones.
    instances[0].changed = false;
    instances[1].captured = 3;
    schedule.update(instances);
    CHECK(schedule.lit()[0] == re::surface_cache_lit_card{2, 2});
}

TEST_CASE("surface cache lighting: with nothing changing every card is lit within ceil(cards / budget) frames")
{
    re::surface_cache_lighting_schedule schedule;
    schedule.configure(3);
    const std::vector<re::surface_cache_lighting_instance> instances = {
        {1, 4, 2.0f, false}, {2, 3, 8.0f, false}, {3, 3, 4.0f, false}};
    // Settle: every card lit once.
    for (int frame = 0; frame < 4; ++frame)
    {
        schedule.update(instances);
    }
    std::vector<std::pair<uint64_t, uint32_t>> seen;
    for (int frame = 0; frame < 4; ++frame)
    {
        schedule.update(instances);
        CHECK(schedule.lit().size() == 3);
        for (const re::surface_cache_lit_card& card : schedule.lit())
        {
            seen.emplace_back(card.key, card.card);
        }
    }
    std::sort(seen.begin(), seen.end());
    seen.erase(std::unique(seen.begin(), seen.end()), seen.end());
    CHECK(seen.size() == 10);

    // An instance that goes is forgotten; the budget is never exceeded.
    schedule.update(std::span<const re::surface_cache_lighting_instance>{instances.data(), 1});
    CHECK(schedule.lit().size() == 3);
    for (const re::surface_cache_lit_card& card : schedule.lit())
    {
        CHECK(card.key == 1);
    }
}

TEST_CASE("surface cache: the trace records name each captured instance's cards, by ray-tracing order or by proxy")
{
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    re::gpu::backend::null::null_device device;
    tests::material_layouts layouts{device};
    re::material_library library;
    layouts.init(library);
    re::surface_cache cache{device, layouts.scene_frame_layout(), 512, 4, 8};
    REQUIRE(cache.supported());
    std::unique_ptr<re::material> standard = library.create_material("standard");
    REQUIRE(standard != nullptr);

    re::render_world world;
    auto mesh = std::make_shared<re::mesh_asset>(device);
    mesh->vertex_buffer.id = 1;
    mesh->index_buffer.id = 2;
    mesh->vertex_count = 24;
    mesh->index_count = 36;
    mesh->format = assets::vertex_format::position_uv_normal_tangent;
    mesh->vertex_stride = sizeof(assets::vertex_position_uv_normal_tangent);
    const assets::mesh_data box = assets::mesh_generators::generate(assets::mesh_generators::box{});
    mesh->surface_cards =
        std::make_shared<const std::vector<assets::surface_card>>(assets::build_mesh_surface_cards(box));
    const auto card_count = static_cast<uint32_t>(mesh->surface_cards->size());
    re::mesh_description description{};
    description.mesh = mesh;
    description.mat = standard.get();
    // A proxy the cache does not hold first, so the held one's handle index is 1.
    re::mesh_description uncached = description;
    uncached.mat = nullptr;
    const re::mesh_proxy_handle other = world.create_mesh(uncached, math::mat4{1.0f});
    const re::mesh_proxy_handle held = world.create_mesh(description, math::translate(math::vec3{3.0f, 0.0f, 0.0f}));
    REQUIRE(held.index == other.index + 1);
    const uint64_t held_key = (static_cast<uint64_t>(held.generation) << 32u) | held.index;
    const uint64_t other_key = (static_cast<uint64_t>(other.generation) << 32u) | other.index;

    // A budget of 4 captures the first four cards the first frame.
    cache.update(world, math::vec3{0.0f, 0.0f, 0.0f});
    const std::vector<uint64_t> order{other_key, held_key};
    cache.update_trace_records(order);
    REQUIRE(cache.instance_record_count() == 2);
    REQUIRE(cache.instance_records().valid());
    REQUIRE(cache.card_records().valid());
    std::array<re::gpu_surface_instance_record, 2> records{};
    device.read_buffer(cache.instance_records(), records.data(), sizeof(records));
    CHECK(records[0].card_count == 0);
    CHECK(records[1].first_card == 0);
    CHECK(records[1].card_count == 4);
    // The record carries the instance back into its mesh's object space.
    CHECK(records[1].world_to_object.m[12] == doctest::Approx(-3.0f));

    // The next frame captures the rest, and the records by proxy put the
    // held instance at its handle index.
    cache.update(world, math::vec3{0.0f, 0.0f, 0.0f});
    cache.update_trace_records_by_proxy();
    REQUIRE(cache.instance_record_count() == held.index + 1);
    std::vector<re::gpu_surface_instance_record> by_proxy(held.index + 1);
    device.read_buffer(
        cache.instance_records(), by_proxy.data(), by_proxy.size() * sizeof(re::gpu_surface_instance_record));
    CHECK(by_proxy[other.index].card_count == 0);
    CHECK(by_proxy[held.index].card_count == card_count);
    std::vector<re::gpu_surface_card_record> cards(card_count);
    device.read_buffer(cache.card_records(), cards.data(), cards.size() * sizeof(re::gpu_surface_card_record));
    for (uint32_t i = 0; i < card_count; ++i)
    {
        CHECK(cards[i].face == (*mesh->surface_cards)[i].face);
        CHECK(cards[i].tile[2] == static_cast<float>((*mesh->surface_cards)[i].width));
        CHECK(cards[i].tile[3] == static_cast<float>((*mesh->surface_cards)[i].height));
    }
}
