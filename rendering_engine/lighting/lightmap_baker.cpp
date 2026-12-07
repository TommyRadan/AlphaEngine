// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "render"

#include <rendering_engine/lighting/lightmap_baker.hpp>

#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <memory>

#include <assets/bvh.hpp>
#include <core/log.hpp>
#include <core/math/math.hpp>
#include <rendering_engine/gpu/shader_bindings.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>

namespace rendering_engine
{
    namespace
    {
        namespace math = core::math;

        // The std140 / std430 records of shaders/passes/lightmap_bake.hlsl.
        struct gpu_params
        {
            uint32_t texel_count{0};
            uint32_t sample_base{0};
            uint32_t samples_per_pass{0};
            uint32_t bounces{0};
            uint32_t seed{0};
            uint32_t light_count{0};
            uint32_t width{0};
            uint32_t node_count{0};
            uint32_t texel_offset{0};
            std::array<uint32_t, 3> pad{};
            std::array<float, 4> sky{};
            std::array<float, 4> ray{};
        };
        static_assert(sizeof(gpu_params) == 80, "the bake's parameters mirror a std140 block");

        struct gpu_triangle
        {
            std::array<float, 4> a{};
            std::array<float, 4> b{};
            std::array<float, 4> c{};
            std::array<float, 4> normal{};
            std::array<float, 4> albedo{};
            std::array<float, 4> emissive{};
        };

        // A node's box with its first child or triangle and its triangle
        // count beside it, as integers (never as float bits a compiler could
        // flush as denormals).
        struct gpu_node
        {
            std::array<float, 3> min{};
            uint32_t first{0};
            std::array<float, 3> max{};
            uint32_t count{0};
        };
        static_assert(sizeof(gpu_node) == 32, "a node mirrors the kernel's std430 record");

        struct gpu_texel
        {
            std::array<float, 4> position{};
            std::array<float, 4> normal{};
        };

        struct gpu_light
        {
            std::array<float, 4> color{};
            std::array<float, 4> position_range{};
            std::array<float, 4> direction_outer{};
            std::array<float, 4> attenuation_inner{};
            // The kind of light, an integer (never float bits a compiler
            // could flush as a denormal).
            uint32_t type{0};
            std::array<uint32_t, 3> pad{};
        };
        static_assert(sizeof(gpu_light) == 80, "a light mirrors the kernel's std430 record");
        static_assert(offsetof(gpu_light, type) == 64, "a light's type follows its four vectors");

        constexpr uint32_t workgroup_size = 64;
        // The width of the resolve's output texture; its height follows.
        constexpr uint32_t output_width = 1024;
        // The texels one dispatch covers: a run short enough that a
        // submission ends long before a driver's watchdog would reset the
        // device, however large the bake.
        constexpr uint32_t texels_per_dispatch = 16384;
        // The most paths per texel one pass traces.
        constexpr uint32_t max_samples_per_pass = 64;
        // The entries of the kernel's walk stack (STACK_SIZE): a hierarchy
        // must stay shallower.
        constexpr uint32_t kernel_stack_size = 64;

        std::array<float, 4> four(const math::vec3& v, float w = 0.0f)
        {
            return {v.x, v.y, v.z, w};
        }

        uint32_t light_type_code(light_type type)
        {
            switch (type)
            {
            case light_type::directional:
                return 1;
            case light_type::point:
                return 2;
            case light_type::spot:
                return 3;
            case light_type::rect:
                return 4;
            case light_type::disc:
                return 5;
            case light_type::tube:
                return 6;
            case light_type::ambient:
                // The ambient term is not a traced light.
                break;
            }
            return 0;
        }

        gpu::bind_group_layout_entry compute_entry(uint32_t binding, gpu::binding_kind kind)
        {
            gpu::bind_group_layout_entry entry{binding, kind};
            entry.stages = gpu::shader_stages_compute;
            return entry;
        }

        gpu::binding_value buffer_value(uint32_t binding, gpu::binding_kind kind, gpu::buffer buffer)
        {
            gpu::binding_value value{};
            value.binding = binding;
            value.kind = kind;
            value.buffer_value = buffer;
            return value;
        }

        // Every handle a trace creates, destroyed with it.
        struct trace_resources
        {
            gpu::device& device;
            std::vector<gpu::buffer> buffers;
            std::vector<gpu::bind_group> groups;
            gpu::texture output{};

