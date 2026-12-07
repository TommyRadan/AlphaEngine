// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "capture"

#include <runtime/frame_capture.hpp>

#include <alpha/config.hpp>
#include <assets/png_encode.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <core/profiler.hpp>
#include <core/time.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/texture.hpp>
#include <rendering_engine/renderer.hpp>
#include <rendering_engine/resources/texture_streamer.hpp>
#include <rendering_engine/resources/virtual_texture.hpp>
#include <runtime/engine_settings.hpp>
#include <runtime/scheduler.hpp>
#include <runtime/world_streaming.hpp>

#if ALPHA_WITH_SCRIPTING
#include <runtime/scripting/script_host.hpp>
#endif
#if ALPHA_WITH_NETWORKING
#include <runtime/networking.hpp>
#endif

#include <nlohmann/json.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

void runtime::frame_capture::init(const diagnostics_settings& settings)
{
    m_screenshot_path = settings.screenshot_path;
    m_screenshot_frame = settings.screenshot_frame != 0 ? settings.screenshot_frame : settings.frame_limit;
    if (!m_screenshot_path.empty() && m_screenshot_frame == 0)
    {
        LOG_WRN("--screenshot needs --screenshot-frame or --frames to know which frame to capture; none will be "
                "written");
        m_screenshot_path.clear();
    }

    m_stats_path = settings.stats_path;
    if (!m_stats_path.empty())
    {
        m_stats.open(core::os::utf8_path(m_stats_path), std::ios::out | std::ios::trunc);
        if (!m_stats)
        {
            LOG_ERR("Cannot open the statistics file '%s'", m_stats_path.c_str());
            m_stats_path.clear();
        }
    }

    m_trace_path = settings.trace_path;
#if !defined(ALPHAENGINE_PROFILING)
    if (!m_trace_path.empty())
    {
        LOG_WRN("--trace-out needs a build with the CPU profiler's zones (ALPHAENGINE_PROFILER); none will be "
                "written");
        m_trace_path.clear();
    }
#endif
}

