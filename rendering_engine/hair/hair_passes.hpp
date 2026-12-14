// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file hair_passes.hpp
 * @brief The passes that draw strand hair through the @ref hair_renderer
 *        the renderer publishes (@ref frame_resources::hair_draws).
 */

#pragma once

#include <rendering_engine/passes/frame_resources.hpp>
#include <rendering_engine/passes/pass.hpp>

namespace rendering_engine
{
    /**
     * @brief In the shadow stage, after the cascades are drawn: draws the casting hair's depth into the
     *        directional light's active cascades, and hands the shadow on.
     */
    struct hair_shadow_pass : pass
    {
        void prepare(const frame_context& ctx) override;
        void record(gpu::command_encoder& encoder, const frame_context& ctx) override;

        const char* name() const override
        {
            return builtin_passes::hair_shadow;
        }

        void declare_io(pass_io_builder& io) const override
        {
            io.read_optional(frame_resources::hair_draws);
            io.read(frame_resources::directional_shadow);
            io.write(frame_resources::directional_shadow);
        }

    private:
        hair_renderer* m_renderer{nullptr};
        const directional_shadow_data* m_shadow{nullptr};
    };

    /**
     * @brief In the scene stage, before the sky: draws each hair's deep opacity map and then the hair into the
     *        scene colour and depth, with the scene pass's per-frame group.
     */
    struct hair_pass : pass
    {
        void prepare(const frame_context& ctx) override;
        void record(gpu::command_encoder& encoder, const frame_context& ctx) override;

        const char* name() const override
        {
            return builtin_passes::hair;
        }

        void declare_io(pass_io_builder& io) const override
        {
            io.read_optional(frame_resources::hair_draws);
            io.read_optional(frame_resources::scene_view);
            io.read_optional(frame_resources::light_clusters);
            io.read_optional(frame_resources::directional_shadow);
            io.read(frame_resources::scene_color);
            io.write(frame_resources::scene_color, gpu::resource_state::render_target);
            io.read(frame_resources::scene_depth);
            io.write(frame_resources::scene_depth, gpu::resource_state::depth_write);
        }

    private:
        hair_renderer* m_renderer{nullptr};
        bool m_draws{false};
    };
} // namespace rendering_engine