            explicit trace_resources(gpu::device& owner) : device{owner} {}

            ~trace_resources()
            {
                for (const gpu::bind_group group : groups)
                {
                    if (group.valid())
                    {
                        device.destroy(group);
                    }
                }
                for (const gpu::buffer buffer : buffers)
                {
                    if (buffer.valid())
                    {
                        device.destroy(buffer);
                    }
                }
                if (output.valid())
                {
                    device.destroy(output);
                }
            }

            trace_resources(const trace_resources&) = delete;
            trace_resources& operator=(const trace_resources&) = delete;

            template<typename T>
            gpu::buffer storage(const std::vector<T>& values)
            {
                gpu::buffer_descriptor descriptor{};
                descriptor.size = std::max<size_t>(values.size(), 1) * sizeof(T);
                descriptor.usage = gpu::buffer_usage_storage;
                std::vector<T> padded = values;
                padded.resize(std::max<size_t>(values.size(), 1));
                descriptor.initial_data = padded.data();
                const gpu::buffer buffer = device.create_buffer(descriptor);
                buffers.push_back(buffer);
                return buffer;
            }
        };
    } // namespace

    lightmap_baker::lightmap_baker(gpu::device& device) : m_device{&device} {}

    lightmap_baker::~lightmap_baker()
    {
        release();
    }

    void lightmap_baker::release()
    {
        gpu::device& device = *m_device;
        for (gpu::pipeline* pipeline : {&m_trace_pipeline, &m_resolve_pipeline, &m_distance_pipeline})
        {
            if (pipeline->valid())
            {
                device.destroy(*pipeline);
            }
            *pipeline = {};
        }
        for (gpu::bind_group_layout* layout : {&m_trace_layout, &m_resolve_layout})
        {
            if (layout->valid())
            {
                device.destroy(*layout);
            }
            *layout = {};
        }
        for (gpu::shader_module* shader : {&m_trace_shader, &m_resolve_shader, &m_distance_shader})
        {
            if (shader->valid())
            {
                device.destroy(*shader);
            }
            *shader = {};
        }
        if (m_no_sky.valid())
        {
            device.destroy(m_no_sky);
        }
        m_no_sky = {};
    }

