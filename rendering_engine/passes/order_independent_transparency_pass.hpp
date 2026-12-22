// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/materials/pipeline_variant.hpp>
#include <rendering_engine/passes/frame_resources.hpp>
#include <rendering_engine/passes/pass.hpp>
#include <rendering_engine/passes/resource_store.hpp>

namespace rendering_engine
{
    namespace gpu
    {
        struct device;
    } // namespace gpu

    /**
     * @brief Weighted blended order-independent transparency (McGuire and
     *        Bavoil 2013): draws the transparent surfaces that blend
     *        order-independently into two targets of its own and composites
     *        them over the scene colour.
     *
     * The scene pass sets those surfaces (@ref material::draws_order_independent)
     * apart from its sorted list and hands them on with its view
     * (@ref scene_view_data::order_independent). This pass runs after the sky
     * and the clouds, so the surfaces lie over them, and before the particles.
     * It clears an accumulation target (@ref order_independent_accumulation_format)
     * and an optical depth target (@ref order_independent_optical_depth_format) to 0,
     * transients at the scene's resolution, and draws the surfaces into them through
     * their order-independent variants, tested against the scene depth without writing
     * it: each adds its colour and opacity, weighted by its depth and opacity, and its
     * optical depth, the negated logarithm of its transparency
     * (@c shaders/include/order_independent.hlsli), so the order they are drawn in does
     * not matter and intersecting surfaces blend without popping. A fullscreen composite
     * (@c shaders/passes/order_independent_composite.hlsl) then lays the weighted average
     * of their colours over the scene colour, covering it by one minus the product of
     * their transparencies, the exponential of the summed optical depth; a pixel none of
     * them covered is left alone. The maths is @c passes/order_independent_transparency.hpp,
     * shared with the unit tests.
     *
     * Draws nothing, and binds no target, on a frame without such a surface in
     * view or without a camera.
     *
     * Tests with @ref view_depth_compare against the scene depth: reversed,
     * near 1 and far 0 (view_depth.hpp).
     */
    struct order_independent_transparency_pass : pass
    {
        explicit order_independent_transparency_pass(gpu::device& device);
        ~order_independent_transparency_pass() override;

        order_independent_transparency_pass(const order_independent_transparency_pass&) = delete;
        order_independent_transparency_pass& operator=(const order_independent_transparency_pass&) = delete;

        // Finds this frame's order-independent surfaces through the scene
        // pass's view and, when there are any, the targets over the
        // view's transients and the scene depth, and the composite's group.
        void prepare(const frame_context& ctx) override;

        // Draws the surfaces into the targets, then composites them over
        // the scene colour.
        void record(gpu::command_encoder& encoder, const frame_context& ctx) override;

        const char* name() const override
        {
            return builtin_passes::order_independent_transparency;
        }

        void declare_io(pass_io_builder& io) const override
        {
            // The scene pass's view, through which the surfaces are drawn.
            io.read_optional(frame_resources::scene_view);
            // Tested against, never written, but attached and stored, so
            // declared on both sides as the skybox does: a later depth
            // consumer orders after this pass.
            io.read(frame_resources::scene_depth);
            io.write(frame_resources::scene_depth, gpu::resource_state::depth_write);
            // The composite blends over it in place.
            io.read(frame_resources::scene_color);
            io.write(frame_resources::scene_color, gpu::resource_state::render_target);
            // The two targets at the scene's resolution, which only this
            // pass uses.
            io.create(accumulation_transient, {order_independent_accumulation_format, 0, false});
            io.create(optical_depth_transient, {order_independent_optical_depth_format, 0, false});
        }

        // The names of the pass's transients.
        static constexpr const char* accumulation_transient = "order_independent_accumulation";
        static constexpr const char* optical_depth_transient = "order_independent_optical_depth";

    private:
        struct view_state;

        gpu::device* m_device{nullptr};

        gpu::shader_module m_vertex_shader{};
        gpu::shader_module m_composite_shader{};
        gpu::buffer m_vertex_buffer{};

        // The composite's group: {accumulation @0, optical depth @1}.
        gpu::bind_group_layout m_composite_layout{};
        gpu::pipeline m_composite_pipeline{};

        // What this view's record() draws with, picked by prepare().
        const order_independent_source* m_source{nullptr};
        gpu::render_target m_targets{};
        gpu::render_target m_scene_target{};
        gpu::bind_group m_composite_group{};

        bool m_draws{false};
    };
} // namespace rendering_engine
