// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file particle_spawner.hpp
 * @brief The CPU side of an emitter: when it spawns particles and how
 *        many, and the values its effect's parameters give its properties.
 *
 * The particles themselves live on the GPU (see particle_system.hpp); the
 * CPU decides only how many each emitter spawns a frame, from its rate,
 * its bursts and its cycle, and hands the count to the renderer through
 * the effect's @ref particle_proxy. Nothing here touches a device, so the
 * schedule is tested without one.
 */

#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include <assets/particle_effect.hpp>
#include <core/export.hpp>
#include <core/math/vec3.hpp>
#include <core/math/vec4.hpp>

namespace rendering_engine
{
    /**
     * @brief What an effect's parameters make of one emitter's properties
     *        this frame (see @c assets::particle_property): a scale per
     *        number property, a colour the particles are multiplied by and,
     *        when a vector parameter is bound, where the attractors are.
     */
    struct particle_emitter_controls
    {
        float rate{1.0f};
        float burst{1.0f};
        float lifetime{1.0f};
        float speed{1.0f};
        float size{1.0f};
        float gravity{1.0f};
        float drag{1.0f};
        float wind{1.0f};
        float noise{1.0f};
        float attractor{1.0f};
        core::math::vec4 color{1.0f};
        /** @brief Whether @ref attractor_position replaces the attractors' own positions. */
        bool attractor_position_set{false};
        /** @brief Where every attractor of the emitter is, in the effect's frame. */
        core::math::vec3 attractor_position{0.0f, 0.0f, 0.0f};

        bool operator==(const particle_emitter_controls&) const = default;
    };

    /**
     * @brief The controls @p emitter's bindings make of @p parameters, the
     *        effect's parameter values by index (a number in x, a vector in
     *        xyz, a colour in xyzw); a binding to a parameter past the span
     *        is ignored. A number parameter scales its property (negative
     *        values count as 0), a colour parameter is the colour and a
     *        vector parameter the attractors' position.
     */
    ALPHA_API particle_emitter_controls resolve_particle_controls(const assets::particle_emitter& emitter,
                                                                  std::span<const core::math::vec4> parameters);

    /**
     * @brief The default values of @p effect's parameters, by index, as
     *        @ref resolve_particle_controls reads them.
     */
    ALPHA_API void default_particle_parameters(const assets::particle_effect& effect,
                                               std::vector<core::math::vec4>& out);

    /**
     * @brief When one emitter spawns: its clock since @ref play, its cycles
     *        and bursts, and whether the particles it spawned may still be
     *        alive.
     *
     * Time runs only through @ref advance, on the game's clock, so a
     * paused game spawns nothing. The emitter waits its @c start_delay,
     * then spawns @c rate particles a second (the fraction carried to the
     * next step, so a low rate still spawns on time) and each burst at its
     * times into the cycle, through one cycle of @c duration or, looping,
     * through every cycle until @ref stop. A step that spans cycle
     * boundaries counts every burst it passes.
     */
    struct ALPHA_API particle_spawner
    {
        /** @brief Starts the emitter from the beginning of its first cycle; live particles carry on. */
        void play() noexcept;

        /** @brief Stops spawning; live particles carry on until they die. */
        void stop() noexcept;

        /** @brief Forgets the live particles, as the renderer kills them; spawning goes on. */
        void clear() noexcept;

        /**
         * @brief Moves the clock on by @p dt seconds and returns how many
         *        particles @p emitter spawns over them, under @p controls
         *        (the rate and burst scales, and the lifetime scale the new
         *        particles live by), at most its @c max_particles.
         */
        uint32_t advance(const assets::particle_emitter& emitter,
                         double dt,
                         const particle_emitter_controls& controls = {}) noexcept;

        /** @brief Whether the emitter is between @ref play and @ref stop and has cycles left to run. */
        bool emitting(const assets::particle_emitter& emitter) const noexcept;

        /** @brief Whether the emitter is @ref emitting or a particle it spawned may still live. */
        bool alive(const assets::particle_emitter& emitter) const noexcept;

        /** @brief Seconds since @ref play, the start delay included. */
        double time() const noexcept
        {
            return m_time;
        }

    private:
        double m_time{0.0};
        // The fraction of a particle the rate owes the next step.
        double m_carry{0.0};
        // How long the last particle spawned may live on.
        double m_live_remaining{0.0};
        bool m_playing{false};
    };
} // namespace rendering_engine
