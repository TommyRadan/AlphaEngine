// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "render"

#include <rendering_engine/lighting/surface_cache.hpp>

#include <algorithm>
#include <bit>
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

    surface_cache::surface_cache(gpu::device& device, uint32_t resolution, uint32_t capture_budget) : m_device(&device)
    {
        m_resolution = std::bit_floor(std::max(resolution, 256u));
        m_plan.configure(m_resolution, min_tile, capture_budget);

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

        m_supported = m_target.valid() && m_clear_pipeline.valid() &&
                      std::all_of(m_textures.begin(), m_textures.end(), [](gpu::texture t) { return t.valid(); });
        if (!m_supported)
        {
            LOG_ERR("surface cache: the atlas or its clear pipeline could not be made; no surface is cached");
        }
    }

    surface_cache::~surface_cache()
    {
        if (m_clear_pipeline.valid())
        {
            m_device->destroy(m_clear_pipeline);
        }
        for (gpu::shader_module* shader : {&m_clear_vertex, &m_clear_fragment})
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

    std::size_t surface_cache::memory_bytes() const noexcept
    {
        // rgba8, two rgba16f and a 32-bit depth a texel.
        constexpr std::size_t texel_bytes = 4 + 8 + 8 + 4;
        return m_supported ? static_cast<std::size_t>(m_resolution) * m_resolution * texel_bytes : 0;
    }

    void surface_cache::update(const render_world& world, const math::vec3& camera)
    {
        m_pending.clear();
        m_instances.clear();
        m_captured = 0;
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
            m_instances.push_back(instance);
        }
        m_plan.update(m_instances);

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
} // namespace rendering_engine
