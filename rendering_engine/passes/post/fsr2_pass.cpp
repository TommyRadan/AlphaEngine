// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "render"

#include <rendering_engine/passes/post/fsr2_pass.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <initializer_list>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

#include <core/log.hpp>
#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/buffer.hpp>
#include <rendering_engine/gpu/command_encoder.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/render_target.hpp>
#include <rendering_engine/gpu/shader.hpp>
#include <rendering_engine/gpu/shader_bindings.hpp>
#include <rendering_engine/gpu/shader_hot_reload.hpp>
#include <rendering_engine/passes/post/fsr2_constants.hpp>
#include <rendering_engine/passes/post/fullscreen_triangle.hpp>
#include <rendering_engine/render_proxies.hpp>
#include <rendering_engine/view_depth.hpp>

namespace
{
    namespace gpu = rendering_engine::gpu;
    namespace bindings = rendering_engine::gpu::shader_bindings;

    // The kernels' work groups cover 8 x 8 pixels, but for the luminance
    // pyramid's, which fsr2_spd_setup lays out.
    constexpr uint32_t group_side = 8;

    uint32_t groups(uint32_t pixels)
    {
        return (pixels + group_side - 1) / group_side;
    }

    // The value the lock kernel resets the reconstructed depth to for the
    // next frame, and the texture starts from: the far plane's.
    constexpr auto far_depth_bits = std::bit_cast<uint32_t>(rendering_engine::view_depth_far);

    gpu::bind_group_layout_entry texture_entry(uint32_t binding)
    {
        gpu::bind_group_layout_entry entry{binding, gpu::binding_kind::texture};
        entry.stages = gpu::shader_stages_compute;
        return entry;
    }

    gpu::bind_group_layout_entry storage_entry(uint32_t binding, gpu::texture_format format, gpu::storage_access access)
    {
        gpu::bind_group_layout_entry entry{binding, gpu::binding_kind::storage_texture};
        entry.stages = gpu::shader_stages_compute;
        entry.storage_format = format;
        entry.storage_access_mode = access;
        return entry;
    }

    gpu::bind_group_layout_entry uniform_entry(uint32_t binding)
    {
        gpu::bind_group_layout_entry entry{binding, gpu::binding_kind::uniform_buffer};
        entry.stages = gpu::shader_stages_compute;
        entry.has_dynamic_offset = true;
        return entry;
    }

    gpu::binding_value texture_slot(uint32_t binding, gpu::texture texture)
    {
        gpu::binding_value value{};
        value.binding = binding;
        value.kind = gpu::binding_kind::texture;
        value.texture_value = texture;
        return value;
    }

    gpu::binding_value storage_slot(uint32_t binding, gpu::texture texture, uint32_t level = 0)
    {
        gpu::binding_value value{};
        value.binding = binding;
        value.kind = gpu::binding_kind::storage_texture;
        value.texture_value = texture;
        value.storage_level = level;
        return value;
    }

    gpu::binding_value uniform_slot(gpu::device& device, uint32_t binding, size_t size)
    {
        gpu::binding_value value{};
        value.binding = binding;
        value.kind = gpu::binding_kind::uniform_buffer;
        value.buffer_value = device.upload_buffer();
        value.size = size;
        return value;
    }

    gpu::bind_group
    make_bind_group(gpu::device& device, gpu::bind_group_layout layout, std::initializer_list<gpu::binding_value> slots)
    {
        gpu::bind_group_descriptor descriptor{};
        descriptor.layout = layout;
        descriptor.entries.assign(slots.begin(), slots.end());
        return device.create_bind_group(descriptor);
    }
} // namespace

namespace rendering_engine
{
    core::math::vec2
    fsr2_view_jitter(uint64_t frame_index, uint32_t render_width, uint32_t render_height, uint32_t output_width)
    {
        // A scene FSR 2 does not resolve reaches the post chain as it was
        // rendered, so a jitter would move it by the offset every frame.
        if (!fsr2_render_size_supported(render_width, render_height))
        {
            return core::math::vec2{0.0f, 0.0f};
        }
        return fsr2_jitter_ndc(frame_index, render_width, render_height, output_width);
    }

    // What the pass keeps for one view: FSR 2's resources at the view's
    // render and output sizes, the bind groups over them and the inputs
    // they were built against, and what FSR 2 carries from frame to frame.
    struct fsr2_pass::view_state final : pass_view_state
    {
        explicit view_state(gpu::device& device) : device(&device) {}

        ~view_state() override
        {
            destroy_bind_groups();
            destroy_resources();
        }

        view_state(const view_state&) = delete;
        view_state& operator=(const view_state&) = delete;

