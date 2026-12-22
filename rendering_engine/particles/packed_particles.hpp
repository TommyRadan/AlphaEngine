// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file packed_particles.hpp
 * @brief The records the particle kernels and the particle draw read, as
 *        the CPU packs them, and the plan of the sort that orders an
 *        emitter's particles back to front.
 *
 * Every record mirrors a struct of @c shaders/include/particles.hlsli
 * byte for byte (std430). Nothing here touches a device: the packing, the
 * baked curves and the sort's steps are tested without one, the last
 * against @ref apply_particle_sort_step, a C++ twin of the sort kernel.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include <assets/particle_effect.hpp>
#include <core/export.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec4.hpp>
#include <rendering_engine/particles/particle_spawner.hpp>

namespace rendering_engine
{
    /** @brief Particles a simulation workgroup moves, and the unit an emitter's share of the pool is counted in. */
    inline constexpr uint32_t particle_block_size = 256;

    /**
     * @brief Entries one workgroup of the sort orders in shared memory; a
     *        sorted emitter's capacity is a power of two of at least this.
     */
    inline constexpr uint32_t particle_sort_chunk = 512;

    /** @brief Samples a curve over life is baked to. */
    inline constexpr uint32_t particle_curve_samples = 32;

    /** @brief One live or dead particle, as the simulation keeps it (the Particle struct). */
    struct gpu_particle
    {
        // xyz the position (in the world, or the effect's frame for a local
        // emitter), w the age in seconds.
        core::math::vec4 position_age{};
        // xyz the velocity, w the lifetime; a lifetime of 0 is a dead
        // particle.
        core::math::vec4 velocity_lifetime{};
        // x the random seed, y the size, z the rotation (radians), w the
        // spin (radians a second), the last three as float bits.
        std::array<uint32_t, 4> seed_size_spin{};
    };
    static_assert(sizeof(gpu_particle) == 48);

    /** @brief The bits of @ref gpu_particle_emitter::info's flags (z). */
    enum particle_emitter_flags : uint32_t
    {
        // Kill every particle of the emitter before this frame's spawns.
        particle_flag_reset = 1u << 0,
        particle_flag_local = 1u << 1,
        particle_flag_collision = 1u << 2,
        particle_flag_radial = 1u << 3,
        particle_flag_surface = 1u << 4,
        particle_flag_lit = 1u << 5,
        particle_flag_sorted = 1u << 6,
        particle_flag_flipbook_over_life = 1u << 7,
        particle_flag_flipbook_random = 1u << 8,
        particle_flag_textured = 1u << 9,
        /** @brief It collides with the global distance field (assets::particle_collision_mode::distance_field). */
        particle_flag_distance_field_collision = 1u << 10,
    };

    /** @brief Where the shape (3 bits), the render mode (2) and the blend (2) sit in the flags. */
    inline constexpr uint32_t particle_shape_shift = 12;
    inline constexpr uint32_t particle_mode_shift = 16;
    inline constexpr uint32_t particle_blend_shift = 20;

    /**
     * @brief One emitter of one playing effect for one frame (the Emitter
     *        struct): where it is, its share of the pool and its ring, what
     *        it spawns, and its properties under its controls.
     */
    struct gpu_particle_emitter
    {
        core::math::mat4 world{};
        core::math::mat4 previous_world{};
        // x the first particle of its share of the pool, y the capacity, z
        // the ring slot of this frame's first spawn, w the spawns.
        std::array<uint32_t, 4> ring{};
        // x the spawn index of this frame's first spawn, y the seed, z the
        // flags, w its first entry in the frame's block list.
        std::array<uint32_t, 4> info{};
        // x its blocks, y its colour curve's row (the size curve's is the
        // next), z the entries the sort orders (0 unsorted), w its first
        // entry in the frame's sort chunk list.
        std::array<uint32_t, 4> layout{};
        // x the seconds the particles move on by, y the seconds the effect
        // has run, z the largest size a particle reaches (its start size's
        // maximum times the size curve's), w the soft fade's distance.
        core::math::vec4 timing{};
        // Lifetime min and max, speed min and max, each under the controls.
        core::math::vec4 lifetime_speed{};
        // Size min and max under the controls, rotation min and max (radians).
        core::math::vec4 size_rotation{};
        // Spin min and max (radians a second), the shape's radius, the cosine of its spread.
        core::math::vec4 spin_shape{};
        // xyz the box's half sizes, w the stretch.
        core::math::vec4 extents{};
        // The colour range, each times the controls' colour.
        core::math::vec4 color_min{};
        core::math::vec4 color_max{};
        // xyz gravity, w drag, each under the controls.
        core::math::vec4 gravity_drag{};
        // x strength under the controls, y frequency, z scroll, w the attractor count.
        core::math::vec4 noise{};
        // x bounce, y friction, z radius scale, w the share of the scene's wind under the controls.
        core::math::vec4 collision{};
        // x columns, y rows, z frames a second.
        core::math::vec4 flipbook{};
        // xyz each attractor's position (in the effect's frame), w its strength under the controls.
        std::array<core::math::vec4, assets::max_particle_attractors> attractors{};
        // Each attractor's radius (0: everywhere).
        core::math::vec4 attractor_radii{};
        // The draw: x indices a particle draws (6 for a quad, the mesh's
        // count), y its first index, z its base vertex (as int bits).
        std::array<uint32_t, 4> draw{};
    };
    static_assert(sizeof(gpu_particle_emitter) == 448);
    static_assert(offsetof(gpu_particle_emitter, ring) == 128);
    static_assert(offsetof(gpu_particle_emitter, timing) == 176);
    static_assert(offsetof(gpu_particle_emitter, attractors) == 352);
    static_assert(offsetof(gpu_particle_emitter, draw) == 432);

