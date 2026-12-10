// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "render"

#include <rendering_engine/lighting/surface_cache.hpp>

#include <algorithm>
#include <bit>
#include <iterator>
#include <unordered_map>

#include <core/log.hpp>
#include <core/math/aabb.hpp>
#include <rendering_engine/gpu/command_encoder.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/shader.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>
#include <rendering_engine/gpu/shader_hot_reload.hpp>
#include <rendering_engine/gpu/texture.hpp>
#include <rendering_engine/materials/material.hpp>
#include <rendering_engine/materials/pipeline_variant.hpp>
#include <rendering_engine/mesh_draws.hpp>
#include <rendering_engine/mesh_proxy.hpp>
#include <rendering_engine/passes/frame_resources.hpp>
#include <rendering_engine/passes/pass.hpp>
#include <rendering_engine/passes/view_globals.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/renderables/draw_data.hpp>
#include <rendering_engine/resources/mesh_asset.hpp>

namespace rendering_engine
{
    namespace
    {
        namespace math = core::math;

        // The smallest tile the atlas hands out, the fewest texels a card has.
        constexpr uint32_t min_tile = 4;

        uint64_t fnv1a(uint64_t hash, const void* data, std::size_t size) noexcept
        {
            const auto* bytes = static_cast<const unsigned char*>(data);
            for (std::size_t i = 0; i < size; ++i)
            {
                hash ^= bytes[i];
                hash *= 1099511628211ull;
            }
            return hash;
        }

        // Whether the cache takes @p proxy: a visible, placed scene mesh,
        // not instanced, skinned or morphed, whose mesh has cards and draws
        // whole (not a streamed hierarchy), with a material that captures.
        bool cached(const mesh_proxy& proxy)
        {
            const mesh_description& source = proxy.source;
            return proxy.visible && !source.overlay && source.placed && !source.instanced && proxy.joints.empty() &&
                   source.mesh != nullptr && source.mesh->surface_cards != nullptr &&
                   !source.mesh->surface_cards->empty() && source.mesh->morph_target_count == 0 &&
                   source.mesh->cluster_pages == nullptr && source.mesh->index_count != 0 && source.mat != nullptr &&
                   source.mat->surface_capture_pipeline().valid();
        }
    } // namespace