void runtime::frame_capture::after_frame(unsigned int frame_number,
                                         rendering_engine::renderer& renderer,
                                         const rendering_engine::streaming_stats& streaming,
                                         const rendering_engine::virtual_texturing_stats& virtual_texturing,
                                         const scheduler& systems,
                                         const core::time& clock,
                                         double render_ms,
                                         [[maybe_unused]] const script_host* scripts,
                                         const world_streamer* world,
                                         [[maybe_unused]] const network_totals* network)
{
    if (m_stats.is_open())
    {
        nlohmann::json line;
        line["frame"] = frame_number;
        line["clock"] = {{"total", clock.total_time()}, {"delta", clock.unscaled_delta_time()}};

        nlohmann::json passes = nlohmann::json::array();
        for (const std::string& name : renderer.pass_names())
        {
            passes.push_back({{"name", name}, {"enabled", renderer.pass_enabled(name)}});
        }
        line["passes"] = std::move(passes);

        const rendering_engine::render_stats& stats = renderer.get_render_stats();
        line["draws"] = {
            {"scene_renderables", stats.scene_renderables},
            {"submitted", stats.submitted},
            {"culled", stats.culled},
            {"shadow_culled", stats.shadow_culled},
            {"local_shadow_culled", stats.local_shadow_culled},
            {"local_shadows", stats.local_shadows},
            {"local_shadows_dropped", stats.local_shadows_dropped},
            {"local_shadow_tiles_rendered", stats.local_shadow_tiles_rendered},
            {"local_shadow_tiles_kept", stats.local_shadow_tiles_kept},
            {"gpu_culled", stats.gpu_culled},
            {"gpu_triangles", stats.gpu_triangles},
            {"draw_calls", stats.draw_calls},
            {"pipeline_binds", stats.pipeline_binds},
            {"material_binds", stats.material_binds},
            {"instances", stats.instances},
            {"triangles", stats.triangles},
            {"lines", stats.lines},
            {"points", stats.points},
            {"vertices", stats.vertices},
        };
        line["lights"] = {
            {"local", stats.local_lights},
            {"local_culled", stats.local_lights_culled},
            {"local_dropped", stats.local_lights_dropped},
        };

        // The GPU particles, on a frame whose world holds particle effects:
        // the effects, those simulated and those without room, the emitters
        // simulated, the budget and what of it the effects hold, and the
        // live particles read back from a frame a few frames before.
        const rendering_engine::particle_stats& particles = renderer.get_particle_stats();
        if (particles.effects != 0)
        {
            line["particles"] = {
                {"effects", particles.effects},
                {"simulated", particles.simulated},
                {"without_room", particles.without_room},
                {"emitters", particles.emitters},
                {"budget", particles.budget},
                {"reserved", particles.reserved},
                {"alive", particles.alive},
            };
        }

        // Graphics pipeline variants compiled ahead of the draw so far, and
        // those compiled while this frame recorded (zero once warm-up is
        // over, a resize included).
        const rendering_engine::gpu::pipeline_compile_stats compiles = renderer.device().compile_stats();
        line["pipelines"] = {{"compiled_ahead", compiles.compiled_ahead},
                             {"compiled_while_recording", compiles.compiled_while_recording_this_frame}};

        // The device memory by category: render targets and other textures
        // with memory of their own, the heaps the frame graph's transients
        // share, mesh buffers and other buffers; and how much of the
        // device-local heaps the process uses against their budget.
        const rendering_engine::gpu::memory_usage memory = renderer.device().memory_stats();
        std::uint64_t device_local_usage = 0;
        std::uint64_t device_local_budget = 0;
        for (std::uint32_t i = 0; i < memory.heap_count; ++i)
        {
            if (memory.heaps[i].device_local)
            {
                device_local_usage += memory.heaps[i].usage;
                device_local_budget += memory.heaps[i].budget;
            }
        }
        line["memory"] = {{"render_target_bytes", memory.render_target_bytes},
                          {"texture_bytes", memory.texture_bytes},
                          {"heap_bytes", memory.heap_bytes},
                          {"mesh_bytes", memory.mesh_bytes},
                          {"buffer_bytes", memory.buffer_bytes},
                          {"device_local_usage_bytes", device_local_usage},
                          {"device_local_budget_bytes", device_local_budget}};

        // The texture streamer: the textures streaming, the bytes their
        // resident levels hold against the budget and what their demand
        // asks for, the reads in flight and the bytes uploaded this frame.
        line["streaming"] = {{"textures", streaming.textures},
                             {"resident_bytes", streaming.resident_bytes},
                             {"wanted_bytes", streaming.wanted_bytes},
                             {"budget_bytes", streaming.budget_bytes},
                             {"pending_reads", streaming.pending_reads},
                             {"uploaded_bytes", streaming.uploaded_bytes},
                             {"transitions", streaming.transitions}};

        // The virtual textures: the pages resident in the atlas against its
        // slots, the reads in flight, the pages uploaded this frame and the
        // distinct pages the latest feedback asked for.
        line["virtual_texturing"] = {{"textures", virtual_texturing.residency.textures},
                                     {"slots", virtual_texturing.residency.slots},
                                     {"resident_pages", virtual_texturing.residency.resident_pages},
                                     {"pending_pages", virtual_texturing.residency.pending_pages},
                                     {"evictions", virtual_texturing.residency.evictions},
                                     {"uploaded_pages", virtual_texturing.uploaded_pages},
                                     {"requested_pages", virtual_texturing.requested_pages}};

        // The Lua state's memory: the bytes it holds (garbage not yet
        // collected included) and the blocks it has allocated since it came
        // up, whose growth from one line to the next is the frame's count.
#if ALPHA_WITH_SCRIPTING
        if (scripts != nullptr)
        {
            const script_host::memory_stats script_memory = scripts->memory();
            line["scripting"] = {{"bytes", script_memory.bytes}, {"allocations", script_memory.allocations}};
        }
#endif

        // The network, while a server or client is open: the connections up,
        // the bandwidth sent and received over them, and their average round
        // trip and packet loss.
#if ALPHA_WITH_NETWORKING
        if (network != nullptr && (network->servers > 0 || network->clients > 0))
        {
            line["network"] = {{"servers", network->servers},
                               {"clients", network->clients},
                               {"connections", network->connections},
                               {"sent_kbps", network->sent_kbps},
                               {"received_kbps", network->received_kbps},
                               {"rtt_ms", network->rtt_ms},
                               {"packet_loss_percent", network->packet_loss_percent}};
        }
#endif

        // The streamed world, while one is loaded: the main-thread time its
        // update took (its "world_streaming" profiler zone), the cells
        // loaded and on their way in, the HLODs drawn, and the cells loaded
        // and unloaded since it loaded.
        if (world != nullptr && world->layout() != nullptr)
        {
            const world_streaming_stats& cells = world->stats();
            line["world"] = {{"ms", cells.last_ms},
                             {"loaded", cells.loaded},
                             {"pending", cells.pending},
                             {"hlods", cells.hlods},
                             {"peak_hlods", cells.peak_hlods},
                             {"cells_loaded", cells.cells_loaded},
                             {"cells_unloaded", cells.cells_unloaded}};
        }

        nlohmann::json stages = nlohmann::json::object();
        const auto& stage_timings = systems.stage_timings();
        for (std::size_t i = 0; i < stage_timings.size(); ++i)
        {
            stages[stage_name(static_cast<stage>(i))] = stage_timings[i].milliseconds;
        }
        nlohmann::json gpu_passes = nlohmann::json::object();
        const rendering_engine::gpu_profiler& profiler = renderer.get_gpu_profiler();
        for (const rendering_engine::gpu_pass_timing& timing : profiler.timings())
        {
            gpu_passes[timing.name] = timing.gpu_ms;
        }
        line["timing"] = {{"cpu_stages_ms", std::move(stages)},
                          {"cpu_render_ms", render_ms},
                          {"gpu_frame_ms", profiler.enabled() ? nlohmann::json(profiler.frame_gpu_ms()) : nullptr},
                          {"gpu_passes_ms", std::move(gpu_passes)}};

        m_stats << line.dump() << '\n';
        if (!m_stats)
        {
            LOG_ERR("Cannot write the statistics file '%s'", m_stats_path.c_str());
            m_stats.close();
        }
    }

    if (!m_screenshot_path.empty() && frame_number == m_screenshot_frame)
    {
        write_screenshot(renderer, frame_number);
    }
}

