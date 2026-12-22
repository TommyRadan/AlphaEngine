// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/particles/packed_particles.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>

#include <core/math/constants.hpp>

namespace rendering_engine
{
    namespace
    {
        float radians(float degrees) noexcept
        {
            return degrees * core::math::pi / 180.0f;
        }

        // Whether entries @p a and @p b of a sequence sorted descending
        // there are out of order: the descending half of a bitonic block
        // wants the larger key first, the ascending half the smaller.
        bool out_of_order(const std::array<uint32_t, 2>& a, const std::array<uint32_t, 2>& b, bool descending) noexcept
        {
            return descending ? a[0] < b[0] : a[0] > b[0];
        }

        void compare_swap(std::span<std::array<uint32_t, 2>> entries, uint32_t i, uint32_t k, uint32_t j) noexcept
        {
            const uint32_t partner = i ^ j;
            if (partner <= i || partner >= entries.size())
            {
                return;
            }
            const bool descending = (i & k) == 0;
            if (out_of_order(entries[i], entries[partner], descending))
            {
                std::swap(entries[i], entries[partner]);
            }
        }
    } // namespace

    gpu_particle_emitter pack_particle_emitter(const assets::particle_emitter& emitter,
                                               const particle_emitter_controls& controls,
                                               const particle_emitter_placement& placement)
    {
        gpu_particle_emitter record{};
        record.world = placement.world;
        record.previous_world = placement.previous_world;
        record.ring = {placement.first_particle, placement.capacity, placement.head, placement.spawn_count};

        uint32_t flags = 0;
        flags |= placement.reset ? particle_flag_reset : 0u;
        flags |= emitter.space == assets::particle_space::local ? particle_flag_local : 0u;
        flags |= emitter.collision.enabled ? particle_flag_collision : 0u;
        flags |= emitter.collision.enabled && emitter.collision.mode == assets::particle_collision_mode::distance_field
                     ? particle_flag_distance_field_collision
                     : 0u;
        flags |= emitter.shape.radial ? particle_flag_radial : 0u;
        flags |= emitter.shape.surface ? particle_flag_surface : 0u;
        flags |= emitter.render.lit ? particle_flag_lit : 0u;
        flags |= emitter.render.sort ? particle_flag_sorted : 0u;
        flags |= emitter.render.flipbook.over_life ? particle_flag_flipbook_over_life : 0u;
        flags |= emitter.render.flipbook.random_start ? particle_flag_flipbook_random : 0u;
        flags |= placement.textured ? particle_flag_textured : 0u;
        flags |= static_cast<uint32_t>(emitter.shape.type) << particle_shape_shift;
        flags |= static_cast<uint32_t>(emitter.render.mode) << particle_mode_shift;
        flags |= static_cast<uint32_t>(emitter.render.blend) << particle_blend_shift;
        record.info = {placement.serial, placement.seed, flags, placement.first_block};

        const uint32_t sorted_entries = emitter.render.sort ? placement.capacity : 0u;
        record.layout = {
            placement.capacity / particle_block_size, placement.curve_row, sorted_entries, placement.first_sort_chunk};

        const float size_peak = emitter.size.max * controls.size * particle_size_curve_peak(emitter);
        record.timing = {placement.delta_seconds, placement.time, size_peak, emitter.render.softness};
        record.lifetime_speed = {emitter.lifetime.min * controls.lifetime,
                                 emitter.lifetime.max * controls.lifetime,
                                 emitter.speed.min * controls.speed,
                                 emitter.speed.max * controls.speed};
        record.size_rotation = {emitter.size.min * controls.size,
                                emitter.size.max * controls.size,
                                radians(emitter.rotation.min),
                                radians(emitter.rotation.max)};
        record.spin_shape = {radians(emitter.angular_velocity.min),
                             radians(emitter.angular_velocity.max),
                             emitter.shape.radius,
                             std::cos(radians(emitter.shape.spread))};
        record.extents = {emitter.shape.extents, emitter.render.stretch};
        record.color_min = emitter.color_min * controls.color;
        record.color_max = emitter.color_max * controls.color;
        record.gravity_drag = {emitter.gravity * controls.gravity, emitter.drag * controls.drag};
        record.noise = {emitter.noise.strength * controls.noise,
                        emitter.noise.frequency,
                        emitter.noise.scroll,
                        static_cast<float>(emitter.attractors.size())};
        record.collision = {emitter.collision.bounce,
                            emitter.collision.friction,
                            emitter.collision.radius_scale,
                            emitter.wind * controls.wind};
        record.flipbook = {static_cast<float>(emitter.render.flipbook.columns),
                           static_cast<float>(emitter.render.flipbook.rows),
                           emitter.render.flipbook.fps,
                           0.0f};
        for (size_t i = 0; i < emitter.attractors.size() && i < record.attractors.size(); ++i)
        {
            const assets::particle_attractor& attractor = emitter.attractors[i];
            const core::math::vec3 position =
                controls.attractor_position_set ? controls.attractor_position : attractor.position;
            record.attractors[i] = {position, attractor.strength * controls.attractor};
            record.attractor_radii.data()[i] = attractor.radius;
        }
        record.draw = {
            placement.index_count, placement.first_index, std::bit_cast<uint32_t>(placement.base_vertex), 0u};
        return record;
    }