        // One FSR 2 resource: sampled and written as a storage image,
        // filtered linearly and clamped, unless it is 32 bits a channel,
        // which the kernels only load; with an upload use when it starts
        // from known contents.
        gpu::texture create_texture(const char* name,
                                    gpu::texture_format format,
                                    uint32_t width,
                                    uint32_t height,
                                    bool uploaded = false,
                                    uint32_t mip_levels = 1)
        {
            const bool wide = format == gpu::texture_format::r32_uint || format == gpu::texture_format::r32_float ||
                              format == gpu::texture_format::rg32_float;
            gpu::texture_descriptor descriptor{};
            descriptor.dimension = gpu::texture_dimension::d2;
            descriptor.format = format;
            descriptor.width = std::max(width, 1u);
            descriptor.height = std::max(height, 1u);
            descriptor.mip_level_count = mip_levels;
            descriptor.usage = gpu::texture_usage_sampled | gpu::texture_usage_storage;
            if (uploaded)
            {
                descriptor.usage |= gpu::texture_usage_copy_dst;
            }
            descriptor.min_filter = wide ? gpu::filter_mode::nearest : gpu::filter_mode::linear;
            descriptor.mag_filter = descriptor.min_filter;
            descriptor.mipmap_filter = mip_levels > 1 ? gpu::mipmap_mode::linear : gpu::mipmap_mode::none;
            descriptor.address_u = gpu::address_mode::clamp_edge;
            descriptor.address_v = gpu::address_mode::clamp_edge;
            descriptor.address_w = gpu::address_mode::clamp_edge;
            const gpu::texture texture = device->create_texture(descriptor);
            if (texture.valid())
            {
                device->set_debug_name(texture, name);
            }
            return texture;
        }

        // (Re)creates every resource for a scene rendered
        // @p render_width x @p render_height and upscaled to
        // @p output_width x @p output_height, as FidelityFX sizes them,
        // and gives the ones a frame reads before writing their first
        // contents. False when the device could not create one.
        bool
        create_resources(uint32_t render_width, uint32_t render_height, uint32_t output_width, uint32_t output_height)
        {
            destroy_bind_groups();
            destroy_resources();

            reconstructed_depth = create_texture(
                "FSR 2 reconstructed previous depth", gpu::texture_format::r32_uint, render_width, render_height, true);
            motion_vectors[0] = create_texture(
                "FSR 2 dilated motion vectors 0", gpu::texture_format::rg16_float, render_width, render_height, true);
            motion_vectors[1] = create_texture(
                "FSR 2 dilated motion vectors 1", gpu::texture_format::rg16_float, render_width, render_height, true);
            dilated_depth =
                create_texture("FSR 2 dilated depth", gpu::texture_format::r32_float, render_width, render_height);
            lock_input_luma =
                create_texture("FSR 2 lock input luma", gpu::texture_format::r16_float, render_width, render_height);
            reactive_masks = create_texture(
                "FSR 2 dilated reactive masks", gpu::texture_format::rg8_unorm, render_width, render_height);
            prepared_color =
                create_texture("FSR 2 prepared colour", gpu::texture_format::rgba16_float, render_width, render_height);
            scene_luminance = create_texture("FSR 2 scene luminance",
                                             gpu::texture_format::r16_float,
                                             render_width / 2,
                                             render_height / 2,
                                             false,
                                             fsr2_luminance_mip_count);
            for (uint32_t half = 0; half < 2; ++half)
            {
                const std::string suffix = " " + std::to_string(half);
                upscaled[half] = create_texture(("FSR 2 upscaled colour" + suffix).c_str(),
                                                gpu::texture_format::rgba16_float,
                                                output_width,
                                                output_height);
                lock_status[half] = create_texture(("FSR 2 lock status" + suffix).c_str(),
                                                   gpu::texture_format::rg16_float,
                                                   output_width,
                                                   output_height);
                luma_history[half] = create_texture(("FSR 2 luma history" + suffix).c_str(),
                                                    gpu::texture_format::rgba8_unorm,
                                                    output_width,
                                                    output_height);
            }
            new_locks =
                create_texture("FSR 2 new locks", gpu::texture_format::r8_unorm, output_width, output_height, true);
            auto_exposure = create_texture("FSR 2 auto exposure", gpu::texture_format::rg32_float, 1, 1);
            spd_counter = create_texture("FSR 2 luminance pyramid counter", gpu::texture_format::r32_uint, 1, 1, true);

            for (const gpu::texture texture : all_textures())
            {
                if (!texture.valid())
                {
                    destroy_resources();
                    return false;
                }
            }

            // The reconstructed depth keeps the nearest depth an atomic
            // maximum lands in each texel, starting from the far plane; the
            // lock kernel resets it so for every frame after the first.
            const std::vector<uint32_t> far(static_cast<size_t>(render_width) * render_height, far_depth_bits);
            device->write_texture(reconstructed_depth, far.data(), far.size() * sizeof(uint32_t));
            // The depth clip reads the previous frame's motion vectors on
            // the first frame too, the accumulation the new locks the lock
            // kernel sets on top of zero, and the luminance pyramid counts
            // its work groups up from zero.
            const std::vector<uint8_t> motion_zero(static_cast<size_t>(render_width) * render_height * 4, 0);
            device->write_texture(motion_vectors[0], motion_zero.data(), motion_zero.size());
            device->write_texture(motion_vectors[1], motion_zero.data(), motion_zero.size());
            const std::vector<uint8_t> locks_zero(static_cast<size_t>(output_width) * output_height, 0);
            device->write_texture(new_locks, locks_zero.data(), locks_zero.size());
            const uint32_t counter_zero = 0;
            device->write_texture(spd_counter, &counter_zero, sizeof(counter_zero));

            this->render_width = render_width;
            this->render_height = render_height;
            this->output_width = output_width;
            this->output_height = output_height;
            write_index = 0;
            return true;
        }