    surface_cache::surface_cache(gpu::device& device,
                                 gpu::bind_group_layout frame_layout,
                                 uint32_t resolution,
                                 uint32_t capture_budget,
                                 uint32_t lighting_budget)
        : m_device(&device), m_frame_layout(frame_layout)
    {
        m_resolution = std::bit_floor(std::max(resolution, 256u));
        m_plan.configure(m_resolution, min_tile, capture_budget);
        m_lighting.configure(lighting_budget);

        // The atlas's targets are textures of the cache's own, which the
        // passes that light and read it bind, attached to one target with
        // a depth the target allocates.
        const gpu::attachment_formats formats = surface_capture_attachments();
        gpu::render_target_descriptor target{};
        for (uint32_t i = 0; i < formats.color_count; ++i)
        {
            gpu::texture_descriptor texture{};
            texture.format = formats.color[i];
            texture.width = m_resolution;
            texture.height = m_resolution;
            texture.usage = gpu::texture_usage_sampled | gpu::texture_usage_render_attachment;
            m_textures[i] = device.create_texture(texture);
            device.set_debug_name(m_textures[i], "surface cache atlas");
            gpu::attachment_desc attachment{formats.color[i]};
            attachment.texture = m_textures[i];
            target.color.push_back(attachment);
        }
        target.width = m_resolution;
        target.height = m_resolution;
        target.with_depth = true;
        target.depth.format = formats.depth;
        m_target = device.create_render_target(target);

        m_clear_vertex =
            gpu::create_library_shader_module(device, "passes/surface_cache_clear.hlsl", gpu::shader_stage::vertex);
        m_clear_fragment =
            gpu::create_library_shader_module(device, "passes/surface_cache_clear.hlsl", gpu::shader_stage::fragment);
        gpu::pipeline_descriptor clear{};
        clear.vertex_shader = m_clear_vertex;
        clear.fragment_shader = m_clear_fragment;
        clear.depth.test_enabled = true;
        clear.depth.write_enabled = true;
        clear.depth.compare = gpu::compare_function::always;
        clear.rasterizer.cull = gpu::cull_mode::none;
        clear.attachments = {formats};
        m_clear_pipeline = device.create_pipeline(clear);

        // The radiance atlas, lit a card at a time with the scene's lights
        // through its per-frame group and the cache's own group: the card's
        // block and the capture's three targets.
        gpu::texture_descriptor radiance{};
        radiance.format = gpu::texture_format::rgba16_float;
        radiance.width = m_resolution;
        radiance.height = m_resolution;
        radiance.usage = gpu::texture_usage_sampled | gpu::texture_usage_render_attachment;
        m_radiance = device.create_texture(radiance);
        device.set_debug_name(m_radiance, "surface cache radiance");
        gpu::render_target_descriptor radiance_target{};
        gpu::attachment_desc radiance_attachment{gpu::texture_format::rgba16_float};
        radiance_attachment.texture = m_radiance;
        radiance_target.color.push_back(radiance_attachment);
        radiance_target.width = m_resolution;
        radiance_target.height = m_resolution;
        radiance_target.with_depth = false;
        m_radiance_target = device.create_render_target(radiance_target);

        gpu::bind_group_layout_descriptor card_layout{};
        gpu::bind_group_layout_entry block{0, gpu::binding_kind::uniform_buffer};
        block.stages = gpu::shader_stages_fragment;
        block.has_dynamic_offset = true;
        card_layout.entries.push_back(block);
        for (uint32_t binding = 1; binding <= 3; ++binding)
        {
            gpu::bind_group_layout_entry texture{binding, gpu::binding_kind::texture};
            texture.stages = gpu::shader_stages_fragment;
            card_layout.entries.push_back(texture);
        }
        m_card_layout = device.create_bind_group_layout(card_layout);
        gpu::bind_group_descriptor card_group{};
        card_group.layout = m_card_layout;
        gpu::binding_value block_value{};
        block_value.binding = 0;
        block_value.kind = gpu::binding_kind::uniform_buffer;
        block_value.buffer_value = device.upload_buffer();
        block_value.size = sizeof(gpu_surface_card_light);
        card_group.entries.push_back(block_value);
        for (uint32_t i = 0; i < m_textures.size(); ++i)
        {
            gpu::binding_value texture{};
            texture.binding = i + 1;
            texture.kind = gpu::binding_kind::texture;
            texture.texture_value = m_textures[i];
            card_group.entries.push_back(texture);
        }
        m_card_group = device.create_bind_group(card_group);

        m_lighting_vertex =
            gpu::create_library_shader_module(device, "passes/surface_cache_lighting.hlsl", gpu::shader_stage::vertex);
        m_lighting_fragment = gpu::create_library_shader_module(
            device, "passes/surface_cache_lighting.hlsl", gpu::shader_stage::fragment);
        gpu::pipeline_descriptor lighting{};
        lighting.vertex_shader = m_lighting_vertex;
        lighting.fragment_shader = m_lighting_fragment;
        lighting.depth.test_enabled = false;
        lighting.depth.write_enabled = false;
        lighting.depth.compare = gpu::compare_function::always;
        lighting.rasterizer.cull = gpu::cull_mode::none;
        lighting.attachments = {gpu::attachment_formats::single_color(gpu::texture_format::rgba16_float)};
        lighting.bind_group_layouts = {m_frame_layout, m_card_layout};
        m_lighting_pipeline = device.create_pipeline(lighting);

        m_supported = m_target.valid() && m_clear_pipeline.valid() &&
                      std::all_of(m_textures.begin(), m_textures.end(), [](gpu::texture t) { return t.valid(); }) &&
                      m_radiance.valid() && m_radiance_target.valid() && m_card_group.valid() &&
                      m_lighting_pipeline.valid();
        if (!m_supported)
        {
            LOG_ERR("surface cache: the atlas or its clear pipeline could not be made; no surface is cached");
        }
    }

