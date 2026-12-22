// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "render"

#include <rendering_engine/hair/hair_renderer.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <exception>
#include <limits>

#include <core/log.hpp>
#include <core/math/math.hpp>
#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/buffer.hpp>
#include <rendering_engine/gpu/command_encoder.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/render_target.hpp>
#include <rendering_engine/gpu/shader.hpp>
#include <rendering_engine/gpu/shader_hot_reload.hpp>
#include <rendering_engine/gpu/shader_library.hpp>
#include <rendering_engine/gpu/texture.hpp>
#include <rendering_engine/hair/hair_simulator.hpp>
#include <rendering_engine/lighting/light_selection.hpp>
#include <rendering_engine/mesh_lod.hpp>
#include <rendering_engine/passes/frame_resources.hpp>
#include <rendering_engine/passes/pass.hpp>
#include <rendering_engine/passes/resource_store.hpp>
#include <rendering_engine/render_feature_plan.hpp>
#include <rendering_engine/render_proxies.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/view.hpp>
#include <rendering_engine/view_depth.hpp>
#include <rendering_engine/view_resources.hpp>

namespace rendering_engine
{
    namespace
    {
        namespace math = core::math;

        static_assert(scene_frame_block_count == 3, "the hair renderer keeps three per-frame offsets");

        enum shader_index : std::size_t
        {
            scene_vertex,
            scene_fragment,
            depth_vertex,
            depth_fragment,
            opacity_vertex,
            opacity_fragment,
            scene_depth_vertex,
            scene_depth_fragment,
        };

        float hash_unit(std::uint32_t value)
        {
            value ^= value >> 16;
            value *= 0x7feb352dU;
            value ^= value >> 15;
            value *= 0x846ca68bU;
            value ^= value >> 16;
            return static_cast<float>(value >> 8) / static_cast<float>(1u << 24);
        }

        // The largest axis of a frame: what the strands' units are scaled by into render units.
        float frame_scale(const math::mat4& frame)
        {
            return std::max({math::length(math::vec3{frame.m[0], frame.m[1], frame.m[2]}),
                             math::length(math::vec3{frame.m[4], frame.m[5], frame.m[6]}),
                             math::length(math::vec3{frame.m[8], frame.m[9], frame.m[10]})});
        }

        gpu::buffer make_storage(gpu::device& device,
                                 std::size_t size,
                                 const void* data,
                                 const char* name,
                                 gpu::buffer_usage_hint hint = gpu::buffer_usage_hint::static_data)
        {
            gpu::buffer_descriptor descriptor{};
            descriptor.hint = hint;
            // A storage binding needs bytes behind it; what a buffer starts with is padded out to them.
            descriptor.size = std::max<std::size_t>(size, 16);
            descriptor.usage = gpu::buffer_usage_storage | gpu::buffer_usage_copy_dst;
            std::vector<std::byte> padded;
            if (data != nullptr)
            {
                padded.assign(descriptor.size, std::byte{0});
                std::memcpy(padded.data(), data, size);
                descriptor.initial_data = padded.data();
            }
            gpu::buffer buffer = device.create_buffer(descriptor);
            if (buffer.valid())
            {
                device.set_debug_name(buffer, name);
            }
            return buffer;
        }

        template<typename Handle>
        void destroy_handle(gpu::device& device, Handle& handle)
        {
            if (handle.valid())
            {
                device.destroy(handle);
                handle = {};
            }
        }
    } // namespace

    float hair_card_spacing(const assets::strand_asset& strands)
    {
        const float spacing = hair_guide_spacing(strands);
        if (spacing > 0.0f)
        {
            return spacing;
        }
        // Fewer than two guides: the spread of the roots they stand for.
        const assets::strand_set& render = strands.render;
        float spread = 0.0f;
        bool any = false;
        const float big = std::numeric_limits<float>::max();
        math::vec3 low{big, big, big};
        math::vec3 high{-big, -big, -big};
        for (std::size_t s = 0; s < render.count(); ++s)
        {
            if (render.offsets[s] >= render.offsets[s + 1] || render.offsets[s] >= render.points.size())
            {
                continue;
            }
            const math::vec3& root = render.points[render.offsets[s]];
            low = math::vec3{std::min(low.x, root.x), std::min(low.y, root.y), std::min(low.z, root.z)};
            high = math::vec3{std::max(high.x, root.x), std::max(high.y, root.y), std::max(high.z, root.z)};
            any = true;
        }
        if (any)
        {
            spread = math::length(high - low);
        }
        return std::max(spread, hair_min_card_spacing);
    }

    float hair_point_radius(const assets::strand_set& set, std::size_t point) noexcept
    {
        const float radius = point < set.radii.size() ? set.radii[point] : 0.0f;
        return radius > 0.0f ? radius : hair_default_radius;
    }