    void bake_particle_curves(const assets::particle_emitter& emitter, std::vector<core::math::vec4>& rows)
    {
        for (uint32_t i = 0; i < particle_curve_samples; ++i)
        {
            const float time = static_cast<float>(i) / static_cast<float>(particle_curve_samples - 1);
            rows.push_back(assets::sample_particle_curve(emitter.color_over_life, time));
        }
        for (uint32_t i = 0; i < particle_curve_samples; ++i)
        {
            const float time = static_cast<float>(i) / static_cast<float>(particle_curve_samples - 1);
            rows.push_back({assets::sample_particle_curve(emitter.size_over_life, time), 0.0f, 0.0f, 0.0f});
        }
    }

    float particle_size_curve_peak(const assets::particle_emitter& emitter) noexcept
    {
        if (emitter.size_over_life.empty())
        {
            return 1.0f;
        }
        // The curve is linear between its keys, so its peak is a key's.
        float peak = 0.0f;
        for (const assets::particle_scalar_key& key : emitter.size_over_life)
        {
            peak = std::max(peak, key.value);
        }
        return peak;
    }

    std::vector<particle_sort_step> plan_particle_sort(uint32_t capacity)
    {
        std::vector<particle_sort_step> steps;
        if (capacity < particle_sort_chunk)
        {
            return steps;
        }
        steps.push_back({particle_sort_mode::presort, 0, 0});
        for (uint32_t k = particle_sort_chunk * 2; k <= capacity && k != 0; k <<= 1)
        {
            for (uint32_t j = k / 2; j >= particle_sort_chunk; j >>= 1)
            {
                steps.push_back({particle_sort_mode::global, k, j});
            }
            steps.push_back({particle_sort_mode::merge, k, particle_sort_chunk / 2});
        }
        return steps;
    }

    void apply_particle_sort_step(std::span<std::array<uint32_t, 2>> entries, const particle_sort_step& step)
    {
        const auto size = static_cast<uint32_t>(entries.size());
        switch (step.mode)
        {
        case particle_sort_mode::presort:
            for (uint32_t k = 2; k <= particle_sort_chunk; k <<= 1)
            {
                for (uint32_t j = k / 2; j > 0; j >>= 1)
                {
                    for (uint32_t i = 0; i < size; ++i)
                    {
                        compare_swap(entries, i, k, j);
                    }
                }
            }
            break;
        case particle_sort_mode::global:
            if (step.k <= size)
            {
                for (uint32_t i = 0; i < size; ++i)
                {
                    compare_swap(entries, i, step.k, step.j);
                }
            }
            break;
        case particle_sort_mode::merge:
            if (step.k <= size)
            {
                for (uint32_t j = step.j; j > 0; j >>= 1)
                {
                    for (uint32_t i = 0; i < size; ++i)
                    {
                        compare_swap(entries, i, step.k, j);
                    }
                }
            }
            break;
        }
    }

    uint32_t particle_emitter_capacity(uint32_t max_particles, float scale, bool sorted) noexcept
    {
        const double wanted =
            std::ceil(static_cast<double>(max_particles) * static_cast<double>(std::clamp(scale, 0.0f, 1.0f)));
        auto capacity =
            static_cast<uint32_t>(std::clamp(wanted, 1.0, static_cast<double>(assets::max_particles_per_emitter)));
        if (sorted)
        {
            return std::max(std::bit_ceil(capacity), particle_sort_chunk);
        }
        return (capacity + particle_block_size - 1) / particle_block_size * particle_block_size;
    }

    float particle_effect_scale(const assets::particle_effect& effect, uint32_t max_particles) noexcept
    {
        if (max_particles == 0)
        {
            return 1.0f;
        }
        uint64_t total = 0;
        for (const assets::particle_emitter& emitter : effect.emitters)
        {
            total += emitter.max_particles;
        }
        if (total <= max_particles)
        {
            return 1.0f;
        }
        return static_cast<float>(static_cast<double>(max_particles) / static_cast<double>(total));
    }
} // namespace rendering_engine
