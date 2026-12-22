// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file surface_cache_capture_pass.hpp
 * @brief Captures the frame's surface cards into the surface cache
 *        (lighting/surface_cache.hpp), in the primary view after the scene
 *        pass, whose per-frame group and draws it draws them with, and
 *        lights a budget of them into its radiance atlas.
 */

#pragma once

#include <rendering_engine/lighting/surface_cache.hpp>
#include <rendering_engine/passes/frame_resources.hpp>
#include <rendering_engine/passes/pass.hpp>

namespace rendering_engine
{
    /**
     * @brief See the file comment; records nothing on a frame with no card to capture.
     *
     * A card's depth keeps its own convention, not a view's: near 0 and far 1
     * (@ref surface_card_projection), cleared to 1 and tested with less.
     */
    struct ALPHA_API surface_cache_capture_pass : pass
    {
        void prepare(const frame_context& ctx) override;
        void record(gpu::command_encoder& encoder, const frame_context& ctx) override;

        const char* name() const override
        {
            return builtin_passes::surface_cache_capture;
        }

        void declare_io(pass_io_builder& io) const override
        {
            io.read_optional(frame_resources::surface_cache);
            io.read(frame_resources::scene_view);
            // It draws into the cache's own atlas, which no pass of the
            // frame reads yet.
            io.side_effects();
        }

    private:
        surface_cache* m_cache{nullptr};
        bool m_runs{false};
    };

    /**
     * @brief Lights the frame's budget of the surface cache's cards into its
     *        radiance atlas (lighting/surface_cache_lighting.hpp), right
     *        after the capture pass, with the scene pass's lights and
     *        shadows; records nothing on a frame with no card to light.
     */
    struct ALPHA_API surface_cache_lighting_pass : pass
    {
        void prepare(const frame_context& ctx) override;
        void record(gpu::command_encoder& encoder, const frame_context& ctx) override;

        const char* name() const override
        {
            return builtin_passes::surface_cache_lighting;
        }

        void declare_io(pass_io_builder& io) const override
        {
            io.read_optional(frame_resources::surface_cache);
            io.read(frame_resources::scene_view);
            // It draws into the cache's own radiance atlas.
            io.side_effects();
        }

    private:
        surface_cache* m_cache{nullptr};
        bool m_runs{false};
    };
} // namespace rendering_engine
