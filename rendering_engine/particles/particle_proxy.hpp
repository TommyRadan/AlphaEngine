// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file particle_proxy.hpp
 * @brief What the renderer reads about one playing particle effect.
 */

#pragma once

#include <cstdint>
#include <memory>
#include <vector>

#include <assets/particle_effect.hpp>
#include <core/math/mat4.hpp>
#include <core/pool.hpp>
#include <rendering_engine/particles/particle_spawner.hpp>

namespace rendering_engine
{
    struct mesh_asset;
    struct particle_proxy;
    struct texture_asset;

    struct particle_proxy_tag;

    /** @brief Names a @ref particle_proxy in the @ref render_world that created it. */
    using particle_proxy_handle = core::pool_handle<particle_proxy_tag>;

    /** @brief One emitter's share of a frame: what it spawns and the controls it runs under. */
    struct particle_emitter_frame
    {
        /** @brief Particles the emitter spawns this frame. */
        uint32_t spawn_count{0};
        particle_emitter_controls controls{};
    };

    /**
     * @brief Everything the renderer reads about one particle effect: the
     *        effect, the textures and meshes its emitters draw with, where
     *        it is, and what each emitter spawns this frame.
     *
     * A plain copy owned by the @ref render_world, written by whoever
     * created it (a @c runtime::particle_component, through the world's
     * extraction step) before the frame renders; the renderer only reads
     * it. Its particles live on the GPU, in the renderer's particle system,
     * which keeps them under @ref id from the first frame the proxy is drawn
     * to the frame after it goes; a proxy that is not @ref active keeps
     * them, frozen and hidden.
     */
    struct particle_proxy
    {
        /**
         * @brief Names the proxy to the renderer, which keeps its particles
         *        under it: given by @c render_world::create_particle_effect,
         *        never the same twice in one world.
         */
        uint64_t id{0};

        /** @brief The effect; a proxy without one draws nothing. */
        std::shared_ptr<const assets::particle_effect> effect;

        /** @brief Each emitter's texture, by emitter index; null (or past the end) for the soft dot. */
        std::vector<std::shared_ptr<texture_asset>> textures;

        /** @brief Each emitter's mesh, by emitter index; an emitter that draws meshes and has none draws nothing. */
        std::vector<std::shared_ptr<mesh_asset>> meshes;

        /** @brief The effect's frame in the world this frame, and last frame (new particles spawn between the two). */
        core::math::mat4 world{};
        core::math::mat4 previous_world{};

        /** @brief Each emitter's spawns and controls this frame, by emitter index. */
        std::vector<particle_emitter_frame> emitters;

        /** @brief Seconds of game time the particles move on by this frame; 0 freezes them. */
        float delta_seconds{0.0f};

        /**
         * @brief The most live particles the effect keeps, shared among its
         *        emitters in proportion to their @c max_particles; 0 for the
         *        sum of their own.
         */
        uint32_t max_particles{0};

        /** @brief Varies the effect's random draws from other instances of it. */
        uint32_t seed{0};

        /** @brief Bumped to kill every live particle of the effect. */
        uint32_t clear_revision{0};

        /** @brief Whether the effect simulates and draws. */
        bool active{true};
    };
} // namespace rendering_engine
