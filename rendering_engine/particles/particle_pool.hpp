// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file particle_pool.hpp
 * @brief The renderer's share-out of its particle buffer among the playing
 *        effects, and the tables a frame's particle kernels and draws read.
 *
 * Every particle of every effect lives in one buffer of the renderer's
 * particle budget (@c graphics_settings::particle_budget). The pool gives
 * each emitter of each effect a range of it, in whole blocks of
 * @ref particle_block_size, as a ring the emitter's spawns go round, and
 * keeps the ring's head from frame to frame; each frame it packs the
 * emitters it simulates into the records, block list, sort chunks and
 * curve rows the kernels read. Nothing here touches a device, so the
 * share-out and the packing are tested without one.
 */

#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <unordered_map>
#include <vector>

#include <assets/particle_effect.hpp>
#include <core/export.hpp>
#include <core/math/vec4.hpp>
#include <rendering_engine/particles/packed_particles.hpp>
#include <rendering_engine/particles/particle_proxy.hpp>
#include <rendering_engine/resources/range_allocator.hpp>

namespace rendering_engine
{
    struct mesh_asset;
    struct texture_asset;

    /** @brief One emitter a frame draws: its record, and what the draw binds for it. */
    struct particle_draw
    {
        /** @brief The emitter's index in @ref particle_frame::emitters, which its indirect draw is numbered by. */
        uint32_t emitter{0};
        assets::particle_render_mode mode{assets::particle_render_mode::billboard};
        assets::particle_blend blend{assets::particle_blend::additive};
        bool sorted{false};
        /** @brief Its texture, or null for the soft dot. Valid while the frame records. */
        const texture_asset* texture{nullptr};
        /** @brief Its mesh, for a mesh emitter. Valid while the frame records. */
        const mesh_asset* mesh{nullptr};
    };

    /** @brief Everything a frame's particle kernels and draws read, as the pool packs it. */
    struct particle_frame
    {
        /** @brief The emitters simulated and drawn this frame. */
        std::vector<gpu_particle_emitter> emitters;
        /** @brief Every block of every emitter, emitter by emitter: (emitter, its first particle). */
        std::vector<std::array<uint32_t, 2>> blocks;
        /** @brief Every chunk of every sorted emitter: (emitter, chunk), the sort's workgroups. */
        std::vector<std::array<uint32_t, 2>> sort_chunks;
        /** @brief Two curve rows of @ref particle_curve_samples per emitter (see @ref bake_particle_curves). */
        std::vector<core::math::vec4> curves;
        /** @brief How each emitter draws, in the order the draw issues them. */
        std::vector<particle_draw> draws;
        /** @brief The most entries a sorted emitter orders this frame (0 for none). */
        uint32_t largest_sort{0};
        /** @brief The effects simulated this frame, and those that found no room in the pool. */
        uint32_t effects{0};
        uint32_t effects_without_room{0};

        /** @brief Empties every table. */
        void clear() noexcept;
    };

    /**
     * @brief Shares a buffer of @ref capacity particles among the playing
     *        effects and packs each frame's tables.
     *
     * An effect is placed the first frame its proxy is active: each of its
     * emitters gets a range of @ref particle_emitter_capacity particles
     * (its @c max_particles, scaled to the proxy's budget), first fit, and
     * keeps it while the proxy lives, active or not, so a hidden effect
     * comes back as it was. A proxy whose effect or budget changes is
     * placed again, its particles killed; one that bumps its clear
     * revision has its particles killed in place. An effect that finds no
     * room is skipped (and warned about once) until room frees up. A proxy
     * gone from the world gives its ranges back.
     */
    struct ALPHA_API particle_pool
    {
        /** @brief A pool of @p capacity particles, rounded down to whole blocks. */
        explicit particle_pool(uint32_t capacity);

        /**
         * @brief Places @p proxies (the world's particle effects, in creation
         *        order), moves each emitter's ring on by its spawns and packs
         *        the active effects' emitters into @p out, which it clears
         *        first. Call once a frame.
         */
        void build(std::span<const particle_proxy> proxies, particle_frame& out);

        /** @brief Particles the pool holds. */
        uint32_t capacity() const noexcept
        {
            return static_cast<uint32_t>(m_ranges.capacity());
        }

        /** @brief Particles the placed effects hold. */
        uint32_t used() const noexcept
        {
            return static_cast<uint32_t>(m_ranges.used());
        }

        /** @brief The effects placed in the pool. */
        size_t placed_effects() const noexcept;

    private:
        struct emitter_state
        {
            range_allocator::range range{};
            uint32_t head{0};
            uint32_t serial{0};
            bool reset{true};
        };

        struct effect_state
        {
            std::shared_ptr<const assets::particle_effect> effect;
            uint32_t max_particles{0};
            uint32_t clear_revision{0};
            std::vector<emitter_state> emitters;
            double time{0.0};
            bool placed{false};
            bool warned{false};
            uint64_t seen{0};
        };

        bool place(const particle_proxy& proxy, effect_state& state);
        void release(effect_state& state);

        range_allocator m_ranges;
        std::unordered_map<uint64_t, effect_state> m_effects;
        uint64_t m_build{0};
    };
} // namespace rendering_engine
