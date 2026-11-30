// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <array>
#include <vector>

#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/passes/frame_resources.hpp>
#include <rendering_engine/passes/pass.hpp>
#include <rendering_engine/passes/transient_pool.hpp>
#include <rendering_engine/post_settings.hpp>

namespace rendering_engine
{
    /**
     * @brief Adds an HDR bloom glow to the scene-colour target before
     *        tonemap.
     *
     * Runs entirely on the existing @c rgba16f scene target produced by
     * @ref scene_pass and slots into the post chain between it and
     * @ref tonemap_pass. The effect is the classic threshold →
     * downsample/blur → upsample/composite pipeline:
     *
     *  1. A bright-pass extracts pixels above @c bloom_threshold (with a
     *     soft knee) from the scene colour into a half-resolution target.
     *  2. A pyramid of progressively smaller mips is blurred with a
     *     separable Gaussian — a horizontal then a vertical pass per
     *     level — so each level both blurs and downsamples its input.
     *  3. Every blurred mip is additively composited back into the HDR
     *     scene target, the smaller (wider-spread) levels weighted lower.
     *     Linear sampling upscales each mip to full resolution as it is
     *     composited, so the downsample chain doubles as the upsample
     *     chain.
     *
     * Because the composite writes straight into the scene-colour target
     * the subsequent @ref tonemap_pass needs no changes: it maps the
     * bloomed HDR result to LDR exactly as before. While
     * @ref motion_blur_pass runs, "the scene colour" is its blurred copy:
     * the pass reads and composites into whichever image
     * @ref frame_resources::scene_color holds when it prepares. Every pass
     * uses the
     * shared fullscreen-triangle pattern (depth off, no culling, no
     * vertex buffers beyond the @ref fullscreen_triangle_vertices).
     *
     * The bright-pass target and the pyramid's textures are the frame
     * graph's transients, half resolution and down by a power of two per
     * level. The threshold / knee and the per-level composite weights are
     * baked into per-stage UBOs when the pyramid is built (whenever the
     * graph hands the pass new transients, from whichever
     * @ref bloom_settings were last applied) and are live-tunable: @ref record compares
     * @ref frame_context::post's @c bloom fields against what it last
     * uploaded and rewrites only the UBO(s) a changed field affects. The
     * blur offsets stay static — they depend only on the target
     * dimensions, mirroring the way @ref fxaa_pass bakes its edge step.
     * @ref bloom_settings::enabled early-outs @ref record entirely,
     * leaving the HDR scene colour it would have brightened untouched,
     * rather than removing the pass from the pass list.
     */
    struct bloom_pass : pass
    {
        // A zero @p width or @p height leaves the pass off. The HDR image the bright-pass samples
        // is not a constructor input: it is looked up every frame
        // (@ref frame_resources::scene_color: the scene colour, or motion
        // blur's output while that runs), and the threshold bind group is
        // (re)built whenever that handle differs from the one it was last
        // built against. The composite target is the same image's target.
        bloom_pass(gpu::device& device, uint32_t width, uint32_t height);
        ~bloom_pass() override;

        bloom_pass(const bloom_pass&) = delete;
        bloom_pass& operator=(const bloom_pass&) = delete;

        // Decides whether the frame blooms, rewrites the UBO(s) a changed
        // setting affects and rebinds the HDR input when its handle changed.
        void prepare(const frame_context& ctx) override;

        void record(gpu::command_encoder& encoder, const frame_context& ctx) override;

        const char* name() const override
        {
            return builtin_passes::bloom;
        }

        // Reads and composites into the scene colour, and creates the
        // bright-pass target and the blur pyramid as transients only this
        // pass uses.
        void declare_io(pass_io_builder& io) const override;

    private:
        // The device this pass creates its resources on and releases them
        // through; handed in by the renderer and outlives the pass.
        gpu::device* m_device{nullptr};