    bool lightmap_baker::ensure_pipelines(std::string& error)
    {
        if (m_trace_pipeline.valid() && m_resolve_pipeline.valid() && m_distance_pipeline.valid())
        {
            return true;
        }
        gpu::device& device = *m_device;
        if (!device.features().compute)
        {
            error = "the device has no compute";
            return false;
        }
        namespace bindings = gpu::shader_bindings;
        try
        {
            gpu::shader_module_descriptor trace{};
            trace.stage = gpu::shader_stage::compute;
            trace.code = gpu::compile_library_shader(
                "passes/lightmap_bake.hlsl", gpu::shader_stage::compute, {}, device.shader_code_target());
            m_trace_shader = device.create_shader_module(trace);
            gpu::shader_module_descriptor resolve{};
            resolve.stage = gpu::shader_stage::compute;
            resolve.code = gpu::compile_library_shader("passes/lightmap_bake.hlsl",
                                                       gpu::shader_stage::compute,
                                                       {{"BAKE_RESOLVE", ""}},
                                                       device.shader_code_target());
            m_resolve_shader = device.create_shader_module(resolve);
            gpu::shader_module_descriptor distance{};
            distance.stage = gpu::shader_stage::compute;
            distance.code = gpu::compile_library_shader("passes/lightmap_bake.hlsl",
                                                        gpu::shader_stage::compute,
                                                        {{"BAKE_DISTANCE", ""}},
                                                        device.shader_code_target());
            m_distance_shader = device.create_shader_module(distance);
        }
        catch (const std::exception& e)
        {
            error = std::string{"the bake's shaders did not compile: "} + e.what();
            release();
            return false;
        }

        // Every dispatch's parameters lie in one buffer, each bound by a
        // dynamic offset into it.
        gpu::bind_group_layout_entry params_entry =
            compute_entry(bindings::lightmap_bake_params, gpu::binding_kind::uniform_buffer);
        params_entry.has_dynamic_offset = true;
        gpu::bind_group_layout_descriptor trace_layout{};
        trace_layout.entries.push_back(params_entry);
        for (const uint32_t binding : {bindings::lightmap_bake_triangles,
                                       bindings::lightmap_bake_nodes,
                                       bindings::lightmap_bake_texels,
                                       bindings::lightmap_bake_lights,
                                       bindings::lightmap_bake_accumulation})
        {
            trace_layout.entries.push_back(compute_entry(binding, gpu::binding_kind::storage_buffer));
        }
        gpu::bind_group_layout_entry sky_entry = compute_entry(bindings::lightmap_bake_sky, gpu::binding_kind::texture);
        sky_entry.dimension = gpu::texture_dimension::cube;
        trace_layout.entries.push_back(sky_entry);
        m_trace_layout = device.create_bind_group_layout(trace_layout);

        gpu::bind_group_layout_descriptor resolve_layout{};
        resolve_layout.entries.push_back(params_entry);
        resolve_layout.entries.push_back(
            compute_entry(bindings::lightmap_bake_accumulation, gpu::binding_kind::storage_buffer));
        gpu::bind_group_layout_entry output =
            compute_entry(bindings::lightmap_bake_output, gpu::binding_kind::storage_texture);
        output.storage_format = gpu::texture_format::rgba32_float;
        output.storage_access_mode = gpu::storage_access::write_only;
        resolve_layout.entries.push_back(output);
        m_resolve_layout = device.create_bind_group_layout(resolve_layout);

        gpu::compute_pipeline_descriptor trace_pipeline{};
        trace_pipeline.bind_group_layouts.push_back(m_trace_layout);
        trace_pipeline.compute_shader = m_trace_shader;
        m_trace_pipeline = device.create_compute_pipeline(trace_pipeline);
        gpu::compute_pipeline_descriptor resolve_pipeline{};
        resolve_pipeline.bind_group_layouts.push_back(m_resolve_layout);
        resolve_pipeline.compute_shader = m_resolve_shader;
        m_resolve_pipeline = device.create_compute_pipeline(resolve_pipeline);
        gpu::compute_pipeline_descriptor distance_pipeline{};
        distance_pipeline.bind_group_layouts.push_back(m_trace_layout);
        distance_pipeline.compute_shader = m_distance_shader;
        m_distance_pipeline = device.create_compute_pipeline(distance_pipeline);
        // A black sky cube, bound while the scene has no environment.
        gpu::texture_descriptor no_sky{};
        no_sky.dimension = gpu::texture_dimension::cube;
        no_sky.format = gpu::texture_format::rgba16_float;
        no_sky.width = 1;
        no_sky.height = 1;
        no_sky.array_layers = 6;
        no_sky.usage = gpu::texture_usage_sampled | gpu::texture_usage_copy_dst;
        m_no_sky = device.create_texture(no_sky);
        if (m_no_sky.valid())
        {
            const std::array<std::uint16_t, 4 * 6> zeros{};
            for (uint32_t face = 0; face < 6; ++face)
            {
                gpu::texture_write_region region{};
                region.layer = face;
                region.width = 1;
                region.height = 1;
                device.write_texture_region(m_no_sky, region, zeros.data() + face * 4, 4 * sizeof(std::uint16_t));
            }
        }
        if (!m_trace_layout.valid() || !m_resolve_layout.valid() || !m_trace_pipeline.valid() ||
            !m_resolve_pipeline.valid() || !m_distance_pipeline.valid() || !m_no_sky.valid())
        {
            error = "the bake's compute pipelines could not be created";
            release();
            return false;
        }
        return true;
    }

    // A trace in progress: its resources, what each dispatch binds, and the
    // pass and run of texels it reaches next.
    struct lightmap_trace::state
    {
        gpu::device* device{nullptr};
        std::unique_ptr<trace_resources> resources;
        gpu::pipeline pipeline{};
        gpu::pipeline resolve{};
        gpu::bind_group trace_bindings{};
        gpu::bind_group resolve_bindings{};
        uint32_t texel_count{0};
        uint32_t height{0};
        uint32_t per_pass{1};
        uint32_t total{1};
        uint32_t ranges{0};
        uint32_t passes{0};
        std::size_t stride{0};
        uint32_t pass{0};
        uint32_t range{0};
        float fraction{0.0f};
    };