    surface_cache::~surface_cache()
    {
        for (gpu::pipeline* pipeline : {&m_clear_pipeline, &m_lighting_pipeline})
        {
            if (pipeline->valid())
            {
                m_device->destroy(*pipeline);
            }
        }
        if (m_card_group.valid())
        {
            m_device->destroy(m_card_group);
        }
        for (gpu::buffer* buffer : {&m_instance_buffer, &m_card_buffer})
        {
            if (buffer->valid())
            {
                m_device->destroy(*buffer);
            }
        }
        if (m_card_layout.valid())
        {
            m_device->destroy(m_card_layout);
        }
        if (m_radiance_target.valid())
        {
            m_device->destroy(m_radiance_target);
        }
        if (m_radiance.valid())
        {
            m_device->destroy(m_radiance);
        }
        for (gpu::shader_module* shader :
             {&m_clear_vertex, &m_clear_fragment, &m_lighting_vertex, &m_lighting_fragment})
        {
            if (shader->valid())
            {
                m_device->destroy(*shader);
            }
        }
        if (m_target.valid())
        {
            m_device->destroy(m_target);
        }
        for (gpu::texture& texture : m_textures)
        {
            if (texture.valid())
            {
                m_device->destroy(texture);
            }
        }
    }

    gpu::texture surface_cache::atlas_texture(uint32_t index) const noexcept
    {
        return index < m_textures.size() ? m_textures[index] : gpu::texture{};
    }

    void surface_cache::update_trace_records(std::span<const uint64_t> instance_keys)
    {
        if (!m_supported)
        {
            return;
        }
        m_instance_records.assign(instance_keys.size(), gpu_surface_instance_record{});
        m_card_records.clear();
        for (std::size_t i = 0; i < instance_keys.size(); ++i)
        {
            const auto source = m_trace_sources.find(instance_keys[i]);
            if (source == m_trace_sources.end() || source->second.cards == nullptr)
            {
                continue;
            }
            const std::span<const shadow_atlas_tile> tiles = m_plan.tiles(instance_keys[i]);
            const std::vector<assets::surface_card>& cards = *source->second.cards;
            // The cards are captured in order: the first ones are in the
            // atlas, the rest's tiles hold nothing of theirs yet.
            const std::size_t captured = std::min<std::size_t>(m_plan.captured(instance_keys[i]), cards.size());
            if (tiles.size() != cards.size() || captured == 0)
            {
                continue;
            }
            gpu_surface_instance_record& record = m_instance_records[i];
            record.world_to_object = math::inverse(source->second.world);
            record.first_card = static_cast<uint32_t>(m_card_records.size());
            record.card_count = static_cast<uint32_t>(captured);
            for (std::size_t card = 0; card < captured; ++card)
            {
                gpu_surface_card_record out{};
                out.object_to_card = surface_card_projection(cards[card]);
                out.tile = {static_cast<float>(tiles[card].x),
                            static_cast<float>(tiles[card].y),
                            static_cast<float>(cards[card].width),
                            static_cast<float>(cards[card].height)};
                out.face = cards[card].face;
                m_card_records.push_back(out);
            }
        }

        // Each buffer holds at least one record, so it can be bound.
        const auto write = [this](gpu::buffer& buffer,
                                  std::size_t& capacity,
                                  const void* data,
                                  std::size_t count,
                                  std::size_t stride,
                                  const char* name)
        {
            const std::size_t needed = std::max<std::size_t>(count, 1);
            if (needed > capacity || !buffer.valid())
            {
                if (buffer.valid())
                {
                    m_device->destroy(buffer);
                }
                gpu::buffer_descriptor descriptor{};
                descriptor.size = std::bit_ceil(needed) * stride;
                descriptor.usage = gpu::buffer_usage_storage;
                descriptor.hint = gpu::buffer_usage_hint::dynamic_data;
                buffer = m_device->create_buffer(descriptor);
                capacity = buffer.valid() ? std::bit_ceil(needed) : 0;
                if (buffer.valid())
                {
                    m_device->set_debug_name(buffer, name);
                }
            }
            if (buffer.valid() && count > 0)
            {
                m_device->write_buffer(buffer, data, count * stride);
            }
        };
        write(m_instance_buffer,
              m_instance_capacity,
              m_instance_records.data(),
              m_instance_records.size(),
              sizeof(gpu_surface_instance_record),
              "surface cache instance records");
        write(m_card_buffer,
              m_card_capacity,
              m_card_records.data(),
              m_card_records.size(),
              sizeof(gpu_surface_card_record),
              "surface cache card records");
    }