        std::vector<gpu::texture> all_textures() const
        {
            return {reconstructed_depth,
                    motion_vectors[0],
                    motion_vectors[1],
                    dilated_depth,
                    lock_input_luma,
                    reactive_masks,
                    prepared_color,
                    scene_luminance,
                    upscaled[0],
                    upscaled[1],
                    lock_status[0],
                    lock_status[1],
                    luma_history[0],
                    luma_history[1],
                    new_locks,
                    auto_exposure,
                    spd_counter};
        }

        void destroy_resources()
        {
            for (const gpu::texture texture : all_textures())
            {
                if (texture.valid())
                {
                    device->destroy(texture);
                }
            }
            reconstructed_depth = {};
            motion_vectors = {};
            dilated_depth = {};
            lock_input_luma = {};
            reactive_masks = {};
            prepared_color = {};
            scene_luminance = {};
            upscaled = {};
            lock_status = {};
            luma_history = {};
            new_locks = {};
            auto_exposure = {};
            spd_counter = {};
            render_width = 0;
            render_height = 0;
            output_width = 0;
            output_height = 0;
        }

        void destroy_bind_groups()
        {
            auto destroy = [this](gpu::bind_group& group)
            {
                if (group.valid())
                {
                    device->destroy(group);
                    group = {};
                }
            };
            destroy(luminance_pyramid_group);
            destroy(lock_group);
            for (uint32_t half = 0; half < 2; ++half)
            {
                destroy(reconstruct_groups[half]);
                destroy(depth_clip_groups[half]);
                destroy(accumulate_groups[half]);
                destroy(output_groups[half]);
            }
            bound_color = {};
            bound_depth = {};
            bound_velocity = {};
            bound_exposure = {};
            bound_reactive_mask = {};
        }

        bool has_bind_groups() const noexcept
        {
            return luminance_pyramid_group.valid() && lock_group.valid() && reconstruct_groups[0].valid() &&
                   reconstruct_groups[1].valid() && depth_clip_groups[0].valid() && depth_clip_groups[1].valid() &&
                   accumulate_groups[0].valid() && accumulate_groups[1].valid() && output_groups[0].valid() &&
                   output_groups[1].valid();
        }

        gpu::device* device;

        // The sizes the resources were created at; 0 while there are none
        // (before the first creation and after one that failed), so the
        // next frame creates them again whatever its sizes.
        uint32_t render_width{0};
        uint32_t render_height{0};
        uint32_t output_width{0};
        uint32_t output_height{0};

        // At the render resolution. The dilated motion vectors are a
        // ping-pong pair: this frame's and the previous frame's.
        gpu::texture reconstructed_depth{};
        std::array<gpu::texture, 2> motion_vectors{};
        gpu::texture dilated_depth{};
        gpu::texture lock_input_luma{};
        gpu::texture reactive_masks{};
        gpu::texture prepared_color{};
        // Half the render resolution, @ref fsr2_luminance_mip_count levels.
        gpu::texture scene_luminance{};

        // At the output resolution: the history (colour, lock status and
        // luma), a ping-pong pair each, and the new locks.
        std::array<gpu::texture, 2> upscaled{};
        std::array<gpu::texture, 2> lock_status{};
        std::array<gpu::texture, 2> luma_history{};
        gpu::texture new_locks{};

        // 1x1: FSR 2's auto exposure and the luminance pyramid's count of
        // the work groups done.
        gpu::texture auto_exposure{};
        gpu::texture spd_counter{};