    std::vector<math::vec4> pack_hair_point_info(const assets::strand_asset& strands, bool cards, float spacing)
    {
        const assets::strand_set& set = cards ? strands.guides : strands.render;
        const float card_half_width = 0.5f * hair_card_width * (spacing > 0.0f ? spacing : hair_card_spacing(strands));
        std::vector<math::vec4> info;
        info.reserve(set.points.size());
        for (std::size_t s = 0; s < set.count(); ++s)
        {
            const std::size_t first = set.offsets[s];
            const std::size_t count = set.offsets[s + 1] - first;
            const float hash = hash_unit(static_cast<std::uint32_t>(s) * 2654435761U + (cards ? 1u : 0u));
            for (std::size_t k = 0; k < count; ++k)
            {
                const float t = count > 1 ? static_cast<float>(k) / static_cast<float>(count - 1) : 0.0f;
                const float radius = cards ? card_half_width : hair_point_radius(set, first + k);
                info.push_back({radius, t, k + 1 == count ? 1.0f : 0.0f, hash});
            }
        }
        return info;
    }

    float hair_card_coverage(const assets::strand_asset& strands, float width_scale, float spacing)
    {
        const std::size_t guides = strands.guides.count();
        if (spacing <= 0.0f)
        {
            spacing = hair_card_spacing(strands);
        }
        if (guides == 0)
        {
            return 1.0f;
        }
        double width = 0.0;
        for (std::size_t s = 0; s < strands.render.count(); ++s)
        {
            const std::size_t first = strands.render.offsets[s];
            const std::size_t last = strands.render.offsets[s + 1];
            double sum = 0.0;
            for (std::size_t p = first; p < last; ++p)
            {
                sum += hair_point_radius(strands.render, p);
            }
            width += last > first ? 2.0 * sum / static_cast<double>(last - first) : 0.0;
        }
        const double share =
            width * std::max(width_scale, 0.0f) / (static_cast<double>(guides) * hair_card_width * spacing);
        return static_cast<float>(std::clamp(share, 0.0, 1.0));
    }

    math::mat4 hair_opacity_view_projection(const math::aabb& bounds,
                                            const math::vec3& direction,
                                            float& depth_range,
                                            float& pixels_per_unit)
    {
        const math::vec3 dir = math::normalize(direction);
        const math::mat4 rotation = math::look_at(math::vec3{0.0f, 0.0f, 0.0f}, dir, math::reference_up(dir));
        const float big = std::numeric_limits<float>::max();
        math::vec3 low{big, big, big};
        math::vec3 high{-big, -big, -big};
        for (int corner = 0; corner < 8; ++corner)
        {
            const math::vec3 point{(corner & 1) != 0 ? bounds.max.x : bounds.min.x,
                                   (corner & 2) != 0 ? bounds.max.y : bounds.min.y,
                                   (corner & 4) != 0 ? bounds.max.z : bounds.min.z};
            const math::vec3 light = hair_frame_point(rotation, point);
            low = math::vec3{std::min(low.x, light.x), std::min(low.y, light.y), std::min(low.z, light.z)};
            high = math::vec3{std::max(high.x, light.x), std::max(high.y, light.y), std::max(high.z, light.z)};
        }
        // A square box, so a texel is as wide as it is high, and a little deeper than the hair at both ends.
        const float half = 0.5f * std::max({high.x - low.x, high.y - low.y, 1e-3f});
        const float cx = 0.5f * (low.x + high.x);
        const float cy = 0.5f * (low.y + high.y);
        const float pad = 0.01f * std::max(high.z - low.z, 1e-3f);
        depth_range = high.z - low.z + 2.0f * pad;
        pixels_per_unit = static_cast<float>(hair_opacity_map_size) / (2.0f * half);
        // View space looks down -z: the near plane on the light's side.
        const math::mat4 projection =
            math::ortho(cx - half, cx + half, cy - half, cy + half, -(high.z + pad), -(low.z - pad));
        return projection * rotation;
    }

    // One hair's buffers, opacity map and bind groups.
    struct hair_renderer::instance
    {
        std::uint64_t id{0};
        std::shared_ptr<const assets::strand_asset> strands;
        const hair_proxy* proxy{nullptr};
        gpu::buffer strand_info{};
        gpu::buffer guide_info{};
        // The guides placed by their frames, written each frame on a device without the simulation.
        gpu::buffer rest_guides{};
        std::vector<math::vec4> rest_points;
        // The points each level draws this frame and the group over them, made again when the points change.
        std::array<gpu::buffer, 2> points{};
        std::array<gpu::buffer, 2> bound_points{};
        std::array<gpu::bind_group, 2> groups{};
        std::array<std::uint32_t, 2> point_counts{};
        float card_spacing{0.0f};
        float card_coverage{1.0f};
        // The width scale @ref card_coverage was worked out for.
        float coverage_scale{-1.0f};
        hair_level level{hair_level::strands};
        math::aabb bounds{};
        // The deep opacity map: its front depth, its layers and the groups the opacity and scene draws read.
        gpu::texture front{};
        gpu::texture opacity{};
        gpu::render_target front_target{};
        gpu::render_target opacity_target{};
        gpu::bind_group front_group{};
        gpu::bind_group opacity_group{};
        // One more than the frame index its opacity map was last drawn in.
        std::uint64_t opacity_frame{0};
        bool failed{false};
        bool seen{false};
    };