    /** @brief The particle kernels' parameters (the ParticleParams block, std140). */
    struct gpu_particle_params
    {
        // The view-projection the collision depth was kept with, and its inverse.
        core::math::mat4 collision_view_projection{1.0f};
        core::math::mat4 collision_inverse_view_projection{1.0f};
        // The view the cull keys its sort by.
        core::math::mat4 view{1.0f};
        // That view's frustum planes, a point inside every one where
        // dot(xyz, p) + w >= 0.
        std::array<core::math::vec4, 6> planes{};
        // x the frame's blocks, y its emitters, z and w the collision
        // depth's width and height (0 while it holds none).
        std::array<uint32_t, 4> counts{};
        // A sort step's mode, k and j (see @ref particle_sort_step).
        std::array<uint32_t, 4> mode{};
        // In xyz, how far render space moved since the last simulation
        // (render_world::take_origin_shift), which the simulation takes
        // off every live particle in world space; w 1 while the field
        // collision runs after the simulation, which then leaves the
        // emitters that collide with the distance field to it.
        core::math::vec4 origin_shift{};
    };
    static_assert(sizeof(gpu_particle_params) == 336);

    /** @brief What @ref pack_particle_emitter needs besides the emitter and its controls. */
    struct particle_emitter_placement
    {
        core::math::mat4 world{};
        core::math::mat4 previous_world{};
        uint32_t first_particle{0};
        uint32_t capacity{0};
        uint32_t head{0};
        uint32_t spawn_count{0};
        uint32_t serial{0};
        uint32_t seed{0};
        bool reset{false};
        uint32_t first_block{0};
        uint32_t curve_row{0};
        uint32_t first_sort_chunk{0};
        float delta_seconds{0.0f};
        float time{0.0f};
        bool textured{false};
        // The mesh a mesh emitter draws: its index count, first index and base vertex.
        uint32_t index_count{6};
        uint32_t first_index{0};
        int32_t base_vertex{0};
    };

    /** @brief The record of @p emitter placed by @p placement under @p controls. */
    ALPHA_API gpu_particle_emitter pack_particle_emitter(const assets::particle_emitter& emitter,
                                                         const particle_emitter_controls& controls,
                                                         const particle_emitter_placement& placement);

    /**
     * @brief Appends @p emitter's two curve rows to @p rows: its colour
     *        curve over life, then its size curve (in x), each
     *        @ref particle_curve_samples samples from birth to death.
     */
    ALPHA_API void bake_particle_curves(const assets::particle_emitter& emitter, std::vector<core::math::vec4>& rows);

    /** @brief The largest value of @p emitter's size curve over life. */
    ALPHA_API float particle_size_curve_peak(const assets::particle_emitter& emitter) noexcept;

    /** @brief What one dispatch of the particle sort does (the SortParams block's mode). */
    enum class particle_sort_mode : uint32_t
    {
        /** @brief Sorts every chunk of @ref particle_sort_chunk entries in shared memory, alternating directions. */
        presort = 0,
        /** @brief One compare-and-swap step across chunks, entries @c j apart in sequences of @c k. */
        global = 1,
        /** @brief Every step of sequences of @c k from entries 256 apart down to 1, in shared memory. */
        merge = 2,
    };

    /** @brief One dispatch of the particle sort. */
    struct particle_sort_step
    {
        particle_sort_mode mode{particle_sort_mode::presort};
        uint32_t k{0};
        uint32_t j{0};

        bool operator==(const particle_sort_step&) const = default;
    };

    /**
     * @brief The dispatches that sort every emitter of up to @p capacity
     *        entries (a power of two of at least @ref particle_sort_chunk)
     *        in descending order of key: a bitonic sort, its steps over
     *        entries closer than a chunk folded into shared memory. An
     *        emitter with fewer entries skips the steps past its own size.
     */
    ALPHA_API std::vector<particle_sort_step> plan_particle_sort(uint32_t capacity);

    /**
     * @brief Applies @p step to @p entries, the (key, index) pairs of one
     *        emitter, as the sort kernel does: the kernel's C++ twin, which
     *        the unit tests check the plan with.
     */
    ALPHA_API void apply_particle_sort_step(std::span<std::array<uint32_t, 2>> entries, const particle_sort_step& step);

    /**
     * @brief The capacity of an emitter of @p max_particles under an effect
     *        budget's @p scale: rounded up to whole blocks, or, sorted, to a
     *        power of two of at least @ref particle_sort_chunk; at least one
     *        block either way.
     */
    ALPHA_API uint32_t particle_emitter_capacity(uint32_t max_particles, float scale, bool sorted) noexcept;

    /**
     * @brief The share of each emitter's @c max_particles an effect keeps
     *        under a budget of @p max_particles for the whole effect (0: no
     *        budget): at most 1.
     */
    ALPHA_API float particle_effect_scale(const assets::particle_effect& effect, uint32_t max_particles) noexcept;
} // namespace rendering_engine
