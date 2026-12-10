// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "capture"

#include <runtime/frame_capture.hpp>

#include <alpha/config.hpp>
#include <assets/png_encode.hpp>
#include <core/log.hpp>
#include <core/math/half.hpp>
#include <core/os/os.hpp>
#include <core/profiler.hpp>
#include <core/time.hpp>
#include <rendering_engine/display_output.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>
#include <rendering_engine/gpu/texture.hpp>
#include <rendering_engine/lighting/global_distance_field_volume.hpp>
#include <rendering_engine/lighting/surface_cache.hpp>
#include <rendering_engine/renderer.hpp>
#include <rendering_engine/resources/texture_streamer.hpp>
#include <rendering_engine/resources/virtual_texture.hpp>
#include <runtime/components/foliage_component.hpp>
#include <runtime/engine_settings.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scheduler.hpp>
#include <runtime/world_streaming.hpp>

#if ALPHA_WITH_SCRIPTING
#include <runtime/scripting/script_host.hpp>
#endif
#if ALPHA_WITH_NETWORKING
#include <runtime/networking.hpp>
#endif
#if ALPHA_WITH_AUDIO
#include <core/audio/audio.hpp>
#endif

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

void runtime::frame_capture::init(const diagnostics_settings& settings)
{
    m_screenshot_path = settings.screenshot_path;
    m_generated_path = settings.screenshot_generated_path;
    m_screenshot_frame = settings.screenshot_frame != 0 ? settings.screenshot_frame : settings.frame_limit;
    if ((!m_screenshot_path.empty() || !m_generated_path.empty()) && m_screenshot_frame == 0)
    {
        LOG_WRN("--screenshot needs --screenshot-frame or --frames to know which frame to capture; none will be "
                "written");
        m_screenshot_path.clear();
        m_generated_path.clear();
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
                                         [[maybe_unused]] const network_totals* network,
                                         scene_manager* scenes,
                                         [[maybe_unused]] const core::audio* audio)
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
            {"gpu_instances", stats.gpu_instances},
            {"gpu_instances_culled", stats.gpu_instances_culled},
            {"gpu_animated_instances", stats.gpu_animated_instances},
            {"gpu_animated_instances_culled", stats.gpu_animated_instances_culled},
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

        // The global distance field, while it runs: the memory of its
        // clipmap and its atlas, the fields and bricks the atlas holds, the
        // instances it was composed from, the chunks left to compose (and
        // of them those that hold nothing of their chunk yet) and the
        // levels ready.
        if (const rendering_engine::global_distance_field_volume* field = renderer.global_distance_field())
        {
            std::uint32_t ready = 0;
            for (std::uint32_t level = 0; level < rendering_engine::global_distance_field_levels; ++level)
            {
                ready += field->plan().ready(level) ? 1 : 0;
            }
            line["distance_fields"] = {
                {"memory_bytes", field->memory_bytes()},
                {"fields", field->atlas().fields()},
                {"bricks", field->atlas().used_bricks()},
                {"instances", field->instance_count()},
                {"pending_chunks", field->plan().pending_chunks()},
                {"missing_chunks", field->plan().missing_chunks()},
                {"ready_levels", ready},
            };
        }
        // Frame generation, while it runs: the images the frame presented, 2
        // when it presented a generated one before its own.
        if (renderer.frame_generation_active())
        {
            line["frame_generation"] = {
                {"presented", renderer.last_frame_presents()},
                {"rendered_frames", renderer.rendered_frames()},
                {"presented_frames", renderer.presented_frames()},
            };
        }
        // The surface cache of dynamic global illumination, while it runs.
        if (const rendering_engine::surface_cache* cache = renderer.surface_cache())
        {
            const rendering_engine::surface_cache_counts counts = cache->plan().counts();
            line["surface_cache"] = {
                {"memory_bytes", cache->memory_bytes()},
                {"instances", counts.instances},
                {"cards", counts.cards},
                {"texels", counts.texels},
                {"pending_cards", counts.pending},
                {"captured", cache->captured()},
                {"lit", cache->lit()},
                {"without_room", counts.without_room},
            };
        }

        // Graphics pipeline variants compiled ahead of the draw so far, and
        // those compiled while this frame recorded (zero once warm-up is
        // over, a resize included).
        const rendering_engine::gpu::pipeline_compile_stats compiles = renderer.device().compile_stats();
        line["pipelines"] = {{"compiled_ahead", compiles.compiled_ahead},
                             {"compiled_while_recording", compiles.compiled_while_recording_this_frame}};

        // The shader compiles so far the caches served (the disk cache, the binary store and of it the layer shared
        // with other machines) and those that ran the compiler (gpu/shader_compiler.hpp).
        const rendering_engine::gpu::shader_cache_stats shaders = rendering_engine::gpu::shader_cache_statistics();
        line["shaders"] = {{"hits", shaders.hits},
                           {"misses", shaders.misses},
                           {"store_hits", shaders.store_hits},
                           {"shared_hits", shaders.shared_hits}};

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
        // The streamed meshes' cluster pages, while any streams.
        if (streaming.cluster_meshes != 0)
        {
            line["streaming"]["clusters"] = {{"meshes", streaming.cluster_meshes},
                                             {"resident_bytes", streaming.cluster_resident_bytes},
                                             {"budget_bytes", streaming.cluster_budget_bytes},
                                             {"resident_pages", streaming.cluster_resident_pages},
                                             {"loading_pages", streaming.cluster_loading_pages},
                                             {"missing_pages", streaming.cluster_missing_pages},
                                             {"uploaded_pages", streaming.cluster_uploaded_pages},
                                             {"released_pages", streaming.cluster_released_pages}};
        }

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

        // The mixer's voices: those it plays and those virtual, silent until
        // one is important enough.
#if ALPHA_WITH_AUDIO
        if (audio != nullptr)
        {
            const core::audio_voice_counts voices = audio->voice_counts();
            line["audio"] = {{"real", voices.real}, {"virtual", voices.virtualized}};
        }
#endif

        // The streamed world, while one is loaded: the main-thread time its
        // update took (its "world_streaming" profiler zone), the cells
        // loaded and on their way in, the HLODs drawn, and the cells loaded
        // and unloaded since it loaded, and each grid's time and cells.
        if (world != nullptr && world->layout() != nullptr)
        {
            const world_streaming_stats& cells = world->stats();
            line["world"] = {{"ms", cells.last_ms},
                             {"loaded", cells.loaded},
                             {"activated", cells.activated},
                             {"sources", cells.sources},
                             {"parts", cells.parts},
                             {"parts_activated", cells.parts_activated},
                             {"pending", cells.pending},
                             {"hlods", cells.hlods},
                             {"hlod_nodes", cells.hlod_nodes},
                             {"peak_hlods", cells.peak_hlods},
                             {"cells_loaded", cells.cells_loaded},
                             {"cells_unloaded", cells.cells_unloaded}};
            nlohmann::json grids = nlohmann::json::array();
            for (const grid_streaming_stats& grid : cells.grids)
            {
                grids.push_back({{"name", grid.name},
                                 {"ms", grid.last_ms},
                                 {"loaded", grid.loaded},
                                 {"activated", grid.activated},
                                 {"pending", grid.pending}});
            }
            line["world"]["grids"] = std::move(grids);
        }

        // The foliage layers, while there are any: their plants, the cells
        // drawn and culled by distance on the CPU and their plants, the
        // plants each level of detail draws, and the layers' draws, those
        // made and those switched to another level this frame. The GPU's
        // own culling of the plants one by one is in "draws".
        if (scenes != nullptr)
        {
            uint64_t layers = 0;
            uint64_t plants = 0;
            uint64_t cells_drawn = 0;
            uint64_t cells_culled = 0;
            uint64_t plants_drawn = 0;
            uint64_t plants_culled = 0;
            uint64_t draws = 0;
            uint64_t draws_created = 0;
            uint64_t draws_switched = 0;
            std::vector<uint64_t> per_level(rendering_engine::foliage_max_levels, 0);
            for (std::size_t index = 0; index < scenes->scene_count(); ++index)
            {
                scenes->scene_at(index).each<foliage_component>(
                    [&](node&, foliage_component& foliage)
                    {
                        const rendering_engine::foliage_draw_stats& drawn = foliage.stats();
                        ++layers;
                        plants += drawn.instances;
                        cells_drawn += drawn.selection.cells_drawn;
                        cells_culled += drawn.selection.cells_culled;
                        plants_drawn += drawn.selection.instances_drawn;
                        plants_culled += drawn.selection.instances_culled;
                        draws += drawn.draws;
                        draws_created += drawn.draws_created;
                        draws_switched += drawn.draws_switched;
                        for (std::size_t level = 0; level < per_level.size(); ++level)
                        {
                            per_level[level] += drawn.selection.instances_per_level[level];
                        }
                    });
            }
            if (layers > 0)
            {
                line["foliage"] = {{"layers", layers},
                                   {"instances", plants},
                                   {"cells_drawn", cells_drawn},
                                   {"cells_culled", cells_culled},
                                   {"instances_drawn", plants_drawn},
                                   {"instances_culled", plants_culled},
                                   {"instances_per_level", per_level},
                                   {"draws", draws},
                                   {"draws_created", draws_created},
                                   {"draws_switched", draws_switched}};
            }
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
        const bool float_image =
            m_screenshot_path.size() >= 4 && m_screenshot_path.compare(m_screenshot_path.size() - 4, 4, ".pfm") == 0;
        if (float_image)
        {
            write_float_screenshot(renderer, frame_number);
        }
        else
        {
            write_screenshot(renderer, frame_number);
        }
    }
    if (!m_generated_path.empty() && frame_number == m_screenshot_frame)
    {
        // The image the frame generated and presented before its own, as
        // composed for the display with the UI drawn over it.
        const rendering_engine::gpu::texture generated = renderer.generated_frame_texture();
        if (!generated.valid())
        {
            LOG_ERR("Frame %u generated no image for --screenshot-generated", frame_number);
        }
        else
        {
            write_png(renderer,
                      generated,
                      rendering_engine::gpu::texture_format::rgba16_float,
                      renderer.composition_width(),
                      renderer.composition_height(),
                      m_generated_path,
                      frame_number);
        }
    }
}