    // One hair's draws in the view.
    struct hair_renderer::view_draw
    {
        instance* state{nullptr};
        gpu::bind_group group{};
        std::uint32_t vertices{0};
        std::uint32_t scene_offset{0};
        std::uint32_t front_offset{0};
        std::uint32_t opacity_offset{0};
        // Whether the scene draw reads the opacity map, and whether this view draws it.
        bool opacity_map{false};
        bool draws_opacity{false};
    };

    hair_renderer::hair_renderer(gpu::device& device,
                                 gpu::bind_group_layout scene_frame_layout,
                                 std::uint32_t shadow_resolution)
        : m_device(&device), m_frame_layout(scene_frame_layout),
          m_shadow_resolution(plan_render_features(device).clamp_texture_size(std::max(shadow_resolution, 1u)))
    {
        try
        {
            gpu::bind_group_layout_descriptor data{};
            gpu::bind_group_layout_entry params{0, gpu::binding_kind::uniform_buffer};
            params.stages = gpu::shader_stages_vertex | gpu::shader_stages_fragment;
            params.has_dynamic_offset = true;
            data.entries.push_back(params);
            for (std::uint32_t b = 1; b <= 2; ++b)
            {
                gpu::bind_group_layout_entry entry{b, gpu::binding_kind::storage_buffer};
                entry.stages = gpu::shader_stages_vertex;
                entry.storage_access_mode = gpu::storage_access::read_only;
                data.entries.push_back(entry);
            }
            m_data_layout = device.create_bind_group_layout(data);

            gpu::bind_group_layout_descriptor front{};
            gpu::bind_group_layout_entry front_entry{0, gpu::binding_kind::texture};
            front_entry.stages = gpu::shader_stages_fragment;
            front.entries.push_back(front_entry);
            m_front_layout = device.create_bind_group_layout(front);

            gpu::bind_group_layout_descriptor opacity = front;
            gpu::bind_group_layout_entry layers_entry{1, gpu::binding_kind::texture};
            layers_entry.stages = gpu::shader_stages_fragment;
            opacity.entries.push_back(layers_entry);
            m_opacity_layout = device.create_bind_group_layout(opacity);
            if (!m_data_layout.valid() || !m_front_layout.valid() || !m_opacity_layout.valid() ||
                !m_frame_layout.valid())
            {
                return;
            }

            const auto shader = [&](const char* pass, gpu::shader_stage stage)
            { return gpu::create_library_shader_module(device, {"passes/hair.hlsl", {{"HAIR_PASS", pass}}}, stage); };
            m_shaders[scene_vertex] = shader("0", gpu::shader_stage::vertex);
            m_shaders[scene_fragment] = shader("0", gpu::shader_stage::fragment);
            m_shaders[depth_vertex] = shader("1", gpu::shader_stage::vertex);
            m_shaders[depth_fragment] = shader("1", gpu::shader_stage::fragment);
            m_shaders[opacity_vertex] = shader("2", gpu::shader_stage::vertex);
            m_shaders[opacity_fragment] = shader("2", gpu::shader_stage::fragment);
            m_shaders[scene_depth_vertex] = shader("3", gpu::shader_stage::vertex);
            m_shaders[scene_depth_fragment] = shader("3", gpu::shader_stage::fragment);
            for (const gpu::shader_module& module : m_shaders)
            {
                if (!module.valid())
                {
                    return;
                }
            }

            gpu::pipeline_descriptor scene{};
            scene.vertex_shader = m_shaders[scene_vertex];
            scene.fragment_shader = m_shaders[scene_fragment];
            scene.rasterizer.cull = gpu::cull_mode::none;
            scene.depth.compare = view_depth_compare_equal;
            scene.depth.write_enabled = false;
            scene.blend.enabled = true;
            scene.blend.src = gpu::blend_factor::src_alpha;
            scene.blend.dst = gpu::blend_factor::one_minus_src_alpha;
            scene.blend.write_mask = gpu::color_write_red | gpu::color_write_green | gpu::color_write_blue;
            scene.attachments = {
                gpu::attachment_formats::single_color(view_scene_color_format, true, view_scene_depth_format)};
            scene.bind_group_layouts = {m_frame_layout, m_data_layout, m_opacity_layout};
            m_scene_pipeline = device.create_pipeline(scene);

            // The depth of what covers at least half of a pixel, in the same pass, writing no colour.
            gpu::pipeline_descriptor scene_depth{};
            scene_depth.vertex_shader = m_shaders[scene_depth_vertex];
            scene_depth.fragment_shader = m_shaders[scene_depth_fragment];
            scene_depth.rasterizer.cull = gpu::cull_mode::none;
            scene_depth.depth.compare = view_depth_compare;
            scene_depth.blend.write_mask = 0;
            scene_depth.attachments = scene.attachments;
            scene_depth.bind_group_layouts = {m_frame_layout, m_data_layout};
            m_scene_depth_pipeline = device.create_pipeline(scene_depth);

            gpu::pipeline_descriptor depth{};
            depth.vertex_shader = m_shaders[depth_vertex];
            depth.fragment_shader = m_shaders[depth_fragment];
            depth.rasterizer.cull = gpu::cull_mode::none;
            depth.attachments = {gpu::attachment_formats::depth_only(gpu::texture_format::depth32_float)};
            depth.bind_group_layouts = {m_data_layout};
            m_depth_pipeline = device.create_pipeline(depth);

            gpu::pipeline_descriptor layers{};
            layers.vertex_shader = m_shaders[opacity_vertex];
            layers.fragment_shader = m_shaders[opacity_fragment];
            layers.rasterizer.cull = gpu::cull_mode::none;
            layers.depth.test_enabled = false;
            layers.depth.write_enabled = false;
            layers.depth.compare = gpu::compare_function::always;
            layers.blend.enabled = true;
            layers.blend.src = gpu::blend_factor::one;
            layers.blend.dst = gpu::blend_factor::one;
            layers.attachments = {gpu::attachment_formats::single_color(gpu::texture_format::rgba16_float)};
            layers.bind_group_layouts = {m_data_layout, m_front_layout};
            m_opacity_pipeline = device.create_pipeline(layers);
        }
        catch (const std::exception& error)
        {
            LOG_WRN("hair: the hair's shaders could not be built (%s); no hair is drawn", error.what());
            return;
        }
        m_supported = m_scene_pipeline.valid() && m_scene_depth_pipeline.valid() && m_depth_pipeline.valid() &&
                      m_opacity_pipeline.valid();
        if (!m_supported)
        {
            LOG_WRN("hair: the hair's pipelines could not be made; no hair is drawn");
        }
    }