        // The bind groups, those over a ping-pong pair one per half the
        // frame writes, and the inputs they were built against.
        gpu::bind_group luminance_pyramid_group{};
        gpu::bind_group lock_group{};
        std::array<gpu::bind_group, 2> reconstruct_groups{};
        std::array<gpu::bind_group, 2> depth_clip_groups{};
        std::array<gpu::bind_group, 2> accumulate_groups{};
        std::array<gpu::bind_group, 2> output_groups{};
        gpu::texture bound_color{};
        gpu::texture bound_depth{};
        gpu::texture bound_velocity{};
        gpu::texture bound_exposure{};
        gpu::texture bound_reactive_mask{};

        // The engine's eye adaptation as the view's last frame found it
        // (upscaler_frame::exposure, known at record time only), which the
        // next frame's kernels read while auto exposure is on.
        gpu::texture engine_exposure{};

        // The half of each ping-pong pair the next frame writes.
        uint32_t write_index{0};
        fsr2_history history{};

        // Whether the view's render size was found too small for FSR 2,
        // so the warning is logged once.
        bool warned_size{false};
    };

    fsr2_pass::fsr2_pass(gpu::device& device, uint32_t width, uint32_t height) : temporal_upscaler(device)
    {
        // Degenerate backbuffer (no settings, zero-sized window): leave the
        // pass disabled so the scene colour flows on unresolved.
        if (width == 0 || height == 0)
        {
            return;
        }

        auto& gpu = this->device();
        using access = gpu::storage_access;
        const auto make_kernel =
            [&gpu](kernel& k, const char* path, std::initializer_list<gpu::bind_group_layout_entry> entries)
        {
            k.shader = gpu::create_library_shader_module(gpu, path, gpu::shader_stage::compute);
            gpu::bind_group_layout_descriptor layout{};
            layout.entries.assign(entries.begin(), entries.end());
            k.layout = gpu.create_bind_group_layout(layout);
            gpu::compute_pipeline_descriptor descriptor{};
            descriptor.compute_shader = k.shader;
            descriptor.bind_group_layouts.push_back(k.layout);
            k.pipeline = gpu.create_compute_pipeline(descriptor);
            if (!k.shader.valid() || !k.layout.valid() || !k.pipeline.valid())
            {
                throw std::runtime_error(std::string{"FSR 2: no pipeline for "} + path);
            }
            gpu.set_debug_name(k.pipeline, path);
        };

        try
        {
            make_kernel(
                m_luminance_pyramid,
                "passes/fsr2_luminance_pyramid.hlsl",
                {
                    texture_entry(bindings::fsr2_input_color),
                    storage_entry(bindings::fsr2_rw_spd_atomic, gpu::texture_format::r32_uint, access::read_write),
                    storage_entry(
                        bindings::fsr2_rw_luminance_shading_change, gpu::texture_format::r16_float, access::read_write),
                    storage_entry(
                        bindings::fsr2_rw_luminance_mip_5, gpu::texture_format::r16_float, access::read_write),
                    storage_entry(bindings::fsr2_rw_auto_exposure, gpu::texture_format::rg32_float, access::read_write),
                    uniform_entry(bindings::fsr2_constants),
                    uniform_entry(bindings::fsr2_spd_constants),
                });
            make_kernel(
                m_reconstruct,
                "passes/fsr2_reconstruct_previous_depth.hlsl",
                {
                    texture_entry(bindings::fsr2_input_color),
                    texture_entry(bindings::fsr2_input_depth),
                    texture_entry(bindings::fsr2_input_motion_vectors),
                    texture_entry(bindings::fsr2_input_exposure),
                    storage_entry(bindings::fsr2_rw_reconstructed_previous_depth,
                                  gpu::texture_format::r32_uint,
                                  access::read_write),
                    storage_entry(
                        bindings::fsr2_rw_dilated_motion_vectors, gpu::texture_format::rg16_float, access::write_only),
                    storage_entry(bindings::fsr2_rw_dilated_depth, gpu::texture_format::r32_float, access::write_only),
                    storage_entry(
                        bindings::fsr2_rw_lock_input_luma, gpu::texture_format::r16_float, access::write_only),
                    uniform_entry(bindings::fsr2_constants),
                });
            make_kernel(
                m_depth_clip,
                "passes/fsr2_depth_clip.hlsl",
                {
                    texture_entry(bindings::fsr2_input_color),
                    texture_entry(bindings::fsr2_input_depth),
                    texture_entry(bindings::fsr2_input_motion_vectors),
                    texture_entry(bindings::fsr2_input_exposure),
                    texture_entry(bindings::fsr2_reconstructed_previous_depth),
                    texture_entry(bindings::fsr2_dilated_motion_vectors),
                    texture_entry(bindings::fsr2_previous_dilated_motion_vectors),
                    texture_entry(bindings::fsr2_dilated_depth),
                    texture_entry(bindings::fsr2_input_reactive_mask),
                    storage_entry(
                        bindings::fsr2_rw_dilated_reactive_masks, gpu::texture_format::rg8_unorm, access::write_only),
                    storage_entry(
                        bindings::fsr2_rw_prepared_input_color, gpu::texture_format::rgba16_float, access::write_only),
                    uniform_entry(bindings::fsr2_constants),
                });
            make_kernel(
                m_lock,
                "passes/fsr2_lock.hlsl",
                {
                    texture_entry(bindings::fsr2_lock_input_luma),
                    storage_entry(bindings::fsr2_rw_reconstructed_previous_depth,
                                  gpu::texture_format::r32_uint,
                                  access::read_write),
                    storage_entry(bindings::fsr2_rw_new_locks, gpu::texture_format::r8_unorm, access::read_write),
                    uniform_entry(bindings::fsr2_constants),
                });
            make_kernel(
                m_accumulate,
                "passes/fsr2_accumulate.hlsl",
                {
                    texture_entry(bindings::fsr2_input_exposure),
                    texture_entry(bindings::fsr2_dilated_motion_vectors),
                    texture_entry(bindings::fsr2_dilated_reactive_masks),
                    texture_entry(bindings::fsr2_prepared_input_color),
                    texture_entry(bindings::fsr2_scene_luminance),
                    texture_entry(bindings::fsr2_internal_upscaled),
                    texture_entry(bindings::fsr2_lock_status),
                    texture_entry(bindings::fsr2_luma_history),
                    storage_entry(bindings::fsr2_rw_new_locks, gpu::texture_format::r8_unorm, access::read_write),
                    storage_entry(
                        bindings::fsr2_rw_internal_upscaled, gpu::texture_format::rgba16_float, access::write_only),
                    storage_entry(bindings::fsr2_rw_lock_status, gpu::texture_format::rg16_float, access::write_only),
                    storage_entry(bindings::fsr2_rw_luma_history, gpu::texture_format::rgba8_unorm, access::write_only),
                    uniform_entry(bindings::fsr2_constants),
                });

            m_vertex_shader =
                gpu::create_library_shader_module(gpu, "passes/fullscreen.hlsl", gpu::shader_stage::vertex);
            m_output_shader =
                gpu::create_library_shader_module(gpu, "passes/fsr2_output.hlsl", gpu::shader_stage::fragment);

            gpu::buffer_descriptor vb_descriptor{};
            vb_descriptor.size = fullscreen_triangle_vertices.size() * sizeof(float);
            vb_descriptor.usage = gpu::buffer_usage_vertex;
            vb_descriptor.hint = gpu::buffer_usage_hint::static_data;
            vb_descriptor.initial_data = fullscreen_triangle_vertices.data();
            m_vertex_buffer = gpu.create_buffer(vb_descriptor);

            gpu::bind_group_layout_descriptor output_layout{};
            output_layout.entries.push_back({0, gpu::binding_kind::texture});
            m_output_layout = gpu.create_bind_group_layout(output_layout);

            gpu::vertex_buffer_layout vertex_layout{};
            vertex_layout.stride = sizeof(float) * 2;
            vertex_layout.attributes.push_back({0, 2, gpu::scalar_type::float32, 0});

            gpu::pipeline_descriptor pipeline_descriptor{};
            pipeline_descriptor.vertex_shader = m_vertex_shader;
            pipeline_descriptor.fragment_shader = m_output_shader;
            pipeline_descriptor.vertex_buffers.push_back(vertex_layout);
            pipeline_descriptor.depth.test_enabled = false;
            pipeline_descriptor.depth.write_enabled = false;
            pipeline_descriptor.depth.compare = gpu::compare_function::always;
            pipeline_descriptor.blend.enabled = false;
            pipeline_descriptor.rasterizer.cull = gpu::cull_mode::none;
            pipeline_descriptor.rasterizer.front = gpu::front_face::counter_clockwise;
            pipeline_descriptor.rasterizer.polygon = gpu::polygon_mode::fill;
            pipeline_descriptor.bind_group_layouts.push_back(m_output_layout);
            // It writes the output transient, rgba16f, without depth.
            gpu::attachment_formats formats{};
            formats.color[0] = gpu::texture_format::rgba16_float;
            formats.color_count = 1;
            pipeline_descriptor.attachments = {formats};
            m_output_pipeline = gpu.create_pipeline(pipeline_descriptor);
            if (!m_vertex_buffer.valid() || !m_output_layout.valid() || !m_output_pipeline.valid())
            {
                throw std::runtime_error("FSR 2: no pipeline for passes/fsr2_output.hlsl");
            }

            // The mask the depth clip reads while no reactive mask is
            // published: one texel of 0, no surface reactive.
            gpu::texture_descriptor mask{};
            mask.format = gpu::texture_format::r8_unorm;
            mask.width = 1;
            mask.height = 1;
            mask.usage = gpu::texture_usage_sampled | gpu::texture_usage_copy_dst;
            m_no_reactive_mask = gpu.create_texture(mask);
            if (!m_no_reactive_mask.valid())
            {
                throw std::runtime_error("FSR 2: no texture for the empty reactive mask");
            }
            const uint8_t zero = 0;
            gpu.write_texture(m_no_reactive_mask, &zero, sizeof(zero));
            gpu.set_debug_name(m_no_reactive_mask, "FSR 2 empty reactive mask");
        }
        catch (...)
        {
            // The destructor does not run for a constructor that throws.
            release();
            throw;
        }

        m_enabled = true;
    }

