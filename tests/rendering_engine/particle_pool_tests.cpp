// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <random>
#include <vector>

#include <assets/particle_effect.hpp>
#include <rendering_engine/particles/packed_particles.hpp>
#include <rendering_engine/particles/particle_pool.hpp>
#include <rendering_engine/particles/particle_proxy.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    using rendering_engine::particle_block_size;
    using rendering_engine::particle_sort_chunk;

    assets::particle_emitter emitter_of(uint32_t max_particles, bool sorted = false)
    {
        assets::particle_emitter emitter{};
        emitter.max_particles = max_particles;
        emitter.render.sort = sorted;
        return emitter;
    }

    std::shared_ptr<const assets::particle_effect> effect_of(std::vector<assets::particle_emitter> emitters)
    {
        auto effect = std::make_shared<assets::particle_effect>();
        effect->emitters = std::move(emitters);
        return effect;
    }

    // A proxy of @p effect under @p id spawning @p spawns from each emitter this frame.
    rendering_engine::particle_proxy
    proxy_of(uint64_t id, std::shared_ptr<const assets::particle_effect> effect, uint32_t spawns = 0)
    {
        rendering_engine::particle_proxy proxy{};
        proxy.id = id;
        proxy.effect = std::move(effect);
        proxy.emitters.resize(proxy.effect->emitters.size());
        for (rendering_engine::particle_emitter_frame& frame : proxy.emitters)
        {
            frame.spawn_count = spawns;
        }
        proxy.delta_seconds = 1.0f / 60.0f;
        return proxy;
    }

    bool sorted_descending(const std::vector<std::array<uint32_t, 2>>& entries)
    {
        return std::is_sorted(entries.begin(),
                              entries.end(),
                              [](const std::array<uint32_t, 2>& a, const std::array<uint32_t, 2>& b)
                              { return a[0] > b[0]; });
    }
} // namespace

TEST_CASE("particles: an emitter's share of the pool is whole blocks, or a power of two of chunks when it sorts")
{
    using rendering_engine::particle_emitter_capacity;
    CHECK(particle_emitter_capacity(1000, 1.0f, false) == 1024);
    CHECK(particle_emitter_capacity(256, 1.0f, false) == 256);
    CHECK(particle_emitter_capacity(257, 1.0f, false) == 512);
    // At least one block, however small the emitter or its share.
    CHECK(particle_emitter_capacity(1, 1.0f, false) == particle_block_size);
    CHECK(particle_emitter_capacity(0, 1.0f, false) == particle_block_size);
    CHECK(particle_emitter_capacity(5000, 0.0f, false) == particle_block_size);
    // An effect's budget scales each emitter's own.
    CHECK(particle_emitter_capacity(5000, 0.5f, false) == 2560);
    // A sorted emitter is a power of two of at least a chunk.
    CHECK(particle_emitter_capacity(100, 1.0f, true) == particle_sort_chunk);
    CHECK(particle_emitter_capacity(1000, 1.0f, true) == 1024);
    CHECK(particle_emitter_capacity(1025, 1.0f, true) == 2048);
    // No emitter outgrows the cap, sorted or not.
    CHECK(particle_emitter_capacity(~0u, 1.0f, false) <= assets::max_particles_per_emitter + particle_block_size);

    const std::shared_ptr<const assets::particle_effect> effect = effect_of({emitter_of(3000), emitter_of(1000)});
    CHECK(rendering_engine::particle_effect_scale(*effect, 0) == 1.0f);
    CHECK(rendering_engine::particle_effect_scale(*effect, 8000) == 1.0f);
    CHECK(rendering_engine::particle_effect_scale(*effect, 2000) == doctest::Approx(0.5f));
}