void runtime::frame_capture::write_screenshot(rendering_engine::renderer& renderer, unsigned int frame_number)
{
    write_png(renderer,
              renderer.ldr_color_texture(),
              renderer.ldr_color_format(),
              renderer.ldr_color_width(),
              renderer.ldr_color_height(),
              m_screenshot_path,
              frame_number);
}

void runtime::frame_capture::write_png(rendering_engine::renderer& renderer,
                                       rendering_engine::gpu::texture texture,
                                       rendering_engine::gpu::texture_format format,
                                       std::uint32_t width,
                                       std::uint32_t height,
                                       const std::string& path,
                                       unsigned int frame_number)
{
    namespace gpu = rendering_engine::gpu;

    gpu::texture_copy_region region{};
    region.width = width;
    region.height = height;
    std::vector<std::uint8_t> read(gpu::texture_region_bytes(format, region));
    if (width == 0 || height == 0 || !texture.valid() ||
        !renderer.device().read_texture(texture, region, read.data(), read.size()))
    {
        LOG_ERR("Cannot read back frame %u for the screenshot", frame_number);
        return;
    }

    // In HDR output the LDR target is rgba16f, holding the same
    // gamma-encoded colour with highlights over SDR white (1); the PNG
    // keeps the SDR range, as an SDR display would show it.
    std::vector<std::uint8_t> pixels;
    if (format == gpu::texture_format::rgba16_float)
    {
        pixels.resize(static_cast<std::size_t>(width) * height * 4);
        for (std::size_t i = 0; i < pixels.size(); ++i)
        {
            std::uint16_t bits = 0;
            std::memcpy(&bits, read.data() + i * sizeof(bits), sizeof(bits));
            const float value = std::clamp(core::math::half_to_float(bits), 0.0f, 1.0f);
            pixels[i] = static_cast<std::uint8_t>(std::lround(value * 255.0f));
        }
    }
    else
    {
        pixels = std::move(read);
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
    if (!core::os::write_file(core::os::utf8_path(path), png.data(), png.size(), &error))
    {
        LOG_ERR("Cannot write the screenshot '%s': %s", path.c_str(), error.c_str());
        return;
    }
    LOG_INF("Wrote frame %u (%ux%u) to '%s'", frame_number, width, height, path.c_str());
}

void runtime::frame_capture::write_float_screenshot(rendering_engine::renderer& renderer, unsigned int frame_number)
{
    namespace gpu = rendering_engine::gpu;

    // The composition target while HDR output is on, else the LDR target.
    const gpu::texture composition = renderer.composition_texture();
    const bool composed = composition.valid();
    const gpu::texture source = composed ? composition : renderer.ldr_color_texture();
    const gpu::texture_format format = composed ? rendering_engine::composition_format : renderer.ldr_color_format();
    const std::uint32_t width = composed ? renderer.composition_width() : renderer.ldr_color_width();
    const std::uint32_t height = composed ? renderer.composition_height() : renderer.ldr_color_height();
    gpu::texture_copy_region region{};
    region.width = width;
    region.height = height;
    std::vector<std::uint8_t> read(gpu::texture_region_bytes(format, region));
    if (width == 0 || height == 0 || !renderer.device().read_texture(source, region, read.data(), read.size()))
    {
        LOG_ERR("Cannot read back frame %u for the screenshot", frame_number);
        return;
    }

    // A PFM stores its rows bottom to top; every target stores the top of
    // its picture in row 0, so the rows are written in reverse.
    const bool half = format == gpu::texture_format::rgba16_float;
    const std::string header = "PF\n" + std::to_string(width) + " " + std::to_string(height) + "\n-1.0\n";
    std::vector<std::uint8_t> file(header.begin(), header.end());
    file.reserve(file.size() + static_cast<std::size_t>(width) * height * 3 * sizeof(float));
    for (std::uint32_t row = height; row-- > 0;)
    {
        for (std::uint32_t column = 0; column < width; ++column)
        {
            const std::size_t texel = static_cast<std::size_t>(row) * width + column;
            for (std::size_t channel = 0; channel < 3; ++channel)
            {
                float value = 0.0f;
                if (half)
                {
                    std::uint16_t bits = 0;
                    std::memcpy(&bits, read.data() + (texel * 4 + channel) * sizeof(bits), sizeof(bits));
                    value = core::math::half_to_float(bits);
                }
                else
                {
                    value = static_cast<float>(read[texel * 4 + channel]) / 255.0f;
                }
                std::uint8_t bytes[sizeof(float)];
                std::memcpy(bytes, &value, sizeof(float));
                file.insert(file.end(), bytes, bytes + sizeof(float));
            }
        }
    }

    std::string error;
    if (!core::os::write_file(core::os::utf8_path(m_screenshot_path), file.data(), file.size(), &error))
    {
        LOG_ERR("Cannot write the screenshot '%s': %s", m_screenshot_path.c_str(), error.c_str());
        return;
    }
    LOG_INF("Wrote frame %u (%ux%u, %s) to '%s'",
            frame_number,
            width,
            height,
            composed ? "composition" : "LDR",
            m_screenshot_path.c_str());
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
