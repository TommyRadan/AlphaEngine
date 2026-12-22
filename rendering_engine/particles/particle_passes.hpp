// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file particle_passes.hpp
 * @brief The passes that run the renderer's GPU particles: their
 *        simulation and their drawing (see particle_system.hpp).
 *
 * Neither pass owns a GPU resource: both take the renderer's
 * @ref particle_system from @ref frame_resources::particles, which the
 * renderer publishes at the top of every view, and record through it.
 */

#pragma once

#include <rendering_engine/passes/frame_resources.hpp>
#include <rendering_engine/passes/pass.hpp>

namespace rendering_engine
{
    /**
     * @brief Moves the frame's particles on, once a frame, in the first
     *        view that runs it (@ref particle_system::begin_simulation).
     *
     * Placed after the light clusters at the head of the scene stage. It
     * binds buffers alone and reads only what the renderer published and
     * earlier frames wrote, so while async compute is on the frame graph
     * records it into an async compute encoder of its own, overlapping the
     * shadow passes and the depth pre-pass, and the particle pass's
     * submission waits for it.
     */
    struct particle_simulation_pass : pass
    {
        void prepare(const frame_context& ctx) override;
        void record(gpu::command_encoder& encoder, const frame_context& ctx) override;

        const char* name() const override
        {
            return builtin_passes::particle_simulation;
        }

        void declare_io(pass_io_builder& io) const override
        {
            io.read(frame_resources::particles);
            io.read_optional(frame_resources::global_distance_field);
            io.write(frame_resources::particles);
            io.async_compute();
        }

    private:
        particle_system* m_system{nullptr};
        bool m_runs{false};
    };

    /**
     * @brief Bounces the frame's particles off the global distance field,
     *        before the particle pass, in the view that simulated them
     *        (@ref particle_system::begin_field_collision).
     *
     * It reads the field's levels, which the frame composes on the graphics
     * queue, so unlike the simulation it does not run on the async compute
     * queue; it records nothing on a frame without a ready field or an
     * emitter that collides with it.
     */
    struct particle_field_collision_pass : pass
    {
        void prepare(const frame_context& ctx) override;
        void record(gpu::command_encoder& encoder, const frame_context& ctx) override;

        const char* name() const override
        {
            return builtin_passes::particle_field_collision;
        }

        void declare_io(pass_io_builder& io) const override
        {
            io.read(frame_resources::particles);
            io.read_optional(frame_resources::global_distance_field);
            io.write(frame_resources::particles);
        }

    private:
        particle_system* m_system{nullptr};
        bool m_runs{false};
    };

    /**
     * @brief Culls, sorts and draws the view's particles over the scene
     *        colour, after the sky and the clouds
     *        (@ref particle_system::prepare_view).
     *
     * It reads the scene depth, for the soft fade and the depth test of the
     * draws and, in the primary view, for the next frame's collisions, the
     * scene pass's per-frame group, whose lights a lit emitter is shaded by,
     * and the light clusters it lists them in. The depth is in the view's
     * convention: reversed, near 1 and far 0 (view_depth.hpp).
     */
    struct particle_pass : pass
    {
        void prepare(const frame_context& ctx) override;
        void record(gpu::command_encoder& encoder, const frame_context& ctx) override;

        const char* name() const override
        {
            return builtin_passes::particles;
        }

        void declare_io(pass_io_builder& io) const override
        {
            io.read(frame_resources::particles);
            io.read(frame_resources::scene_depth, gpu::resource_state::shader_read);
            io.read_optional(frame_resources::scene_view);
            io.read_optional(frame_resources::light_clusters);
            io.read(frame_resources::scene_color);
            io.write(frame_resources::scene_color, gpu::resource_state::render_target);
        }

    private:
        particle_system* m_system{nullptr};
        bool m_draws{false};
    };
} // namespace rendering_engine