void runtime::frame_capture::write_screenshot(rendering_engine::renderer& renderer, unsigned int frame_number)
{
    namespace gpu = rendering_engine::gpu;

    const std::uint32_t width = renderer.ldr_color_width();
    const std::uint32_t height = renderer.ldr_color_height();
    gpu::texture_copy_region region{};
    region.width = width;
    region.height = height;
    std::vector<std::uint8_t> pixels(gpu::texture_region_bytes(gpu::texture_format::rgba8_unorm, region));
    if (width == 0 || height == 0 ||
        !renderer.device().read_texture(renderer.ldr_color_texture(), region, pixels.data(), pixels.size()))
    {
        LOG_ERR("Cannot read back frame %u for the screenshot", frame_number);
        return;
    }

    // Every target stores the top of its picture in row 0
    // (rendering_engine/gpu/coordinate_convention.hpp), so the rows come
    // back in the order a PNG stores them. The alpha channel is not part of
    // the picture and is made opaque.
    for (std::size_t i = 3; i < pixels.size(); i += 4)
    {
        pixels[i] = 255;
    }

    const std::vector<std::uint8_t> png = assets::encode_png_rgba8(pixels.data(), width, height);
    std::string error;
    if (!core::os::write_file(core::os::utf8_path(m_screenshot_path), png.data(), png.size(), &error))
    {
        LOG_ERR("Cannot write the screenshot '%s': %s", m_screenshot_path.c_str(), error.c_str());
        return;
    }
    LOG_INF("Wrote frame %u (%ux%u) to '%s'", frame_number, width, height, m_screenshot_path.c_str());
}

void runtime::frame_capture::quit()
{
    if (m_stats.is_open())
    {
        m_stats.flush();
        m_stats.close();
    }
#if defined(ALPHAENGINE_PROFILING)
    if (!m_trace_path.empty())
    {
        const core::profiler::capture recorded = core::profiler::snapshot();
        if (core::profiler::write_chrome_trace(recorded, core::os::utf8_path(m_trace_path)))
        {
            std::size_t zones = 0;
            for (const core::profiler::thread_capture& thread : recorded.threads)
            {
                zones += thread.zones.size();
            }
            LOG_INF("Wrote %zu profiler zones on %zu threads to '%s'",
                    zones,
                    recorded.threads.size(),
                    m_trace_path.c_str());
        }
        m_trace_path.clear();
    }
#endif
}