    hair_renderer::~hair_renderer()
    {
        auto& device = *m_device;
        for (const std::unique_ptr<instance>& state : m_instances)
        {
            release_instance(*state);
        }
        for (gpu::render_target& target : m_shadow_targets)
        {
            destroy_handle(device, target);
        }
        destroy_handle(device, m_scene_pipeline);
        destroy_handle(device, m_scene_depth_pipeline);
        destroy_handle(device, m_depth_pipeline);
        destroy_handle(device, m_opacity_pipeline);
        for (gpu::shader_module& module : m_shaders)
        {
            destroy_handle(device, module);
        }
        destroy_handle(device, m_data_layout);
        destroy_handle(device, m_front_layout);
        destroy_handle(device, m_opacity_layout);
    }

    void hair_renderer::release_instance(instance& state)
    {
        auto& device = *m_device;
        for (gpu::bind_group& group : state.groups)
        {
            destroy_handle(device, group);
        }
        state.bound_points = {};
        state.points = {};
        destroy_handle(device, state.front_group);
        destroy_handle(device, state.opacity_group);
        destroy_handle(device, state.front_target);
        destroy_handle(device, state.opacity_target);
        destroy_handle(device, state.front);
        destroy_handle(device, state.opacity);
        destroy_handle(device, state.strand_info);
        destroy_handle(device, state.guide_info);
        destroy_handle(device, state.rest_guides);
        state.strands.reset();
    }

    bool hair_renderer::make_static(instance& state, const hair_proxy& proxy)
    {
        release_instance(state);
        state.strands = proxy.strands;
        const assets::strand_asset& strands = *proxy.strands;
        state.card_spacing = hair_card_spacing(strands);
        const std::vector<math::vec4> strand_info = pack_hair_point_info(strands, false, state.card_spacing);
        const std::vector<math::vec4> guide_info = pack_hair_point_info(strands, true, state.card_spacing);
        state.strand_info =
            make_storage(*m_device, strand_info.size() * sizeof(math::vec4), strand_info.data(), "hair strand info");
        state.guide_info =
            make_storage(*m_device, guide_info.size() * sizeof(math::vec4), guide_info.data(), "hair guide info");
        state.rest_guides = make_storage(*m_device,
                                         strands.guides.points.size() * sizeof(math::vec4),
                                         nullptr,
                                         "hair rest guides",
                                         gpu::buffer_usage_hint::dynamic_data);
        state.coverage_scale = -1.0f;
        return state.strand_info.valid() && state.guide_info.valid() && state.rest_guides.valid();
    }