    void surface_cache::update_trace_records_by_proxy()
    {
        // A key no instance has stands in for the handle indices no cached
        // instance holds.
        constexpr uint64_t no_instance = ~uint64_t{0};
        std::vector<uint64_t> keys;
        for (const auto& [key, source] : m_trace_sources)
        {
            const auto index = static_cast<std::size_t>(key & 0xffffffffu);
            if (index >= keys.size())
            {
                keys.resize(index + 1, no_instance);
            }
            keys[index] = key;
        }
        update_trace_records(keys);
    }

    std::size_t surface_cache::memory_bytes() const noexcept
    {
        // rgba8, three rgba16f (the normal and depth, the emission and the
        // radiance) and a 32-bit depth a texel.
        constexpr std::size_t texel_bytes = 4 + 8 + 8 + 8 + 4;
        return m_supported ? static_cast<std::size_t>(m_resolution) * m_resolution * texel_bytes : 0;
    }

    void surface_cache::update(const render_world& world, const math::vec3& camera)
    {
        m_pending.clear();
        m_pending_lights.clear();
        m_instances.clear();
        m_trace_sources.clear();
        m_captured = 0;
        m_lit = 0;
        if (!m_supported)
        {
            return;
        }

        // Each cached proxy, keyed by its handle and revised by its mesh
        // and material, which are all its captures are made of.
        std::unordered_map<uint64_t, std::size_t> by_key;
        const std::span<const mesh_proxy> proxies = world.meshes();
        for (std::size_t position = 0; position < proxies.size(); ++position)
        {
            const mesh_proxy& proxy = proxies[position];
            if (!cached(proxy))
            {
                continue;
            }
            const mesh_proxy_handle handle = world.mesh_at(position);
            surface_cache_instance instance{};
            instance.key = (static_cast<uint64_t>(handle.generation) << 32u) | handle.index;
            const auto mesh = reinterpret_cast<std::uintptr_t>(proxy.source.mesh.get());
            const auto mat = reinterpret_cast<std::uintptr_t>(proxy.source.mat);
            instance.revision = fnv1a(fnv1a(1469598103934665603ull, &mesh, sizeof(mesh)), &mat, sizeof(mat));
            instance.cards = *proxy.source.mesh->surface_cards;
            const math::vec3 centre = (proxy.world_bounds.min + proxy.world_bounds.max) * 0.5f;
            instance.distance = math::length(centre - camera);
            by_key.emplace(instance.key, position);
            m_trace_sources.emplace(instance.key, trace_source{proxy.world, proxy.source.mesh->surface_cards.get()});
            m_instances.push_back(instance);
        }
        m_plan.update(m_instances);

        // The cards to light: an instance changed when it is new, or its
        // revision or its placement moved since the last frame.
        std::vector<surface_cache_lighting_instance> lighting;
        lighting.reserve(m_instances.size());
        std::unordered_map<uint64_t, last_seen> seen;
        seen.reserve(m_instances.size());
        for (const surface_cache_instance& instance : m_instances)
        {
            const mesh_proxy& proxy = proxies[by_key.at(instance.key)];
            const auto last = m_last_seen.find(instance.key);
            const bool changed =
                last == m_last_seen.end() || last->second.revision != instance.revision ||
                !std::equal(std::begin(proxy.world.m), std::end(proxy.world.m), std::begin(last->second.world.m));
            lighting.push_back({instance.key, m_plan.captured(instance.key), instance.distance, changed});
            seen.emplace(instance.key, last_seen{instance.revision, proxy.world});
        }
        m_last_seen = std::move(seen);
        m_lighting.update(lighting);
        for (const surface_cache_lit_card& lit : m_lighting.lit())
        {
            const mesh_proxy& proxy = proxies[by_key.at(lit.key)];
            const std::span<const shadow_atlas_tile> tiles = m_plan.tiles(lit.key);
            if (lit.card >= tiles.size())
            {
                continue;
            }
            const assets::surface_card& card = (*proxy.source.mesh->surface_cards)[lit.card];
            pending_light pending{};
            pending.block.card_to_object = math::inverse(surface_card_projection(card));
            pending.block.world = proxy.world;
            pending.block.tile = {static_cast<float>(tiles[lit.card].x),
                                  static_cast<float>(tiles[lit.card].y),
                                  static_cast<float>(card.width),
                                  static_cast<float>(card.height)};
            pending.tile = tiles[lit.card];
            pending.width = card.width;
            pending.height = card.height;
            m_pending_lights.push_back(pending);
        }

        for (const surface_cache_capture& capture : m_plan.captures())
        {
            const auto found = by_key.find(capture.key);
            if (found == by_key.end())
            {
                continue;
            }
            const mesh_proxy& proxy = proxies[found->second];
            pending_capture pending{};
            pending.proxy_index = static_cast<uint32_t>(capture.key & 0xffffffffu);
            pending.capture = capture;
            pending.card = (*proxy.source.mesh->surface_cards)[capture.card];
            pending.world = proxy.world;
            pending.mat = proxy.source.mat;
            pending.first_index = proxy.source.mesh->first_index;
            pending.index_count = proxy.source.mesh->index_count;
            m_pending.push_back(pending);
        }
    }