    fsr2_pass::~fsr2_pass()
    {
        release();
    }

    void fsr2_pass::release()
    {
        auto& gpu = device();
        for (kernel* k : {&m_luminance_pyramid, &m_reconstruct, &m_depth_clip, &m_lock, &m_accumulate})
        {
            if (k->pipeline.valid())
            {
                gpu.destroy(k->pipeline);
            }
            if (k->layout.valid())
            {
                gpu.destroy(k->layout);
            }
            if (k->shader.valid())
            {
                gpu.destroy(k->shader);
            }
            *k = {};
        }
        if (m_output_pipeline.valid())
        {
            gpu.destroy(m_output_pipeline);
            m_output_pipeline = {};
        }
        if (m_output_layout.valid())
        {
            gpu.destroy(m_output_layout);
            m_output_layout = {};
        }
        if (m_no_reactive_mask.valid())
        {
            gpu.destroy(m_no_reactive_mask);
            m_no_reactive_mask = {};
        }
        if (m_vertex_buffer.valid())
        {
            gpu.destroy(m_vertex_buffer);
            m_vertex_buffer = {};
        }
        if (m_output_shader.valid())
        {
            gpu.destroy(m_output_shader);
            m_output_shader = {};
        }
        if (m_vertex_shader.valid())
        {
            gpu.destroy(m_vertex_shader);
            m_vertex_shader = {};
        }
    }

