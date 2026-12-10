// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file particle_component.hpp
 * @brief Component that plays a particle effect from a node.
 */

#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <assets/particle_effect.hpp>
#include <core/export.hpp>
#include <core/math/dmat4.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec4.hpp>
#include <rendering_engine/particles/particle_proxy.hpp>
#include <rendering_engine/particles/particle_spawner.hpp>

namespace rendering_engine
{
    struct asset_cache;
    struct mesh_asset;
    struct render_world;
    struct texture_asset;
} // namespace rendering_engine

namespace runtime
{
    struct node;

    /**
     * @brief The particle effect the file at @p path holds, parsed once and
     *        shared while any holder keeps it, or null (logged) when the
     *        file does not read or parse. The effect remembers no path:
     *        callers keep the one they loaded it by.
     */
    ALPHA_API std::shared_ptr<const assets::particle_effect> load_particle_effect(const std::filesystem::path& path);

    /**
     * @brief Plays a particle effect (@c assets/particle_effect.hpp) from a
     *        node: a fire, a puff of smoke, a shower of sparks.
     *
     * Owns the effect, the textures and meshes its emitters draw with, a
     * @ref rendering_engine::particle_spawner per emitter and the effect's
     * parameter values, and the @ref rendering_engine::particle_proxy the
     * renderer simulates and draws the particles from, which lives in
     * @c owner.scene()->world() and is named by a handle. @ref on_attach
     * creates the proxy and @ref on_destroy, called before the component is
     * freed with the node (or removed), destroys it, and with it the
     * particles.
     *
     * The particles live on the GPU; the component decides what each
     * emitter spawns. The engine's @c particles system calls @ref advance
     * once a frame with the frame's game time, which moves every emitter's
     * spawner on (a paused game spawns nothing and freezes the particles),
     * and the render extraction hands the frame's spawns, the parameters'
     * controls, the node's world matrix this frame and last, and the time
     * the particles move on by to the proxy (@ref extract). The node
     * places the effect: its +Z is an emitter's up. A world-space emitter
     * leaves its particles where they spawned as the node moves, a local
     * one carries them with it; @ref on_active_changed hides and freezes
     * the particles with the node, which come back as they were.
     *
     * @ref play starts every emitter from the beginning (and @ref auto_play
     * does when the component is attached), @ref stop ends the spawning and
     * lets the live particles die, @ref clear kills them at once.
     * @ref is_alive tells whether the effect still spawns or a particle it
     * spawned may still live, so a one-shot effect's node can be destroyed
     * once it is false. @ref set_parameter drives the properties the
     * effect's bindings name; @ref max_particles holds the effect to a
     * budget of its own, shared among its emitters.
     *
     * Scene files save the effect by the path it was loaded from
     * (@ref effect_path), with @ref auto_play, @ref max_particles and
     * @ref seed; the textures and meshes the emitters name load through the
     * scene's asset cache with the effect.
     */
    struct ALPHA_API particle_component
    {
        /** @brief A component with no effect, which plays nothing until one is set. */
        particle_component() = default;

        /** @brief A component playing @p effect, given as an asset (no path to save it by). */
        explicit particle_component(std::shared_ptr<const assets::particle_effect> effect);

        /** @brief Creates the effect's proxy in @c owner.scene()->world(), and plays it with @ref auto_play. */
        void on_attach(node& owner);

        /** @brief Destroys the effect's proxy, and its particles. Called before the component is freed. */
        void on_destroy();

        /** @brief Hides and freezes the particles while the node is inactive. Called by @c node::set_active. */
        void on_active_changed(node& owner, bool active);

        /**
         * @brief Moves every emitter on by @p seconds of game time and adds
         *        what each spawns over them to the frame's spawns. Called
         *        by the engine's @c particles system once a frame.
         */
        void advance(double seconds);

        /**
         * @brief Writes the frame's spawns, controls, world matrices and
         *        time into the effect's proxy, then starts the next frame's
         *        count. Called once per frame by the render extraction; a
         *        component without a proxy does nothing.
         */
        void extract(const node& owner);

        /**
         * @brief Loads the effect at @p path (@ref load_particle_effect),
         *        its textures and meshes through @p cache, and keeps
         *        @p path to save it by; an empty path clears the effect.
         *
         * @return false, leaving the effect as it was, when the file does
         *         not load (logged). An emitter's texture or mesh that does
         *         not load draws without it (logged).
         */
        bool set_effect(const std::string& path, rendering_engine::asset_cache* cache);

        /**
         * @brief Plays @p effect, an effect the caller loaded, saved by
         *        @p path (empty: the effect is not saved), with the
         *        emitters' textures and meshes loaded through @p cache when
         *        there is one.
         */
        void set_effect(std::shared_ptr<const assets::particle_effect> effect,
                        std::string path = {},
                        rendering_engine::asset_cache* cache = nullptr);