    bool hair_renderer::make_opacity_map(instance& state)
    {
        if (state.opacity_group.valid())
        {
            return true;
        }
        auto& device = *m_device;
        gpu::texture_descriptor texture{};
        texture.width = hair_opacity_map_size;
        texture.height = hair_opacity_map_size;
        texture.usage = gpu::texture_usage_default | gpu::texture_usage_render_attachment;
        texture.min_filter = gpu::filter_mode::nearest;
        texture.mag_filter = gpu::filter_mode::nearest;
        texture.mipmap_filter = gpu::mipmap_mode::none;
        texture.format = gpu::texture_format::depth32_float;
        state.front = device.create_texture(texture);
        texture.format = gpu::texture_format::rgba16_float;
        state.opacity = device.create_texture(texture);
        if (!state.front.valid() || !state.opacity.valid())
        {
            return false;
        }

        gpu::render_target_descriptor front{};
        front.width = hair_opacity_map_size;
        front.height = hair_opacity_map_size;
        front.with_depth = true;
        front.depth.format = gpu::texture_format::depth32_float;
        front.depth.texture = state.front;
        state.front_target = device.create_render_target(front);
        gpu::render_target_descriptor layers{};
        layers.width = hair_opacity_map_size;
        layers.height = hair_opacity_map_size;
        layers.color.push_back({gpu::texture_format::rgba16_float, state.opacity});
        state.opacity_target = device.create_render_target(layers);

        gpu::binding_value front_value{};
        front_value.binding = 0;
        front_value.kind = gpu::binding_kind::texture;
        front_value.texture_value = state.front;
        gpu::binding_value layers_value = front_value;
        layers_value.binding = 1;
        layers_value.texture_value = state.opacity;
        gpu::bind_group_descriptor front_group{};
        front_group.layout = m_front_layout;
        front_group.entries = {front_value};
        state.front_group = device.create_bind_group(front_group);
        gpu::bind_group_descriptor opacity_group{};
        opacity_group.layout = m_opacity_layout;
        opacity_group.entries = {front_value, layers_value};
        state.opacity_group = device.create_bind_group(opacity_group);
        return state.front_target.valid() && state.opacity_target.valid() && state.front_group.valid() &&
               state.opacity_group.valid();
    }

    gpu::bind_group hair_renderer::data_group(instance& state, hair_level level)
    {
        const auto index = static_cast<std::size_t>(level);
        if (!state.points[index].valid())
        {
            return {};
        }
        if (state.groups[index].valid() && state.bound_points[index] == state.points[index])
        {
            return state.groups[index];
        }
        destroy_handle(*m_device, state.groups[index]);
        gpu::bind_group_descriptor descriptor{};
        descriptor.layout = m_data_layout;
        gpu::binding_value params{};
        params.binding = 0;
        params.kind = gpu::binding_kind::uniform_buffer;
        params.buffer_value = m_device->upload_buffer();
        params.size = sizeof(gpu_hair_draw);
        gpu::binding_value points{};
        points.binding = 1;
        points.kind = gpu::binding_kind::storage_buffer;
        points.buffer_value = state.points[index];
        gpu::binding_value info = points;
        info.binding = 2;
        info.buffer_value = level == hair_level::cards ? state.guide_info : state.strand_info;
        descriptor.entries = {params, points, info};
        state.groups[index] = m_device->create_bind_group(descriptor);
        state.bound_points[index] = state.points[index];
        return state.groups[index];
    }

    void hair_renderer::update(const render_world& world, const hair_simulator* simulator)
    {
        m_frame.clear();
        if (!m_supported)
        {
            return;
        }
        world.collect_drawn_hair(m_drawn);
        for (const std::unique_ptr<instance>& state : m_instances)
        {
            state->seen = false;
        }
        const std::vector<hair_frame_entry>* stepped =
            simulator != nullptr && simulator->supported() ? &simulator->frame() : nullptr;
        for (const hair_proxy* proxy : m_drawn)
        {
            if (proxy->strands == nullptr)
            {
                continue;
            }
            auto found = std::find_if(m_instances.begin(),
                                      m_instances.end(),
                                      [&](const std::unique_ptr<instance>& state) { return state->id == proxy->id; });
            if (found == m_instances.end())
            {
                m_instances.push_back(std::make_unique<instance>());
                found = std::prev(m_instances.end());
                (*found)->id = proxy->id;
            }
            instance& state = **found;
            state.seen = true;
            state.proxy = proxy;
            if (state.strands != proxy->strands)
            {
                state.failed = !make_static(state, *proxy);
                state.strands = proxy->strands;
                if (state.failed)
                {
                    LOG_WRN("hair: the buffers of a hair of %zu strands could not be made; it is not drawn",
                            proxy->strands->render.count());
                }
            }
            if (state.coverage_scale != proxy->appearance.width_scale)
            {
                state.coverage_scale = proxy->appearance.width_scale;
                state.card_coverage = hair_card_coverage(*proxy->strands, state.coverage_scale, state.card_spacing);
            }
            const assets::strand_set& guides = proxy->strands->guides;
            // A hair of no guide has no frame to place it by, and draws nothing.
            if (state.failed || guides.count() == 0 || proxy->frames.size() < guides.count())
            {
                continue;
            }

            state.points = {};
            state.point_counts = {};
            const hair_frame_entry* entry = nullptr;
            if (stepped != nullptr)
            {
                const auto match = std::find_if(
                    stepped->begin(), stepped->end(), [&](const hair_frame_entry& e) { return e.proxy == proxy; });
                entry = match != stepped->end() ? &*match : nullptr;
            }
            if (entry != nullptr)
            {
                state.points[0] = entry->points;
                state.point_counts[0] = entry->point_count;
                state.points[1] = entry->guide_points;
                state.point_counts[1] = entry->guide_point_count;
            }
            else if (stepped == nullptr)
            {
                // No simulation: the guides in their rest shape, placed by their roots' frames.
                state.rest_points.resize(guides.points.size());
                for (std::size_t g = 0; g < guides.count(); ++g)
                {
                    for (std::size_t p = guides.offsets[g]; p < guides.offsets[g + 1]; ++p)
                    {
                        const math::vec3 placed = hair_frame_point(proxy->frames[g], guides.points[p]);
                        state.rest_points[p] = {placed.x, placed.y, placed.z, 1.0f};
                    }
                }
                if (!state.rest_points.empty())
                {
                    m_device->write_buffer(
                        state.rest_guides, state.rest_points.data(), state.rest_points.size() * sizeof(math::vec4));
                }
                state.points[1] = state.rest_guides;
                state.point_counts[1] = static_cast<std::uint32_t>(guides.points.size());
            }
            else
            {
                // Stepped by the simulator, which could not make its buffers: not drawn.
                continue;
            }
            if (!state.points[0].valid())
            {
                state.level = hair_level::cards;
            }
            state.bounds = hair_bounds(*proxy);
            m_frame.push_back(&state);
        }
        // A hair no view drew this frame lets go of its buffers.
        for (auto it = m_instances.begin(); it != m_instances.end();)
        {
            if (!(*it)->seen)
            {
                release_instance(**it);
                it = m_instances.erase(it);
            }
            else
            {
                ++it;
            }
        }
    }

