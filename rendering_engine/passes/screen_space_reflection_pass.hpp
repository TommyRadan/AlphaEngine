// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <cstdint>

#include <core/math/vec4.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/passes/frame_resources.hpp>
#include <rendering_engine/passes/pass.hpp>

namespace rendering_engine
{
    /**
     * @brief Screen-space reflections: the lit materials trace each
     *        fragment's reflection through the view's previous frame and take
     *        what it meets in place of the reflection probes' specular.
     *
     * Two passes share the work. This one runs in the scene stage before
     * the scene pass and keeps, per view, the **reflection history**: an
     * rgba16f texture at the view's render size with its full mip chain,
     * holding in rgb the HDR scene colour as the view's previous frame left
     * the scene stage (lit, shadowed, with its transparent surfaces, before
     * fog, any post-processing or the editor's overlays) and in a the view
     * depth beneath it; each further level holds the average colour of the
     * texels it covers and the nearest of their depths. It publishes the
     * history and the traces' settings
     * (@ref gpu_screen_space_reflection_params, whose history flag says
     * whether the history holds the view's previous frame) as
     * @ref frame_resources::screen_space_reflections: the scene pass binds
     * the history in its per-frame group and writes the settings into its
     * per-frame block (@ref view_globals). The @ref reflection_history_pass then
     * records, after the scene stage, this frame's colour and depth into the
     * history and builds its chain (@c passes/screen_space_reflection_history.hlsl,
     * @c passes/screen_space_reflection_downsample.hlsl, a compute dispatch
     * of 8x8 workgroups per level), through the history source this pass
     * publishes with it.
     *
     * The lit materials (@c shaders/include/screen_space_reflections.hlsli)
     * project each fragment's reflection into the previous frame through its
     * view-projection, trace it through the history's depth chain
     * (@ref trace_screen_space_ray), and blend the colour at the hit, read
     * at the mip its roughness spreads it over, over the probes' and the
     * environment's specular by @ref screen_space_reflection_confidence.
     *
     * The history holds the previous frame only when the history pass
     * recorded the view's frame before this one, at the same size, and the
     * camera did not cut; on any other frame the materials trace nothing.
     * The settings are the view's @ref frame_context::post screen-space
     * reflections; the pass publishes nothing while they are inactive (the
     * default), without a camera or on a device without compute, and the
     * scene pass's settings then trace nothing. A reflection
     * probe's capture view traces none.
     */
    struct screen_space_reflection_pass : pass, screen_space_reflection_history_source
    {
        explicit screen_space_reflection_pass(gpu::device& device);
        ~screen_space_reflection_pass() override;

        screen_space_reflection_pass(const screen_space_reflection_pass&) = delete;
        screen_space_reflection_pass& operator=(const screen_space_reflection_pass&) = delete;

        // Decides whether the view's frame traces, follows the view's
        // size, writes the traces' record and publishes the history.
        void prepare(const frame_context& ctx) override;

        // Records nothing: the history pass records this frame's history.
        void record(gpu::command_encoder& encoder, const frame_context& ctx) override;

        void prepare_history(gpu::texture color, gpu::texture depth) override;
        void record_history(gpu::command_encoder& encoder) override;

        const char* name() const override
        {
            return builtin_passes::screen_space_reflections;
        }

        void declare_io(pass_io_builder& io) const override
        {
            // The scene colour and depth reach it through the history pass,
            // which reads them where the scene stage leaves them.
            io.write(frame_resources::screen_space_reflections);
        }

    private:
        struct view_state;

        gpu::device* m_device{nullptr};

        gpu::shader_module m_copy_shader{};
        gpu::shader_module m_downsample_shader{};
        gpu::bind_group_layout m_copy_layout{};
        gpu::bind_group_layout m_downsample_layout{};
        gpu::pipeline m_copy_pipeline{};
        gpu::pipeline m_downsample_pipeline{};

        // False on a device without compute or when a pipeline failed:
        // the pass then never runs.
        bool m_supported{false};

        // What the history pass records for the view being drawn, decided
        // by prepare().
        view_state* m_state{nullptr};
        uint32_t m_params_offset{0};
        uint64_t m_frame_index{0};
        core::math::vec4 m_lens{0.0f, 0.0f, 0.0f, 0.0f};
    };

    /**
     * @brief Records the view's frame into the reflection history of the
     *        @ref screen_space_reflection_pass once the scene stage has
     *        drawn, at the end of that stage.
     *
     * It records nothing on a frame the history was not published. It
     * declares side effects, since nothing this frame reads what it writes,
     * and hands the history the scene colour and depth it reads, so the
     * screen-space reflection pass, which runs before the scene pass draws
     * them, never reads them.
     *
     * Reads the scene depth in the view's convention: reversed, near 1 and
     * far 0 (view_depth.hpp).
     * The history keeps the view depth instead.
     */
    struct reflection_history_pass : pass
    {
        // Hands the history this frame's scene colour and depth.
        void prepare(const frame_context& ctx) override;

        void record(gpu::command_encoder& encoder, const frame_context& ctx) override;

        const char* name() const override
        {
            return builtin_passes::reflection_history;
        }

        void declare_io(pass_io_builder& io) const override
        {
            io.read(frame_resources::scene_color, gpu::resource_state::shader_read);
            io.read(frame_resources::scene_depth, gpu::resource_state::shader_read);
            io.read_optional(frame_resources::screen_space_reflections, gpu::resource_state::storage);
            io.side_effects();
        }
    };
} // namespace rendering_engine