    std::unique_ptr<lightmap_trace> lightmap_baker::begin_trace(std::span<const lightmap_bake_triangle> triangles,
                                                                std::span<const light_proxy> lights,
                                                                std::span<const assets::lightmap_texel> texels,
                                                                const lightmap_trace_options& options,
                                                                std::string& error)
    {
        auto state = std::make_unique<lightmap_trace::state>();
        if (texels.empty())
        {
            return std::unique_ptr<lightmap_trace>{new lightmap_trace{std::move(state)}};
        }
        if (!ensure_pipelines(error))
        {
            return nullptr;
        }
        gpu::device& device = *m_device;
        const auto texel_count = static_cast<uint32_t>(texels.size());

        // The triangles in the order the hierarchy's leaves name them.
        std::vector<assets::bvh_triangle> corners;
        corners.reserve(triangles.size());
        for (const lightmap_bake_triangle& t : triangles)
        {
            corners.push_back(assets::bvh_triangle{t.a, t.b, t.c});
        }
        const assets::bvh tree = assets::build_bvh(corners);
        // A walk holds at most one entry more than the tree is deep.
        assert(tree.depth + 1 < kernel_stack_size && "the hierarchy is deeper than the kernel's walk stack");
        if (tree.depth + 1 >= kernel_stack_size)
        {
            error = "the bake's hierarchy is deeper than the tracer's stack";
            return nullptr;
        }
        std::vector<gpu_triangle> gpu_triangles;
        gpu_triangles.reserve(tree.triangles.size());
        for (const uint32_t index : tree.triangles)
        {
            const lightmap_bake_triangle& t = triangles[index];
            const math::vec3 normal = math::cross(t.b - t.a, t.c - t.a);
            const float length = math::length(normal);
            gpu_triangle out;
            out.a = four(t.a);
            out.b = four(t.b);
            out.c = four(t.c);
            out.normal = four(length > 0.0f ? normal / length : math::vec3{0.0f, 0.0f, 1.0f});
            out.albedo = four(t.albedo);
            out.emissive = four(t.emissive);
            gpu_triangles.push_back(out);
        }
        std::vector<gpu_node> gpu_nodes;
        gpu_nodes.reserve(tree.nodes.size());
        for (const assets::bvh_node& node : tree.nodes)
        {
            gpu_nodes.push_back(gpu_node{
                {node.min.x, node.min.y, node.min.z}, node.first, {node.max.x, node.max.y, node.max.z}, node.count});
        }
        std::vector<gpu_texel> gpu_texels;
        gpu_texels.reserve(texels.size());
        for (const assets::lightmap_texel& texel : texels)
        {
            gpu_texels.push_back(gpu_texel{four(texel.position), four(texel.normal)});
        }
        std::vector<gpu_light> gpu_lights;
        for (const light_proxy& light : lights)
        {
            const uint32_t code = light_type_code(light.type);
            if (code == 0)
            {
                continue;
            }
            // A directional, spot or area light needs a direction; one
            // without would light everything with NaN.
            const float reach = math::length(light.direction);
            if (code != 2 && !(reach > 1e-8f))
            {
                continue;
            }
            gpu_light out;
            out.color = four(light.color * light.intensity);
            out.type = code;
            out.position_range = four(light.position, light.range);
            if (code >= 4)
            {
                // The surface's axes, as the lit materials' packing has
                // them (packed_lights.cpp): a rect's half extents or a
                // disc's radius axes, emitting along their cross product,
                // which is the light's direction; a tube's half axis and
                // its radius.
                const math::vec3 forward = light.direction / reach;
                const math::vec3 across = math::normalize(light.tangent);
                const math::vec3 up = math::cross(forward, across);
                const float two_sided = light.two_sided ? 1.0f : 0.0f;
                if (light.type == light_type::rect)
                {
                    out.direction_outer = four(across * (0.5f * light.width), two_sided);
                    out.attenuation_inner = four(up * (0.5f * light.height));
                }
                else if (light.type == light_type::disc)
                {
                    out.direction_outer = four(across * light.radius, two_sided);
                    out.attenuation_inner = four(up * light.radius);
                }
                else
                {
                    out.direction_outer = four(across * (0.5f * light.length));
                    out.attenuation_inner = {light.radius, 0.0f, 0.0f, 0.0f};
                }
                gpu_lights.push_back(out);
                continue;
            }
            out.direction_outer = four(math::normalize(light.direction), std::cos(light.outer_angle));
            out.attenuation_inner = {light.constant_attenuation,
                                     light.linear_attenuation,
                                     light.quadratic_attenuation,
                                     std::cos(light.inner_angle)};
            gpu_lights.push_back(out);
        }

        // What the device can hold, checked before anything is made: the
        // output's rows and each storage buffer's range.
        const gpu::device_limits& limits = device.limits();
        const uint64_t rows = (static_cast<uint64_t>(texel_count) + output_width - 1) / output_width;
        if (limits.max_texture_size_2d != 0 && rows > limits.max_texture_size_2d)
        {
            error = "the bake has more texels than the device's largest texture holds (" + std::to_string(texel_count) +
                    "); bake fewer or smaller lightmaps";
            return nullptr;
        }
        if (limits.max_storage_buffer_range != 0)
        {
            for (const uint64_t bytes : {static_cast<uint64_t>(gpu_texels.size()) * sizeof(gpu_texel),
                                         static_cast<uint64_t>(texel_count) * sizeof(std::array<float, 4>),
                                         static_cast<uint64_t>(gpu_triangles.size()) * sizeof(gpu_triangle),
                                         static_cast<uint64_t>(gpu_nodes.size()) * sizeof(gpu_node)})
            {
                if (bytes > limits.max_storage_buffer_range)
                {
                    error = "the bake's buffers are larger than the device's storage buffer range; bake fewer or "
                            "smaller lightmaps";
                    return nullptr;
                }
            }
        }

        state->resources = std::make_unique<trace_resources>(device);
        trace_resources& resources = *state->resources;
        const gpu::buffer triangle_buffer = resources.storage(gpu_triangles);
        const gpu::buffer node_buffer = resources.storage(gpu_nodes);
        const gpu::buffer texel_buffer = resources.storage(gpu_texels);
        const gpu::buffer light_buffer = resources.storage(gpu_lights);
        const gpu::buffer accumulation = resources.storage(std::vector<std::array<float, 4>>(texels.size()));
        const uint32_t height = (texel_count + output_width - 1) / output_width;
        gpu::texture_descriptor output_descriptor{};
        output_descriptor.format = gpu::texture_format::rgba32_float;
        output_descriptor.width = output_width;
        output_descriptor.height = height;
        output_descriptor.usage = gpu::texture_usage_storage | gpu::texture_usage_copy_src;
        resources.output = device.create_texture(output_descriptor);
        for (const gpu::buffer buffer : resources.buffers)
        {
            if (!buffer.valid())
            {
                error = "the bake's buffers could not be created";
                return nullptr;
            }
        }
        if (!resources.output.valid())
        {
            error = "the bake's output texture could not be created";
            return nullptr;
        }

        namespace bindings = gpu::shader_bindings;
        const uint32_t per_pass = std::clamp(options.samples_per_pass, 1u, max_samples_per_pass);
        const uint32_t total = std::max(options.samples, 1u);
        const bool has_sky = options.sky_cube.valid();
        const gpu::texture sky = has_sky ? options.sky_cube : m_no_sky;
        const uint32_t ranges = (texel_count + texels_per_dispatch - 1) / texels_per_dispatch;
        const uint32_t passes = (total + per_pass - 1) / per_pass;

        // Every dispatch's parameters, in the order they run, in one buffer
        // bound at a dynamic offset per dispatch, and two bind groups made
        // once: nothing is created per dispatch, so a long bake outside a
        // frame leaves nothing waiting to be released.
        const uint32_t alignment = std::max(device.limits().uniform_buffer_offset_alignment, 16u);
        const std::size_t stride = (sizeof(gpu_params) + alignment - 1) / alignment * alignment;
        // One entry per dispatch, each reached by a 32-bit dynamic offset:
        // refused before anything is allocated when there would be too many.
        constexpr std::size_t max_params_bytes = std::size_t{64} << 20;
        if (static_cast<std::size_t>(passes) * ranges * stride > max_params_bytes)
        {
            error = "the bake has too many passes for its texels (" + std::to_string(passes) + " passes of " +
                    std::to_string(ranges) + " runs); trace fewer samples, or more paths per pass up to 64";
            return nullptr;
        }
        std::vector<std::byte> all_params(stride * static_cast<std::size_t>(passes) * ranges);
        for (uint32_t pass = 0; pass < passes; ++pass)
        {
            for (uint32_t range = 0; range < ranges; ++range)
            {
                gpu_params params{};
                params.texel_count = texel_count;
                params.sample_base = pass * per_pass;
                params.samples_per_pass = std::min(per_pass, total - pass * per_pass);
                params.bounces = options.bounces;
                params.seed = options.seed;
                params.light_count = static_cast<uint32_t>(gpu_lights.size());
                params.width = output_width;
                params.node_count = static_cast<uint32_t>(gpu_nodes.size());
                params.texel_offset = range * texels_per_dispatch;
                params.sky = four(options.sky, has_sky ? 1.0f : 0.0f);
                params.ray = {options.ray_bias, options.reach, options.lobe_power, 0.0f};
                std::memcpy(all_params.data() + (static_cast<std::size_t>(pass) * ranges + range) * stride,
                            &params,
                            sizeof(params));
            }
        }
        gpu::buffer_descriptor params_descriptor{};
        params_descriptor.size = all_params.size();
        params_descriptor.usage = gpu::buffer_usage_uniform;
        params_descriptor.initial_data = all_params.data();
        const gpu::buffer params_buffer = device.create_buffer(params_descriptor);
        resources.buffers.push_back(params_buffer);
        if (!params_buffer.valid())
        {
            error = "the bake's parameters could not be created";
            return nullptr;
        }
        gpu::binding_value params_value =
            buffer_value(bindings::lightmap_bake_params, gpu::binding_kind::uniform_buffer, params_buffer);
        params_value.size = sizeof(gpu_params);

        gpu::bind_group_descriptor trace_group{};
        trace_group.layout = m_trace_layout;
        trace_group.entries.push_back(params_value);
        trace_group.entries.push_back(
            buffer_value(bindings::lightmap_bake_accumulation, gpu::binding_kind::storage_buffer, accumulation));
        trace_group.entries.push_back(
            buffer_value(bindings::lightmap_bake_triangles, gpu::binding_kind::storage_buffer, triangle_buffer));
        trace_group.entries.push_back(
            buffer_value(bindings::lightmap_bake_nodes, gpu::binding_kind::storage_buffer, node_buffer));
        trace_group.entries.push_back(
            buffer_value(bindings::lightmap_bake_texels, gpu::binding_kind::storage_buffer, texel_buffer));
        trace_group.entries.push_back(
            buffer_value(bindings::lightmap_bake_lights, gpu::binding_kind::storage_buffer, light_buffer));
        gpu::binding_value sky_value{};
        sky_value.binding = bindings::lightmap_bake_sky;
        sky_value.kind = gpu::binding_kind::texture;
        sky_value.texture_value = sky;
        trace_group.entries.push_back(sky_value);
        gpu::bind_group_descriptor resolve_group{};
        resolve_group.layout = m_resolve_layout;
        resolve_group.entries.push_back(params_value);
        resolve_group.entries.push_back(
            buffer_value(bindings::lightmap_bake_accumulation, gpu::binding_kind::storage_buffer, accumulation));
        gpu::binding_value output{};
        output.binding = bindings::lightmap_bake_output;
        output.kind = gpu::binding_kind::storage_texture;
        output.texture_value = resources.output;
        resolve_group.entries.push_back(output);
        resources.groups.push_back(device.create_bind_group(trace_group));
        resources.groups.push_back(device.create_bind_group(resolve_group));
        const gpu::bind_group trace_bindings = resources.groups[0];
        const gpu::bind_group resolve_bindings = resources.groups[1];
        if (!trace_bindings.valid() || !resolve_bindings.valid())
        {
            error = "the bake's bindings could not be created";
            return nullptr;
        }

        state->device = &device;
        state->pipeline =
            options.quantity == lightmap_trace_quantity::distance ? m_distance_pipeline : m_trace_pipeline;
        state->resolve = m_resolve_pipeline;
        state->trace_bindings = trace_bindings;
        state->resolve_bindings = resolve_bindings;
        state->texel_count = texel_count;
        state->height = height;
        state->per_pass = per_pass;
        state->total = total;
        state->ranges = ranges;
        state->passes = passes;
        state->stride = stride;
        return std::unique_ptr<lightmap_trace>{new lightmap_trace{std::move(state)}};
    }