    std::size_t hair_renderer::drawn() const noexcept
    {
        return m_frame.size();
    }

    std::size_t hair_renderer::opacity_draw_count() const noexcept
    {
        return static_cast<std::size_t>(
            std::count_if(m_view.begin(), m_view.end(), [](const view_draw& draw) { return draw.draws_opacity; }));
    }

    hair_level hair_renderer::level(std::size_t index) const noexcept
    {
        return index < m_frame.size() ? m_frame[index]->level : hair_level::strands;
    }

    void hair_renderer::select_levels(const frame_context& ctx)
    {
        if (ctx.active_camera == nullptr)
        {
            return;
        }
        const lod_view lod =
            make_lod_view(ctx.active_camera, static_cast<float>(ctx.viewport_height), ctx.lod_error_pixels);
        for (instance* state : m_frame)
        {
            const hair_proxy& proxy = *state->proxy;
            const float card_error =
                (proxy.appearance.card_error > 0.0f ? proxy.appearance.card_error : state->card_spacing) *
                frame_scale(proxy.frames.front());
            state->level = state->points[0].valid() ? select_hair_level(state->bounds, card_error, lod, state->level)
                                                    : hair_level::cards;
        }
    }

    void hair_renderer::prepare_shadow(const frame_context& ctx, const directional_shadow_data& shadow)
    {
        m_shadow_draws.clear();
        if (!m_supported || m_frame.empty() || !shadow.active || !shadow.map.valid() || shadow.cascade_count <= 0 ||
            shadow.light_index < 0 || ctx.selected_lights == nullptr ||
            static_cast<std::size_t>(shadow.light_index) >= ctx.selected_lights->directional.size())
        {
            return;
        }
        // The view's levels, as its scene draw picks them after. A reflection probe's capture view draws no hair
        // and casts it at the levels the views before it picked, so the main view's hysteresis starts from its own.
        if (ctx.current_view == nullptr || !ctx.current_view->capture)
        {
            select_levels(ctx);
        }
        auto& device = *m_device;
        if (m_shadow_map != shadow.map || m_shadow_targets.size() < static_cast<std::size_t>(shadow.cascade_count))
        {
            for (gpu::render_target& target : m_shadow_targets)
            {
                destroy_handle(device, target);
            }
            m_shadow_targets.clear();
            m_shadow_map = shadow.map;
            for (int cascade = 0; cascade < shadow.cascade_count; ++cascade)
            {
                gpu::render_target_descriptor target{};
                target.width = m_shadow_resolution;
                target.height = m_shadow_resolution;
                target.with_depth = true;
                target.depth.format = gpu::texture_format::depth32_float;
                target.depth.texture = shadow.map;
                target.depth.layer = static_cast<std::uint32_t>(cascade);
                m_shadow_targets.push_back(device.create_render_target(target));
            }
        }
        const math::vec3 toward = -math::normalize(ctx.selected_lights->directional[shadow.light_index]->direction);

        for (int cascade = 0; cascade < shadow.cascade_count; ++cascade)
        {
            if (!m_shadow_targets[static_cast<std::size_t>(cascade)].valid())
            {
                continue;
            }
            const math::mat4& view_projection = shadow.light_view_projection[static_cast<std::size_t>(cascade)];
            const float pixels_per_unit =
                0.5f * static_cast<float>(m_shadow_resolution) *
                math::length(math::vec3{view_projection.m[0], view_projection.m[4], view_projection.m[8]});
            for (instance* state : m_frame)
            {
                if (!state->proxy->appearance.casts_shadows)
                {
                    continue;
                }
                const hair_level level = state->points[0].valid() ? state->level : hair_level::cards;
                const gpu::bind_group group = data_group(*state, level);
                const std::uint32_t points = state->point_counts[static_cast<std::size_t>(level)];
                if (!group.valid() || points < 2)
                {
                    continue;
                }
                gpu_hair_draw draw{};
                draw.view_projection = view_projection;
                draw.facing = {toward.x, toward.y, toward.z, pixels_per_unit};
                const float scale = frame_scale(state->proxy->frames.front());
                draw.params = {level == hair_level::cards ? scale : scale * state->proxy->appearance.width_scale,
                               level == hair_level::cards ? 1.0f : 0.0f,
                               static_cast<float>(ctx.frame_index % 64),
                               0.0f};
                draw.counts = {static_cast<float>(points), 0.0f, 1.0f, 0.0f};
                draw.cards = {state->card_coverage, 0.0f, 0.0f, 0.0f};
                const gpu::upload_allocation uploaded = gpu::upload(device, &draw, sizeof(draw));
                if (!uploaded.valid())
                {
                    continue;
                }
                m_shadow_draws.push_back(
                    {static_cast<std::uint32_t>(cascade), group, uploaded.dynamic_offset(), (points - 1) * 6});
            }
        }
    }