        // One mip of the blur pyramid. @c horizontal holds the result of
        // the horizontal Gaussian (and the implicit downsample from the
        // previous level); @c vertical holds the fully blurred mip that
        // feeds both the next level and the composite.
        struct bloom_level
        {
            // Targets over the level's two transients.
            transient_target horizontal{};
            transient_target vertical{};

            gpu::buffer blur_horizontal_ubo{};
            gpu::buffer blur_vertical_ubo{};
            gpu::buffer weight_ubo{};

            gpu::bind_group blur_horizontal_bind_group{};
            gpu::bind_group blur_vertical_bind_group{};
            gpu::bind_group composite_bind_group{};

            uint32_t width{0};
            uint32_t height{0};
        };

        gpu::shader_module m_vertex_shader{};
        gpu::shader_module m_threshold_shader{};
        gpu::shader_module m_blur_shader{};
        gpu::shader_module m_composite_shader{};

        gpu::buffer m_vertex_buffer{};

        // One shared {texture @0, uniform_buffer @1} layout backs every
        // stage's pipeline and bind group — the bright-pass, both blur
        // directions and the composite all read a single input texture
        // plus a small params UBO.
        gpu::bind_group_layout m_io_layout{};

        gpu::pipeline m_threshold_pipeline{};
        gpu::pipeline m_blur_pipeline{};
        gpu::pipeline m_composite_pipeline{};

        // Half-resolution bright-pass output; also the input to mip 0.
        transient_target m_bright{};
        gpu::buffer m_threshold_ubo{};
        gpu::bind_group m_threshold_bind_group{};

        // The HDR texture @ref m_threshold_bind_group was built against;
        // invalid until the first prepare() builds the group.
        gpu::texture m_bound_scene_color{};

        std::vector<bloom_level> m_levels;

        // Resource helpers shared by every stage: a static vec4 params UBO,
        // and a {texture @0, ubo @1} bind group on @ref m_io_layout.
        gpu::buffer create_params_ubo(const std::array<float, 4>& values) const;
        gpu::bind_group create_bind_group(gpu::texture input, gpu::buffer ubo) const;

        // Follows the frame graph's bright-pass and pyramid transients;
        // true when every one is there. Builds the per-level UBOs and
        // bind groups over them when a texture changed (a resize, a
        // change to the list), the first frame included.
        bool follow_pyramid(const transient_pool& transients);

        // Builds the per-level UBOs and bind groups over the levels'
        // transients. Expects them released.
        void create_pyramid();

        // Releases what create_pyramid built, bind groups first.
        void release_pyramid();

        // Rebuild the threshold bind group against @p scene_color (this
        // frame's HDR image) and the threshold UBO, remembering the handle
        // in @ref m_bound_scene_color.
        void rebuild_threshold_bind_group(gpu::texture scene_color);

        // The bloom_settings currently baked into m_threshold_ubo and every
        // level's weight_ubo. Starts at the struct's own compiled-in
        // defaults, so a caller that never touches frame_context::post
        // sees those. create_pyramid bakes the UBOs from this (so a
        // rebuild bakes whatever was last applied, not the compiled-in
        // defaults) and record() updates it as it rewrites a
        // UBO.
        bloom_settings m_settings{};

        // Rewrites m_threshold_ubo from {threshold, knee}; called from
        // prepare() whenever either differs from m_settings.
        void write_threshold_ubo(float threshold, float knee);

        // Rewrites every level's weight_ubo from strength; called from
        // prepare() whenever it differs from m_settings.
        void write_weights(float strength);

        // False when the backbuffer dimensions are degenerate (no
        // settings, zero-sized window); record() then no-ops so the scene
        // target passes straight through to tonemap.
        bool m_enabled{false};

        // Whether this frame's record() draws (the pass is live and bloom
        // is enabled), decided by prepare().
        bool m_draws{false};

        // The HDR target the composite blends into this frame, looked up
        // by prepare().
        gpu::render_target m_target{};
    };
} // namespace rendering_engine