        /** @brief The effect, or null for none. */
        const std::shared_ptr<const assets::particle_effect>& effect() const noexcept
        {
            return m_effect;
        }

        /** @brief The path the effect was loaded from, or empty when it has none or was given as an asset. */
        const std::string& effect_path() const noexcept
        {
            return m_effect_path;
        }

        /**
         * @brief Sets @p emitter's texture and mesh to assets the caller
         *        loaded, in place of what its effect names (null: none).
         */
        void set_emitter_assets(size_t emitter,
                                std::shared_ptr<rendering_engine::texture_asset> texture,
                                std::shared_ptr<rendering_engine::mesh_asset> mesh = nullptr);

        /** @brief Starts every emitter from the beginning of its first cycle; live particles carry on. */
        void play();

        /** @brief Stops every emitter's spawning; live particles carry on until they die. */
        void stop();

        /** @brief Kills every live particle; the emitters go on spawning as they were. */
        void clear();

        /** @brief Whether an emitter is between @ref play and @ref stop and has cycles left to run. */
        bool is_playing() const noexcept;

        /** @brief Whether an emitter is playing or a particle it spawned may still live. */
        bool is_alive() const noexcept;

        /** @brief Whether the effect plays as the component is attached (default true). */
        bool auto_play() const noexcept
        {
            return m_auto_play;
        }

        /** @brief Sets whether the effect plays as the component is attached. */
        void set_auto_play(bool value) noexcept
        {
            m_auto_play = value;
        }

        /**
         * @brief The most live particles the effect keeps, shared among its
         *        emitters in proportion to their own @c max_particles; 0
         *        (the default) for the sum of their own.
         */
        uint32_t max_particles() const noexcept
        {
            return m_max_particles;
        }

        /**
         * @brief Sets the effect's budget (see @ref max_particles); a change
         *        places the effect again in the renderer, its live
         *        particles killed.
         */
        void set_max_particles(uint32_t value) noexcept
        {
            m_max_particles = value;
        }

        /** @brief Varies this instance's random draws from other instances of the effect (default 0). */
        uint32_t seed() const noexcept
        {
            return m_seed;
        }

        /** @brief Sets the seed (see @ref seed). */
        void set_seed(uint32_t value) noexcept
        {
            m_seed = value;
        }

        /**
         * @brief Sets the number parameter @p name, which scales the
         *        properties bound to it.
         *
         * @return false when the effect has no number parameter of that name.
         */
        bool set_parameter(std::string_view name, float value);

        /**
         * @brief Sets the vector (xyz) or colour (xyzw) parameter @p name.
         *
         * @return false when the effect has no vector or colour parameter of
         *         that name.
         */
        bool set_parameter(std::string_view name, const core::math::vec4& value);

        /**
         * @brief The value of parameter @p name (a number in x, a vector in
         *        xyz, a colour in xyzw), or empty when the effect has none
         *        of that name.
         */
        std::optional<core::math::vec4> parameter(std::string_view name) const;

        /** @brief Sets every parameter back to the effect's defaults. */
        void reset_parameters();

        /** @brief The effect's proxy in its scene's world; invalid until attached. */
        rendering_engine::particle_proxy_handle proxy() const noexcept
        {
            return m_proxy;
        }

    private:
        // Makes the spawners, the parameters and the frame's spawn counts
        // for the effect, and loads its emitters' assets through @p cache.
        void adopt_effect(rendering_engine::asset_cache* cache);

        std::shared_ptr<const assets::particle_effect> m_effect;
        std::string m_effect_path;
        std::vector<std::shared_ptr<rendering_engine::texture_asset>> m_textures;
        std::vector<std::shared_ptr<rendering_engine::mesh_asset>> m_meshes;
        std::vector<rendering_engine::particle_spawner> m_spawners;
        std::vector<core::math::vec4> m_parameters;

        // What each emitter spawned, and the game time that passed, since
        // the last extraction.
        std::vector<uint32_t> m_spawns;
        double m_pending_seconds{0.0};

        bool m_auto_play{true};
        uint32_t m_max_particles{0};
        uint32_t m_seed{0};
        uint32_t m_clear_revision{0};

        // The world the proxy lives in (the owning scene's) and the proxy.
        rendering_engine::render_world* m_world{nullptr};
        rendering_engine::particle_proxy_handle m_proxy{};

        // The node's world matrix at the last extraction, which new
        // particles spawn between it and this frame's.
        core::math::dmat4 m_previous_world{1.0};
        bool m_has_previous_world{false};
    };
} // namespace runtime