    lightmap_trace::lightmap_trace(std::unique_ptr<state> state) : m_state{std::move(state)} {}

    lightmap_trace::~lightmap_trace() = default;

    bool lightmap_trace::done() const noexcept
    {
        return m_state->pass >= m_state->passes;
    }

    float lightmap_trace::fraction() const noexcept
    {
        return done() ? 1.0f : m_state->fraction;
    }

    bool lightmap_trace::step(std::string& error)
    {
        // Each pass's paths, a run of texels at a time, its running average
        // written out and its first texel read back, which waits for the
        // run, before the next is submitted: no submission runs long, and
        // the progress is real. The last pass's averages are the result.
        state& run = *m_state;
        if (done())
        {
            return true;
        }
        gpu::device& device = *run.device;
        const uint32_t pass = run.pass;
        const uint32_t range = run.range;
        const uint32_t offset = range * texels_per_dispatch;
        const auto dynamic = static_cast<uint32_t>((static_cast<std::size_t>(pass) * run.ranges + range) * run.stride);
        const uint32_t groups =
            (std::min(texels_per_dispatch, run.texel_count - offset) + workgroup_size - 1) / workgroup_size;
        std::unique_ptr<gpu::command_encoder> encoder = device.create_command_encoder();
        encoder->push_debug_group("lightmap bake");
        {
            auto compute = encoder->begin_compute_pass();
            compute->set_pipeline(run.pipeline);
            compute->set_bind_group(0, run.trace_bindings, std::span<const uint32_t>{&dynamic, 1});
            compute->dispatch(groups, 1, 1);
            compute->end();
        }
        {
            auto compute = encoder->begin_compute_pass();
            compute->set_pipeline(run.resolve);
            compute->set_bind_group(0, run.resolve_bindings, std::span<const uint32_t>{&dynamic, 1});
            compute->dispatch(groups, 1, 1);
            compute->end();
        }
        encoder->pop_debug_group();
        device.submit(std::move(encoder));

        gpu::texture_copy_region corner{};
        corner.x = offset % output_width;
        corner.y = offset / output_width;
        corner.width = 1;
        corner.height = 1;
        std::array<float, 4> first{};
        if (!device.read_texture(run.resources->output, corner, first.data(), sizeof(first)))
        {
            error = "the bake's light could not be read back";
            return false;
        }
        const uint32_t traced = pass * run.per_pass;
        const uint32_t samples = std::min(run.per_pass, run.total - traced);
        run.fraction = (static_cast<float>(traced) +
                        static_cast<float>(samples) * static_cast<float>(range + 1) / static_cast<float>(run.ranges)) /
                       static_cast<float>(run.total);
        if (++run.range == run.ranges)
        {
            run.range = 0;
            ++run.pass;
        }
        return true;
    }