    core::math::vec2 fsr2_pass::projection_jitter(uint64_t frame_index,
                                                  uint32_t render_width,
                                                  uint32_t render_height,
                                                  uint32_t output_width) const
    {
        // A disabled pass draws nothing, as for a size FSR 2 declines.
        if (!m_enabled)
        {
            return core::math::vec2{0.0f, 0.0f};
        }
        return fsr2_view_jitter(frame_index, render_width, render_height, output_width);
    }

    void fsr2_pass::declare_history(pass_io_builder& io) const
    {
        // FSR 2's history and the intermediate images it keeps between its
        // kernels are the pass's own rather than published.
        io.read_unordered("fsr2_history");
        io.write("fsr2_history");
        // The reactive mask the depth clip reads, when a pass draws one.
        io.read_optional(frame_resources::reactive_mask, gpu::resource_state::shader_read);
    }

    void fsr2_pass::rebuild_bind_groups(view_state& state,
                                        gpu::texture color,
                                        gpu::texture depth,
                                        gpu::texture velocity,
                                        gpu::texture exposure,
                                        gpu::texture reactive_mask)
    {
        auto& gpu = device();
        // Safe mid-frame: the device defers the destroy until the command
        // buffer that may still reference the old groups has retired.
        state.destroy_bind_groups();
        const gpu::binding_value constants = uniform_slot(gpu, bindings::fsr2_constants, sizeof(fsr2_constants));

        state.luminance_pyramid_group =
            make_bind_group(gpu,
                            m_luminance_pyramid.layout,
                            {
                                texture_slot(bindings::fsr2_input_color, color),
                                storage_slot(bindings::fsr2_rw_spd_atomic, state.spd_counter),
                                storage_slot(bindings::fsr2_rw_luminance_shading_change,
                                             state.scene_luminance,
                                             static_cast<uint32_t>(fsr2_luma_mip_level)),
                                storage_slot(bindings::fsr2_rw_luminance_mip_5, state.scene_luminance, 5),
                                storage_slot(bindings::fsr2_rw_auto_exposure, state.auto_exposure),
                                constants,
                                uniform_slot(gpu, bindings::fsr2_spd_constants, sizeof(fsr2_spd_constants)),
                            });
        state.lock_group =
            make_bind_group(gpu,
                            m_lock.layout,
                            {
                                texture_slot(bindings::fsr2_lock_input_luma, state.lock_input_luma),
                                storage_slot(bindings::fsr2_rw_reconstructed_previous_depth, state.reconstructed_depth),
                                storage_slot(bindings::fsr2_rw_new_locks, state.new_locks),
                                constants,
                            });
        // The groups of the half a frame writes: the other half holds the
        // previous frame's.
        for (uint32_t half = 0; half < 2; ++half)
        {
            const uint32_t previous = 1 - half;
            state.reconstruct_groups[half] = make_bind_group(
                gpu,
                m_reconstruct.layout,
                {
                    texture_slot(bindings::fsr2_input_color, color),
                    texture_slot(bindings::fsr2_input_depth, depth),
                    texture_slot(bindings::fsr2_input_motion_vectors, velocity),
                    texture_slot(bindings::fsr2_input_exposure, exposure),
                    storage_slot(bindings::fsr2_rw_reconstructed_previous_depth, state.reconstructed_depth),
                    storage_slot(bindings::fsr2_rw_dilated_motion_vectors, state.motion_vectors[half]),
                    storage_slot(bindings::fsr2_rw_dilated_depth, state.dilated_depth),
                    storage_slot(bindings::fsr2_rw_lock_input_luma, state.lock_input_luma),
                    constants,
                });
            state.depth_clip_groups[half] = make_bind_group(
                gpu,
                m_depth_clip.layout,
                {
                    texture_slot(bindings::fsr2_input_color, color),
                    texture_slot(bindings::fsr2_input_depth, depth),
                    texture_slot(bindings::fsr2_input_motion_vectors, velocity),
                    texture_slot(bindings::fsr2_input_exposure, exposure),
                    texture_slot(bindings::fsr2_reconstructed_previous_depth, state.reconstructed_depth),
                    texture_slot(bindings::fsr2_dilated_motion_vectors, state.motion_vectors[half]),
                    texture_slot(bindings::fsr2_previous_dilated_motion_vectors, state.motion_vectors[previous]),
                    texture_slot(bindings::fsr2_dilated_depth, state.dilated_depth),
                    texture_slot(bindings::fsr2_input_reactive_mask, reactive_mask),
                    storage_slot(bindings::fsr2_rw_dilated_reactive_masks, state.reactive_masks),
                    storage_slot(bindings::fsr2_rw_prepared_input_color, state.prepared_color),
                    constants,
                });
            state.accumulate_groups[half] =
                make_bind_group(gpu,
                                m_accumulate.layout,
                                {
                                    texture_slot(bindings::fsr2_input_exposure, exposure),
                                    texture_slot(bindings::fsr2_dilated_motion_vectors, state.motion_vectors[half]),
                                    texture_slot(bindings::fsr2_dilated_reactive_masks, state.reactive_masks),
                                    texture_slot(bindings::fsr2_prepared_input_color, state.prepared_color),
                                    texture_slot(bindings::fsr2_scene_luminance, state.scene_luminance),
                                    texture_slot(bindings::fsr2_internal_upscaled, state.upscaled[previous]),
                                    texture_slot(bindings::fsr2_lock_status, state.lock_status[previous]),
                                    texture_slot(bindings::fsr2_luma_history, state.luma_history[previous]),
                                    storage_slot(bindings::fsr2_rw_new_locks, state.new_locks),
                                    storage_slot(bindings::fsr2_rw_internal_upscaled, state.upscaled[half]),
                                    storage_slot(bindings::fsr2_rw_lock_status, state.lock_status[half]),
                                    storage_slot(bindings::fsr2_rw_luma_history, state.luma_history[half]),
                                    constants,
                                });
            state.output_groups[half] = make_bind_group(gpu, m_output_layout, {texture_slot(0, state.upscaled[half])});
        }
        state.bound_color = color;
        state.bound_depth = depth;
        state.bound_velocity = velocity;
        state.bound_exposure = exposure;
        state.bound_reactive_mask = reactive_mask;
    }