TEST_CASE("particles: the sort's steps order an emitter's entries back to front, whatever its size")
{
    std::mt19937 random{1234};
    for (const uint32_t capacity : {512u, 1024u, 4096u, 16384u})
    {
        const std::vector<rendering_engine::particle_sort_step> steps = rendering_engine::plan_particle_sort(capacity);
        REQUIRE_FALSE(steps.empty());
        CHECK(steps.front().mode == rendering_engine::particle_sort_mode::presort);

        // Every emitter the plan covers, the largest and the smaller ones,
        // which skip the steps past their own size.
        for (uint32_t size = particle_sort_chunk; size <= capacity; size <<= 1)
        {
            std::vector<std::array<uint32_t, 2>> entries(size);
            for (uint32_t i = 0; i < size; ++i)
            {
                // A few invisible entries, keyed 0, among the drawn ones.
                entries[i] = {i % 7 == 0 ? 0u : static_cast<uint32_t>(random() % 100000u), i};
            }
            for (const rendering_engine::particle_sort_step& step : steps)
            {
                rendering_engine::apply_particle_sort_step(entries, step);
            }
            CHECK_MESSAGE(sorted_descending(entries), "capacity " << capacity << ", size " << size);

            // Every particle is still there once.
            std::vector<bool> seen(size, false);
            for (const std::array<uint32_t, 2>& entry : entries)
            {
                seen[entry[1]] = true;
            }
            CHECK(std::all_of(seen.begin(), seen.end(), [](bool value) { return value; }));
        }
    }
    // Shared memory holds the steps over entries closer than a chunk.
    for (const rendering_engine::particle_sort_step& step : rendering_engine::plan_particle_sort(8192))
    {
        if (step.mode == rendering_engine::particle_sort_mode::global)
        {
            CHECK(step.j >= particle_sort_chunk);
        }
    }
    CHECK(rendering_engine::plan_particle_sort(0).empty());
    CHECK(rendering_engine::plan_particle_sort(particle_sort_chunk / 2).empty());
}

TEST_CASE("particles: an emitter's record carries its share of the pool, its ring, its flags and its controls")
{
    assets::particle_emitter emitter = emitter_of(1000, true);
    emitter.space = assets::particle_space::local;
    emitter.collision.enabled = true;
    emitter.render.lit = true;
    emitter.render.mode = assets::particle_render_mode::stretched;
    emitter.render.blend = assets::particle_blend::premultiplied;
    emitter.shape.type = assets::particle_shape::box;
    emitter.lifetime = {1.0f, 2.0f};
    emitter.size = {0.5f, 1.0f};
    emitter.size_over_life = {{0.0f, 0.5f}, {0.5f, 3.0f}, {1.0f, 1.0f}};
    emitter.gravity = core::math::vec3{0.0f, -10.0f, 0.0f};
    emitter.wind = 0.5f;
    emitter.attractors.push_back({core::math::vec3{1.0f, 2.0f, 3.0f}, 4.0f, 5.0f});

    rendering_engine::particle_emitter_controls controls{};
    controls.lifetime = 2.0f;
    controls.size = 0.5f;
    controls.gravity = 0.5f;
    controls.wind = 3.0f;
    controls.attractor_position_set = true;
    controls.attractor_position = core::math::vec3{7.0f, 8.0f, 9.0f};

    rendering_engine::particle_emitter_placement placement{};
    placement.first_particle = 2048;
    placement.capacity = 1024;
    placement.head = 1000;
    placement.spawn_count = 40;
    placement.serial = 77;
    placement.seed = 5;
    placement.reset = true;
    placement.first_block = 8;
    placement.curve_row = 64;
    placement.first_sort_chunk = 3;
    placement.textured = true;

    const rendering_engine::gpu_particle_emitter record =
        rendering_engine::pack_particle_emitter(emitter, controls, placement);
    CHECK(record.ring == std::array<uint32_t, 4>{2048, 1024, 1000, 40});
    CHECK(record.info[0] == 77);
    CHECK(record.info[1] == 5);
    CHECK(record.info[3] == 8);
    const uint32_t flags = record.info[2];
    using namespace rendering_engine;
    CHECK((flags & particle_flag_reset) != 0u);
    CHECK((flags & particle_flag_local) != 0u);
    CHECK((flags & particle_flag_collision) != 0u);
    CHECK((flags & particle_flag_lit) != 0u);
    CHECK((flags & particle_flag_sorted) != 0u);
    CHECK((flags & particle_flag_textured) != 0u);
    CHECK((flags & particle_flag_radial) == 0u);
    CHECK((flags & particle_flag_distance_field_collision) == 0u);
    CHECK(((flags >> particle_shape_shift) & 7u) == static_cast<uint32_t>(assets::particle_shape::box));
    CHECK(((flags >> particle_mode_shift) & 3u) == static_cast<uint32_t>(assets::particle_render_mode::stretched));
    CHECK(((flags >> particle_blend_shift) & 3u) == static_cast<uint32_t>(assets::particle_blend::premultiplied));
    CHECK(record.layout == std::array<uint32_t, 4>{1024 / particle_block_size, 64, 1024, 3});

    // The controls scale the ranges; the size's peak is the largest size times the curve's.
    CHECK(record.lifetime_speed.x == doctest::Approx(2.0f));
    CHECK(record.lifetime_speed.y == doctest::Approx(4.0f));
    CHECK(record.size_rotation.x == doctest::Approx(0.25f));
    CHECK(record.size_rotation.y == doctest::Approx(0.5f));
    CHECK(record.timing.z == doctest::Approx(1.5f));
    CHECK(record.gravity_drag.y == doctest::Approx(-5.0f));
    CHECK(record.collision.w == doctest::Approx(1.5f));
    CHECK(record.noise.w == doctest::Approx(1.0f));
    CHECK(record.attractors[0].x == doctest::Approx(7.0f));
    CHECK(record.attractors[0].w == doctest::Approx(4.0f));
    CHECK(record.attractor_radii.x == doctest::Approx(5.0f));
    // A quad draws six indices.
    CHECK(record.draw[0] == 6);

    // An unsorted emitter orders nothing.
    emitter.render.sort = false;
    placement.reset = false;
    const rendering_engine::gpu_particle_emitter unsorted =
        rendering_engine::pack_particle_emitter(emitter, controls, placement);
    CHECK(unsorted.layout[2] == 0);
    CHECK((unsorted.info[2] & (particle_flag_reset | particle_flag_sorted)) == 0u);

    // Two curve rows an emitter, the colour's and the size's.
    std::vector<core::math::vec4> rows;
    rendering_engine::bake_particle_curves(emitter, rows);
    REQUIRE(rows.size() == 2 * particle_curve_samples);
    CHECK(rows[particle_curve_samples].x == doctest::Approx(0.5f));
    CHECK(rows[2 * particle_curve_samples - 1].x == doctest::Approx(1.0f));
    // Without a curve the colour stays white over life.
    CHECK(rows[0].x == doctest::Approx(1.0f));
    CHECK(rows[0].w == doctest::Approx(1.0f));
}