    void hair_renderer::record_shadow(gpu::command_encoder& encoder)
    {
        for (std::size_t first = 0; first < m_shadow_draws.size();)
        {
            const std::uint32_t cascade = m_shadow_draws[first].cascade;
            std::size_t end = first;
            while (end < m_shadow_draws.size() && m_shadow_draws[end].cascade == cascade)
            {
                ++end;
            }
            gpu::render_pass_descriptor descriptor{};
            descriptor.target = m_shadow_targets[cascade];
            descriptor.use_depth = true;
            descriptor.depth.load = gpu::load_op::load;
            auto pass = encoder.begin_render_pass(descriptor);
            if (pass != nullptr)
            {
                pass->set_pipeline(m_depth_pipeline);
                for (std::size_t i = first; i < end; ++i)
                {
                    pass->set_bind_group(0, m_shadow_draws[i].group, {&m_shadow_draws[i].offset, 1});
                    pass->draw(m_shadow_draws[i].vertices);
                }
                pass->end();
            }
            first = end;
        }
    }

    bool hair_renderer::prepare_view(const frame_context& ctx)
    {
        m_view.clear();
        if (!m_supported || m_frame.empty() || ctx.active_camera == nullptr || ctx.resources == nullptr ||
            (ctx.current_view != nullptr && ctx.current_view->capture))
        {
            return false;
        }
        const scene_view_data* scene_view = ctx.resources->find(frame_resources::scene_view);
        const color_target color = ctx.resources->get(frame_resources::scene_color);
        if (scene_view == nullptr || !color.target.valid())
        {
            return false;
        }
        auto& device = *m_device;
        const camera_proxy& camera = *ctx.active_camera;
        select_levels(ctx);
        const bool orthographic = camera.projection.m[11] == 0.0f;
        const float view_pixels = std::fabs(camera.projection.m[5]) * static_cast<float>(ctx.viewport_height) * 0.5f;

        // The light the opacity map is drawn from: the shadowing directional light, else the first.
        int light_index = -1;
        math::vec3 light_direction{0.0f, 0.0f, -1.0f};
        if (ctx.selected_lights != nullptr && !ctx.selected_lights->directional.empty())
        {
            const int caster = ctx.selected_lights->directional_shadow_caster;
            light_index = caster >= 0 ? caster : 0;
            light_direction = math::normalize(ctx.selected_lights->directional[light_index]->direction);
        }

        for (instance* state : m_frame)
        {
            const hair_proxy& proxy = *state->proxy;
            const float scale = frame_scale(proxy.frames.front());
            view_draw draw;
            draw.state = state;
            draw.group = data_group(*state, state->level);
            const std::uint32_t points = state->point_counts[static_cast<std::size_t>(state->level)];
            if (!draw.group.valid() || points < 2)
            {
                continue;
            }
            draw.vertices = (points - 1) * 6;

            gpu_hair_draw params{};
            const hair_shading_params& shading = proxy.appearance.shading;
            params.color_roughness = {shading.color.x, shading.color.y, shading.color.z, shading.roughness};
            params.shading = {
                shading.cuticle_tilt, shading.multiple_scattering, hair_fibre_opacity, hair_light_falloff};
            params.params = {state->level == hair_level::cards ? scale : scale * proxy.appearance.width_scale,
                             state->level == hair_level::cards ? 1.0f : 0.0f,
                             static_cast<float>(ctx.frame_index % 64),
                             0.0f};
            params.light = {
                -light_direction.x, -light_direction.y, -light_direction.z, static_cast<float>(light_index)};
            params.counts = {static_cast<float>(points), 0.0f, orthographic ? 1.0f : 0.0f, view_pixels};
            params.cards = {state->card_coverage, 0.0f, 0.0f, 0.0f};

            draw.opacity_map =
                light_index >= 0 && state->bounds.min.x <= state->bounds.max.x && make_opacity_map(*state);
            // The map depends on the light and the hair alone: the frame's first view draws it, the rest read it.
            draw.draws_opacity = draw.opacity_map && state->opacity_frame != ctx.frame_index + 1;
            if (draw.draws_opacity)
            {
                state->opacity_frame = ctx.frame_index + 1;
            }
            if (draw.opacity_map)
            {
                float depth_range = 0.0f;
                float pixels_per_unit = 0.0f;
                const math::mat4 opacity =
                    hair_opacity_view_projection(state->bounds, light_direction, depth_range, pixels_per_unit);
                params.opacity_view_projection = opacity;
                params.view_projection = opacity;
                params.facing = {-light_direction.x, -light_direction.y, -light_direction.z, pixels_per_unit};
                params.layers = {
                    hair_opacity_layers[0], hair_opacity_layers[1], hair_opacity_layers[2], hair_opacity_layers[3]};
                params.params.w = depth_range;
                params.counts.y = 1.0f;
                draw.front_offset = gpu::upload(device, &params, sizeof(params)).dynamic_offset();
                draw.opacity_offset = draw.front_offset;
            }
            else if (state->opacity_group.valid() == false && !make_opacity_map(*state))
            {
                // The scene draw binds the opacity map's group even with no light to read it through.
                continue;
            }
            draw.scene_offset = gpu::upload(device, &params, sizeof(params)).dynamic_offset();
            m_view.push_back(draw);
        }
        m_view_target = color.target;
        m_view_frame_group = scene_view->frame_group;
        m_view_frame_offsets = scene_view->frame_offsets;
        return !m_view.empty();
    }