    bool fsr2_pass::prepare_upscale(const upscaler_frame& frame, const transient_target& output)
    {
        if (!m_enabled)
        {
            return false;
        }
        view_state& state = frame.context->view_state<view_state>(this, device());

        if (!fsr2_render_size_supported(frame.render_width, frame.render_height))
        {
            if (!state.warned_size)
            {
                LOG_WRN("FSR 2 runs on a scene of at least 32x32 pixels, 64 along its longer side; the %ux%u scene "
                        "draws without upscaling",
                        frame.render_width,
                        frame.render_height);
                state.warned_size = true;
            }
            return false;
        }

        // The resources follow the view's render and output sizes; new
        // ones hold no history, so the frame starts over.
        bool reset = frame.reset;
        if (state.render_width != frame.render_width || state.render_height != frame.render_height ||
            state.output_width != frame.output_width || state.output_height != frame.output_height)
        {
            if (!state.create_resources(
                    frame.render_width, frame.render_height, frame.output_width, frame.output_height))
            {
                return false;
            }
            reset = true;
        }

        // The exposure the kernels compare and blend under: the engine's
        // eye adaptation while auto exposure is on and the view has one,
        // FSR 2's own otherwise, which its luminance pyramid computes
        // every frame either way.
        const bool engine_exposure = frame.context->post.auto_exposure.enabled && state.engine_exposure.valid();
        const gpu::texture exposure = engine_exposure ? state.engine_exposure : state.auto_exposure;
        gpu::texture reactive_mask = frame.context->resources->get(frame_resources::reactive_mask);
        if (!reactive_mask.valid())
        {
            reactive_mask = m_no_reactive_mask;
        }
        if (frame.color != state.bound_color || frame.depth != state.bound_depth ||
            frame.velocity != state.bound_velocity || exposure != state.bound_exposure ||
            reactive_mask != state.bound_reactive_mask || !state.has_bind_groups())
        {
            rebuild_bind_groups(state, frame.color, frame.depth, frame.velocity, exposure, reactive_mask);
            if (!state.has_bind_groups())
            {
                return false;
            }
        }

        fsr2_frame_inputs inputs{};
        inputs.render_width = frame.render_width;
        inputs.render_height = frame.render_height;
        inputs.output_width = frame.output_width;
        inputs.output_height = frame.output_height;
        inputs.jitter_ndc = frame.jitter;
        if (frame.context->active_camera != nullptr)
        {
            inputs.projection = frame.context->active_camera->projection;
        }
        inputs.delta_seconds = frame.context->delta_seconds;
        inputs.reset = reset;
        inputs.engine_exposure = engine_exposure;
        const fsr2_constants constants = fsr2_frame_constants(inputs, state.history);
        m_constants_offset = gpu::upload(device(), &constants, sizeof(constants)).dynamic_offset();

        const fsr2_spd_dispatch spd = fsr2_spd_setup(frame.render_width, frame.render_height);
        m_spd_constants_offset = gpu::upload(device(), &spd.constants, sizeof(spd.constants)).dynamic_offset();
        m_spd_groups = {spd.groups_x, spd.groups_y};

        m_view = &state;
        m_write_index = state.write_index;
        state.write_index = 1u - state.write_index;
        m_output_target = output.target();
        return true;
    }