TEST_CASE("particles: the pool places each emitter in whole blocks and moves its ring on by its spawns")
{
    rendering_engine::particle_pool pool{65536 + 100};
    CHECK(pool.capacity() == 65536);

    const std::shared_ptr<const assets::particle_effect> effect = effect_of({emitter_of(300), emitter_of(1000, true)});
    std::vector<rendering_engine::particle_proxy> proxies{proxy_of(1, effect, 200)};

    rendering_engine::particle_frame frame;
    pool.build(proxies, frame);
    CHECK(frame.effects == 1);
    REQUIRE(frame.emitters.size() == 2);
    CHECK(pool.used() == 512 + 1024);
    CHECK(pool.placed_effects() == 1);

    // Each emitter's blocks, emitter by emitter, and the sorted one's chunks.
    REQUIRE(frame.blocks.size() == 512 / particle_block_size + 1024 / particle_block_size);
    CHECK(frame.blocks[0][0] == 0);
    CHECK(frame.blocks[2][0] == 1);
    CHECK(frame.blocks[1][1] == frame.blocks[0][1] + particle_block_size);
    CHECK(frame.sort_chunks.size() == 1024 / particle_sort_chunk);
    CHECK(frame.largest_sort == 1024);
    CHECK(frame.curves.size() == 2 * 2 * rendering_engine::particle_curve_samples);
    REQUIRE(frame.draws.size() == 2);
    CHECK(frame.draws[1].sorted);
    CHECK(frame.draws[1].emitter == 1);

    // The first frame spawns at the ring's head and kills what the range held.
    const rendering_engine::gpu_particle_emitter& first = frame.emitters[0];
    CHECK(first.ring[1] == 512);
    CHECK(first.ring[2] == 0);
    CHECK(first.ring[3] == 200);
    CHECK((first.info[2] & rendering_engine::particle_flag_reset) != 0u);
    CHECK(frame.emitters[1].info[3] == 512 / particle_block_size);

    // The next frames go round the ring, keeping count of the spawns.
    pool.build(proxies, frame);
    CHECK(frame.emitters[0].ring[2] == 200);
    CHECK(frame.emitters[0].info[0] == 200);
    CHECK((frame.emitters[0].info[2] & rendering_engine::particle_flag_reset) == 0u);
    pool.build(proxies, frame);
    CHECK(frame.emitters[0].ring[2] == 400);
    pool.build(proxies, frame);
    CHECK(frame.emitters[0].ring[2] == (600 % 512));
    CHECK(frame.emitters[0].info[0] == 600);
    // The effect's time runs on by each frame's step.
    CHECK(frame.emitters[0].timing.y == doctest::Approx(4.0f / 60.0f));

    // An emitter spawns at most its share in a frame.
    proxies[0].emitters[0].spawn_count = 100000;
    pool.build(proxies, frame);
    CHECK(frame.emitters[0].ring[3] == 512);
}