    bool surface_cache::prepare_capture(const frame_context& ctx)
    {
        if (!m_supported || m_pending.empty() || !ctx.primary_view || m_prepared_frame == ctx.frame_index ||
            ctx.resources == nullptr)
        {
            return false;
        }
        const scene_view_data* scene = ctx.resources->find(frame_resources::scene_view);
        if (scene == nullptr || !scene->frame_group.valid())
        {
            return false;
        }

        // The draw of each pending capture's proxy, by its handle index.
        std::unordered_map<uint32_t, const mesh_draw*> draws;
        for (const mesh_draw& draw : ctx.scene_draws)
        {
            if (draw.drawable)
            {
                draws.emplace(draw.proxy_index, &draw);
            }
        }

        m_prepared.clear();
        m_items.clear();
        for (std::size_t i = 0; i < m_pending.size(); ++i)
        {
            const pending_capture& pending = m_pending[i];
            const auto found = draws.find(pending.proxy_index);
            if (found == draws.end() || found->second->item.mat != pending.mat)
            {
                continue;
            }
            const gpu::pipeline pipeline = pending.mat->surface_capture_pipeline();
            if (!pipeline.valid())
            {
                continue;
            }

            // The capture's view: world space into the mesh's object space,
            // then the card's projection.
            view_globals block{};
            block.view = math::inverse(pending.world);
            block.projection = surface_card_projection(pending.card);
            block.view_projection = block.projection * block.view;
            block.inverse_view = pending.world;
            block.inverse_projection = math::inverse(block.projection);
            block.inverse_view_projection = math::inverse(block.view_projection);
            block.prev_view_projection = block.view_projection;
            block.camera_position = math::vec4{pending.world.m[12], pending.world.m[13], pending.world.m[14], 1.0f};
            const auto width = static_cast<float>(pending.card.width);
            const auto height = static_cast<float>(pending.card.height);
            block.viewport = math::vec4{width, height, 1.0f / width, 1.0f / height};
            const gpu::upload_allocation uploaded = gpu::upload(*m_device, &block, sizeof(block));
            if (!uploaded.valid())
            {
                break;
            }

            prepared_capture prepared{};
            prepared.pending = i;
            prepared.offsets = {uploaded.dynamic_offset(), scene->frame_offsets[1], scene->frame_offsets[2]};
            prepared.pipeline = pipeline;
            m_prepared.push_back(prepared);
            m_items.push_back(found->second->item);
        }
        m_frame_group = scene->frame_group;
        m_prepared_frame = ctx.frame_index;
        return !m_prepared.empty();
    }