    void fsr2_pass::record_upscale(gpu::command_encoder& encoder, const upscaler_frame& frame)
    {
        view_state& state = *m_view;
        // The eye adaptation this frame found, for the next frame's
        // kernels: auto exposure meters the upscaled image after this pass.
        state.engine_exposure = frame.exposure;

        const uint32_t index = m_write_index;
        const std::array<uint32_t, 1> offsets{m_constants_offset};
        const std::array<uint32_t, 2> pyramid_offsets{m_constants_offset, m_spd_constants_offset};
        const uint32_t render_groups_x = groups(state.render_width);
        const uint32_t render_groups_y = groups(state.render_height);

        encoder.push_debug_group("FSR 2");
        // One compute pass per kernel: each reads what the one before it
        // wrote, which the backend orders at the pass boundary.
        const auto dispatch = [&encoder](const kernel& k,
                                         gpu::bind_group group,
                                         std::span<const uint32_t> dynamic_offsets,
                                         uint32_t groups_x,
                                         uint32_t groups_y)
        {
            auto pass = encoder.begin_compute_pass();
            pass->set_pipeline(k.pipeline);
            pass->set_bind_group(0, group, dynamic_offsets);
            pass->dispatch(groups_x, groups_y, 1);
            pass->end();
        };
        dispatch(m_luminance_pyramid, state.luminance_pyramid_group, pyramid_offsets, m_spd_groups[0], m_spd_groups[1]);
        dispatch(m_reconstruct, state.reconstruct_groups[index], offsets, render_groups_x, render_groups_y);
        dispatch(m_depth_clip, state.depth_clip_groups[index], offsets, render_groups_x, render_groups_y);
        dispatch(m_lock, state.lock_group, offsets, render_groups_x, render_groups_y);
        dispatch(m_accumulate,
                 state.accumulate_groups[index],
                 offsets,
                 groups(state.output_width),
                 groups(state.output_height));

        // The history's colour, this frame's upscaled image, into the
        // output the passes after this one read as the scene colour.
        gpu::render_pass_descriptor descriptor{};
        descriptor.target = m_output_target;
        descriptor.color[0].load = gpu::load_op::dont_care;
        descriptor.color[0].store = gpu::store_op::store;
        descriptor.use_depth = false;
        auto pass_encoder = encoder.begin_render_pass(descriptor);
        pass_encoder->set_pipeline(m_output_pipeline);
        pass_encoder->set_bind_group(0, state.output_groups[index]);
        pass_encoder->set_vertex_buffer(0, m_vertex_buffer, 0, 0);
        pass_encoder->draw(3);
        pass_encoder->end();
        encoder.pop_debug_group();
    }
} // namespace rendering_engine