TEST_CASE("particles: a hidden effect keeps its particles; a new effect, budget or clear kills them; a gone one frees")
{
    rendering_engine::particle_pool pool{8192};
    const std::shared_ptr<const assets::particle_effect> effect = effect_of({emitter_of(1000)});
    std::vector<rendering_engine::particle_proxy> proxies{proxy_of(1, effect, 10)};
    rendering_engine::particle_frame frame;
    pool.build(proxies, frame);
    pool.build(proxies, frame);
    const uint32_t first_particle = frame.emitters[0].ring[0];

    // Hidden: neither simulated nor drawn, its range and ring kept.
    proxies[0].active = false;
    pool.build(proxies, frame);
    CHECK(frame.emitters.empty());
    CHECK(frame.effects == 0);
    CHECK(pool.used() == 1024);
    proxies[0].active = true;
    pool.build(proxies, frame);
    CHECK(frame.emitters[0].ring[0] == first_particle);
    CHECK(frame.emitters[0].ring[2] == 20);
    CHECK((frame.emitters[0].info[2] & rendering_engine::particle_flag_reset) == 0u);

    // A clear kills the particles in place and starts the ring over.
    ++proxies[0].clear_revision;
    pool.build(proxies, frame);
    CHECK(frame.emitters[0].ring[0] == first_particle);
    CHECK(frame.emitters[0].ring[2] == 0);
    CHECK((frame.emitters[0].info[2] & rendering_engine::particle_flag_reset) != 0u);

    // A budget of its own places the effect again, at its new size.
    proxies[0].max_particles = 300;
    pool.build(proxies, frame);
    CHECK(frame.emitters[0].ring[1] == 512);
    CHECK((frame.emitters[0].info[2] & rendering_engine::particle_flag_reset) != 0u);
    CHECK(pool.used() == 512);

    // So does another effect.
    proxies[0].effect = effect_of({emitter_of(2000)});
    proxies[0].max_particles = 0;
    pool.build(proxies, frame);
    CHECK(frame.emitters[0].ring[1] == 2048);
    CHECK(pool.used() == 2048);

    // A proxy gone from the world gives its range back.
    proxies.clear();
    pool.build(proxies, frame);
    CHECK(pool.used() == 0);
    CHECK(pool.placed_effects() == 0);
}

TEST_CASE("particles: an effect with no room in the pool waits for room, and a mesh emitter without a mesh waits")
{
    const tests::scoped_log_level quiet{core::logging::verbosity::error};
    rendering_engine::particle_pool pool{4096};
    const std::shared_ptr<const assets::particle_effect> large = effect_of({emitter_of(3000)});
    std::vector<rendering_engine::particle_proxy> proxies{proxy_of(1, large), proxy_of(2, large)};
    rendering_engine::particle_frame frame;
    pool.build(proxies, frame);
    CHECK(frame.effects == 1);
    CHECK(frame.effects_without_room == 1);
    CHECK(pool.used() == 3072);

    // The first gives its range up, and the second takes it.
    proxies.erase(proxies.begin());
    pool.build(proxies, frame);
    CHECK(frame.effects == 1);
    CHECK(frame.effects_without_room == 0);

    // A mesh emitter with no mesh to draw is placed, but neither moves nor draws.
    assets::particle_emitter mesh = emitter_of(256);
    mesh.render.mode = assets::particle_render_mode::mesh;
    const std::shared_ptr<const assets::particle_effect> meshes = effect_of({mesh, emitter_of(256)});
    std::vector<rendering_engine::particle_proxy> mesh_proxies{proxy_of(3, meshes, 5)};
    rendering_engine::particle_pool mesh_pool{4096};
    mesh_pool.build(mesh_proxies, frame);
    REQUIRE(frame.emitters.size() == 1);
    CHECK(frame.draws.size() == 1);
    CHECK(frame.draws[0].mode == assets::particle_render_mode::billboard);
    CHECK(mesh_pool.used() == 512);
}

TEST_CASE("particles: an emitter that collides with the distance field is flagged so, and only while it collides")
{
    using namespace rendering_engine;
    assets::particle_emitter emitter = emitter_of(256, false);
    emitter.collision.mode = assets::particle_collision_mode::distance_field;
    const particle_emitter_controls controls{};
    const particle_emitter_placement placement{};
    // Off, the mode flags nothing.
    CHECK((pack_particle_emitter(emitter, controls, placement).info[2] &
           (particle_flag_collision | particle_flag_distance_field_collision)) == 0u);
    emitter.collision.enabled = true;
    const uint32_t flags = pack_particle_emitter(emitter, controls, placement).info[2];
    CHECK((flags & particle_flag_collision) != 0u);
    CHECK((flags & particle_flag_distance_field_collision) != 0u);
    // The flag sits below the shape's bits.
    CHECK(particle_flag_distance_field_collision < (1u << particle_shape_shift));
}
