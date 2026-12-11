// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <cstdint>
#include <fstream>
#include <string>

#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/gpu/types.hpp>

namespace core
{
    struct audio;
    struct time;
} // namespace core

namespace rendering_engine
{
    struct renderer;
    struct streaming_stats;
    struct virtual_texturing_stats;
} // namespace rendering_engine

namespace runtime
{
    struct diagnostics_settings;
    struct scene_manager;
    struct scheduler;
    struct script_host;
    class world_streamer;
    struct network_totals;

    /**
     * @brief Writes what the diagnostics settings ask of a run's rendered frames: a PNG of one frame
     *        (@c --screenshot, @c --screenshot-frame) and one JSON line of statistics per frame (@c --stats-out).
     *
     * Owned by @ref engine, which calls @ref after_frame once per rendered frame, right after the renderer. The
     * screenshot is the renderer's tonemapped LDR target (@c renderer::ldr_color_texture), read back synchronously,
     * so it waits for the GPU once. It is the primary view's picture at its output resolution, whatever the render
     * scale: the scene after the temporal upscaler's resolve (temporal AA, or FSR 2 upscaling the scene from the
     * render resolution) and the HDR post chain, before FXAA (which only copies it while the temporal upscaler
     * runs) and the UI and debug overlays. A screenshot path ending in @c .pfm writes a float image (a Portable
     * FloatMap, RGB, rows bottom to top) of the frame as composed instead: in HDR output the composition target the
     * display output pass encodes, the post chain with the UI and the tool overlays, gamma-2.2-encoded with 1 at SDR
     * white and highlights above it; otherwise the LDR target as above, in [0, 1].
     * Each statistics line holds the frame number, the clock, the render passes in recording order with their
     * enabled state, the renderer's draw statistics, and a @c timing object with the CPU time of every scheduler
     * stage and of the render call and the GPU time of every pass. Everything outside @c timing is reproducible
     * when the clock runs on a fixed frame time (@c --frame-time), which is what @c scripts/compare_capture.py
     * compares. A file that cannot be written is logged as an error and skipped.
     */
    class frame_capture
    {
    public:
        /** @brief Reads @p settings and opens the statistics file, if one is asked for. */
        void init(const diagnostics_settings& settings);

        /**
         * @brief Records rendered frame @p frame_number (1-based): its statistics line and, when it is the
         *        screenshot's frame, the screenshot.
         *
         * @param render_ms CPU time of the frame's @c renderer::render call, in milliseconds.
         * @param streaming What the texture streamer holds and did this frame.
         * @param virtual_texturing What the virtual texture system holds and did this frame (a
         *        @c virtual_texturing object, reported rather than compared, since it follows the I/O thread too).
         * @param scripts The script host, whose Lua state's memory the line records; null for none.
         * @param world The world streamer, whose cells and time the line records while it has a world (a
         *        @c world object, which @c scripts/compare_capture.py reports rather than compares); null for none.
         * @param network The network's totals, which the line records while a server or client is open (a
         *        @c network object, reported rather than compared too); null for none.
         * @param scenes The loaded scenes, whose foliage layers' draws the line records (a @c foliage object) while
         *        they have any; null for none.
         * @param audio The mixer, whose real and virtual voices the line records (an @c audio object, reported
         *        rather than compared, since voices end as the device plays them); null for none.
         */
        void after_frame(unsigned int frame_number,
                         rendering_engine::renderer& renderer,
                         const rendering_engine::streaming_stats& streaming,
                         const rendering_engine::virtual_texturing_stats& virtual_texturing,
                         const scheduler& systems,
                         const core::time& clock,
                         double render_ms,
                         const script_host* scripts,
                         const world_streamer* world,
                         const network_totals* network,
                         scene_manager* scenes,
                         const core::audio* audio);

        /**
         * @brief Flushes and closes the statistics file and writes the CPU profiler's trace, if one is asked for.
         *        Safe to call more than once.
         */
        void quit();

    private:
        void write_screenshot(rendering_engine::renderer& renderer, unsigned int frame_number);

        /** @brief Writes @p texture, @p width x @p height in @p format, as a PNG at @p path. */
        void write_png(rendering_engine::renderer& renderer,
                       rendering_engine::gpu::texture texture,
                       rendering_engine::gpu::texture_format format,
                       std::uint32_t width,
                       std::uint32_t height,
                       const std::string& path,
                       unsigned int frame_number);

        /** @brief Writes the float screenshot (a @c .pfm path) of @p frame_number. */
        void write_float_screenshot(rendering_engine::renderer& renderer, unsigned int frame_number);

        std::string m_screenshot_path;
        std::string m_generated_path;
        unsigned int m_screenshot_frame{0};
        std::ofstream m_stats;
        std::string m_stats_path;
        std::string m_trace_path;
    };
} // namespace runtime