    void hair_renderer::record_view(gpu::command_encoder& encoder)
    {
        if (m_view.empty())
        {
            return;
        }
        for (const view_draw& draw : m_view)
        {
            if (!draw.draws_opacity)
            {
                continue;
            }
            {
                gpu::render_pass_descriptor descriptor{};
                descriptor.target = draw.state->front_target;
                descriptor.use_depth = true;
                descriptor.depth.load = gpu::load_op::clear;
                descriptor.depth.clear_depth = 1.0f;
                auto pass = encoder.begin_render_pass(descriptor);
                if (pass != nullptr)
                {
                    pass->set_pipeline(m_depth_pipeline);
                    pass->set_bind_group(0, draw.group, {&draw.front_offset, 1});
                    pass->draw(draw.vertices);
                    pass->end();
                }
            }
            {
                gpu::render_pass_descriptor descriptor{};
                descriptor.target = draw.state->opacity_target;
                descriptor.use_depth = false;
                descriptor.color[0].load = gpu::load_op::clear;
                descriptor.color[0].clear_color = {0.0f, 0.0f, 0.0f, 0.0f};
                auto pass = encoder.begin_render_pass(descriptor);
                if (pass != nullptr)
                {
                    pass->set_pipeline(m_opacity_pipeline);
                    pass->set_bind_group(0, draw.group, {&draw.opacity_offset, 1});
                    pass->set_bind_group(1, draw.state->front_group);
                    pass->draw(draw.vertices);
                    pass->end();
                }
            }
        }

        gpu::render_pass_descriptor descriptor{};
        descriptor.target = m_view_target;
        descriptor.color[0].load = gpu::load_op::load;
        descriptor.use_depth = true;
        descriptor.depth.load = gpu::load_op::load;
        auto pass = encoder.begin_render_pass(descriptor);
        if (pass == nullptr)
        {
            return;
        }
        pass->set_pipeline(m_scene_depth_pipeline);
        pass->set_bind_group(0, m_view_frame_group, m_view_frame_offsets);
        for (const view_draw& draw : m_view)
        {
            pass->set_bind_group(1, draw.group, {&draw.scene_offset, 1});
            pass->draw(draw.vertices);
        }
        pass->set_pipeline(m_scene_pipeline);
        pass->set_bind_group(0, m_view_frame_group, m_view_frame_offsets);
        for (const view_draw& draw : m_view)
        {
            pass->set_bind_group(1, draw.group, {&draw.scene_offset, 1});
            pass->set_bind_group(2, draw.state->opacity_group);
            pass->draw(draw.vertices);
        }
        pass->end();
    }
} // namespace rendering_engine