    std::optional<std::vector<core::math::vec3>> lightmap_trace::finish(std::string& error)
    {
        state& run = *m_state;
        if (run.texel_count == 0)
        {
            return std::vector<core::math::vec3>{};
        }
        if (!done())
        {
            error = "the bake's trace has not run all its passes";
            return std::nullopt;
        }
        gpu::texture_copy_region whole{};
        whole.width = output_width;
        whole.height = run.height;
        std::vector<std::array<float, 4>> read(static_cast<size_t>(output_width) * run.height);
        if (!run.device->read_texture(run.resources->output, whole, read.data(), read.size() * sizeof(read[0])))
        {
            error = "the bake's light could not be read back";
            return std::nullopt;
        }
        std::vector<core::math::vec3> light(run.texel_count);
        for (size_t i = 0; i < light.size(); ++i)
        {
            light[i] = math::vec3{read[i][0], read[i][1], read[i][2]};
        }
        return light;
    }

    std::optional<std::vector<core::math::vec3>>
    lightmap_baker::trace(std::span<const lightmap_bake_triangle> triangles,
                          std::span<const light_proxy> lights,
                          std::span<const assets::lightmap_texel> texels,
                          const lightmap_trace_options& options,
                          const lightmap_bake_progress& progress,
                          std::string& error)
    {
        const std::unique_ptr<lightmap_trace> run = begin_trace(triangles, lights, texels, options, error);
        if (run == nullptr)
        {
            return std::nullopt;
        }
        while (!run->done())
        {
            if (!run->step(error))
            {
                return std::nullopt;
            }
            if (progress && !progress(run->fraction()))
            {
                error = "the bake was stopped";
                return std::nullopt;
            }
        }
        return run->finish(error);
    }
} // namespace rendering_engine