    void surface_cache::record_capture(gpu::command_encoder& encoder)
    {
        gpu::render_pass_descriptor descriptor{};
        descriptor.target = m_target;
        // The atlas is cleared whole the first time it is drawn into; after
        // that each tile is cleared on its own before its card.
        const gpu::load_op load = m_cleared ? gpu::load_op::load : gpu::load_op::clear;
        for (uint32_t i = 0; i < surface_capture_attachments().color_count; ++i)
        {
            descriptor.color[i].load = load;
            descriptor.color[i].clear_color = {0.0f, 0.0f, 0.0f, i == 1 ? 1.0f : 0.0f};
        }
        descriptor.depth.load = load;
        descriptor.use_depth = true;
        auto pass = encoder.begin_render_pass(descriptor);
        m_cleared = true;

        gpu::bind_group bound_draw_group{};
        m_captured = 0;
        for (std::size_t i = 0; i < m_prepared.size(); ++i)
        {
            const prepared_capture& prepared = m_prepared[i];
            const pending_capture& pending = m_pending[prepared.pending];
            const draw_item& item = m_items[i];
            const shadow_atlas_tile& tile = pending.capture.tile;
            const auto x = static_cast<int>(tile.x);
            const auto y = static_cast<int>(tile.y);
            const auto width = static_cast<int>(pending.card.width);
            const auto height = static_cast<int>(pending.card.height);
            pass->set_viewport(x, y, width, height);
            pass->set_scissor(x, y, width, height);

            pass->set_pipeline(m_clear_pipeline);
            pass->draw(3, 1, 0);

            pass->set_pipeline(prepared.pipeline);
            pass->set_bind_group(0, m_frame_group, prepared.offsets);
            item.mat->bind_groups(*pass);
            bound_draw_group = {};
            bind_per_draw(*pass, item, item.mat->per_draw_slot(), bound_draw_group);
            pass->set_vertex_buffer(0, item.vertex_buffer, 0, item.vertex_stride);
            pass->set_index_buffer(item.index_buffer, item.index_format);
            pass->draw_indexed(pending.index_count, 1, pending.first_index, item.vertex_offset);
            ++m_captured;
        }
        pass->end();
    }

    bool surface_cache::prepare_lighting(const frame_context& ctx)
    {
        if (!m_supported || m_pending_lights.empty() || !ctx.primary_view || m_lit_frame == ctx.frame_index ||
            ctx.resources == nullptr)
        {
            return false;
        }
        const scene_view_data* scene = ctx.resources->find(frame_resources::scene_view);
        if (scene == nullptr || !scene->frame_group.valid())
        {
            return false;
        }
        m_light_offsets.clear();
        for (const pending_light& pending : m_pending_lights)
        {
            const gpu::upload_allocation uploaded = gpu::upload(*m_device, &pending.block, sizeof(pending.block));
            if (!uploaded.valid())
            {
                break;
            }
            m_light_offsets.push_back(uploaded.dynamic_offset());
        }
        m_frame_group = scene->frame_group;
        m_scene_offsets = scene->frame_offsets;
        m_lit_frame = ctx.frame_index;
        return !m_light_offsets.empty();
    }

    void surface_cache::record_lighting(gpu::command_encoder& encoder)
    {
        gpu::render_pass_descriptor descriptor{};
        descriptor.target = m_radiance_target;
        // Cleared whole the first time, each card's tile drawn over after.
        descriptor.color[0].load = m_radiance_cleared ? gpu::load_op::load : gpu::load_op::clear;
        descriptor.color[0].clear_color = {0.0f, 0.0f, 0.0f, 0.0f};
        descriptor.use_depth = false;
        auto pass = encoder.begin_render_pass(descriptor);
        m_radiance_cleared = true;
        pass->set_pipeline(m_lighting_pipeline);
        pass->set_bind_group(0, m_frame_group, m_scene_offsets);
        for (std::size_t i = 0; i < m_light_offsets.size(); ++i)
        {
            const pending_light& pending = m_pending_lights[i];
            const auto x = static_cast<int>(pending.tile.x);
            const auto y = static_cast<int>(pending.tile.y);
            const auto width = static_cast<int>(pending.width);
            const auto height = static_cast<int>(pending.height);
            pass->set_viewport(x, y, width, height);
            pass->set_scissor(x, y, width, height);
            pass->set_bind_group(1, m_card_group, {&m_light_offsets[i], 1});
            pass->draw(3, 1, 0);
        }
        pass->end();
        m_lit = static_cast<uint32_t>(m_light_offsets.size());
    }
} // namespace rendering_engine
