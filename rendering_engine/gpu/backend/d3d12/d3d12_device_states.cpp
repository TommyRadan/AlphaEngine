// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file d3d12_device_states.cpp
 * @brief @c d3d12_device's resource states: the tracker keys of its
 *        textures, buffers and swapchain buffers, the resource barriers its
 *        transitions become, and the moves around a render pass.
 *
 * A transition between two different states is a transition barrier of
 * the subresources it covers (every plane of a depth-stencil format); a
 * write that follows a write in the same unordered-access state is a UAV
 * barrier, and any other repeated state needs none, since Direct3D 12
 * orders render-target and depth writes itself. The state before a
 * texture's first write is the state it was created in, its resting
 * state, so the tracker never reports an undefined layout to translate.
 */

#define LOG_CATEGORY "gpu"

#include <rendering_engine/gpu/backend/d3d12/d3d12_device.hpp>

#include <vector>

#include <rendering_engine/gpu/backend/d3d12/d3d12_translate.hpp>

namespace rendering_engine::gpu::backend::d3d12
{
    namespace
    {
        // A handle id carries its generation in the upper 32 bits and
        // never reaches these tags, which name what has no handle.
        constexpr uint64_t key_tag_mask = 0xFFFF000000000000ull;
        constexpr uint64_t swapchain_buffer_tag = 0xFFFF000000000000ull;
        constexpr uint64_t swapchain_depth_tag = 0xFFFE000000000000ull;

        bool discards(load_op op) noexcept
        {
            return op != load_op::load;
        }

        D3D12_RESOURCE_BARRIER transition_barrier(ID3D12Resource* resource,
                                                  UINT subresource,
                                                  D3D12_RESOURCE_STATES before,
                                                  D3D12_RESOURCE_STATES after)
        {
            D3D12_RESOURCE_BARRIER barrier{};
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barrier.Transition.pResource = resource;
            barrier.Transition.Subresource = subresource;
            barrier.Transition.StateBefore = before;
            barrier.Transition.StateAfter = after;
            return barrier;
        }

        D3D12_RESOURCE_BARRIER uav_barrier(ID3D12Resource* resource)
        {
            D3D12_RESOURCE_BARRIER barrier{};
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
            barrier.UAV.pResource = resource;
            return barrier;
        }
    } // namespace

    uint64_t d3d12_device::swapchain_buffer_key(uint32_t index) noexcept
    {
        return swapchain_buffer_tag | index;
    }

    uint64_t d3d12_device::swapchain_depth_key() noexcept
    {
        return swapchain_depth_tag;
    }

    void d3d12_device::record_transitions(ID3D12GraphicsCommandList* list, resource_state_tracker& states)
    {
        const std::vector<transition_batch> batches = states.take();
        if (batches.empty() || list == nullptr)
        {
            return;
        }
        std::vector<D3D12_RESOURCE_BARRIER> barriers;
        for (const transition_batch& batch : batches)
        {
            barriers.clear();
            for (const texture_transition& transition : batch.textures)
            {
                ID3D12Resource* resource = nullptr;
                uint32_t mips = 1;
                uint32_t layers = 1;
                uint32_t planes = 1;
                const uint64_t tag = transition.key & key_tag_mask;
                if (tag == swapchain_buffer_tag)
                {
                    resource = m_swapchain.buffer(static_cast<uint32_t>(transition.key & ~key_tag_mask));
                }
                else if (tag == swapchain_depth_tag)
                {
                    resource = m_swapchain.depth_buffer();
                }
                else if (const d3d12_texture* tex = m_textures.lookup(transition.key))
                {
                    resource = tex->resource;
                    mips = tex->mip_levels;
                    layers = tex->array_layers;
                    planes = tex->planes;
                }
                if (resource == nullptr)
                {
                    continue;
                }
                const D3D12_RESOURCE_STATES before = d3d12_state(transition.before);
                const D3D12_RESOURCE_STATES after = d3d12_state(transition.after);
                if (before == after)
                {
                    if (transition.after == resource_state::storage)
                    {
                        barriers.push_back(uav_barrier(resource));
                    }
                    continue;
                }
                const uint32_t mip_count = transition.range.mip_count == subresource_range::remaining
                                               ? mips - transition.range.base_mip
                                               : transition.range.mip_count;
                const uint32_t layer_count = transition.range.layer_count == subresource_range::remaining
                                                 ? layers - transition.range.base_layer
                                                 : transition.range.layer_count;
                if (transition.range.base_mip == 0 && transition.range.base_layer == 0 && mip_count == mips &&
                    layer_count == layers)
                {
                    barriers.push_back(
                        transition_barrier(resource, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, before, after));
                    continue;
                }
                for (uint32_t plane = 0; plane < planes; ++plane)
                {
                    for (uint32_t layer = transition.range.base_layer;
                         layer < transition.range.base_layer + layer_count;
                         ++layer)
                    {
                        for (uint32_t mip = transition.range.base_mip; mip < transition.range.base_mip + mip_count;
                             ++mip)
                        {
                            const UINT subresource = mip + layer * mips + plane * mips * layers;
                            barriers.push_back(transition_barrier(resource, subresource, before, after));
                        }
                    }
                }
            }
            for (const buffer_transition& transition : batch.buffers)
            {
                const d3d12_buffer* buf = m_buffers.lookup(transition.key);
                if (buf == nullptr || buf->resource == nullptr)
                {
                    continue;
                }
                const D3D12_RESOURCE_STATES before = d3d12_state(transition.before);
                const D3D12_RESOURCE_STATES after = d3d12_state(transition.after);
                if (before == after)
                {
                    if (transition.after == resource_state::storage)
                    {
                        barriers.push_back(uav_barrier(buf->resource));
                    }
                    continue;
                }
                barriers.push_back(
                    transition_barrier(buf->resource, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, before, after));
            }
            if (!barriers.empty())
            {
                list->ResourceBarrier(static_cast<UINT>(barriers.size()), barriers.data());
            }
        }
    }

    void d3d12_device::transition_render_pass_attachments(ID3D12GraphicsCommandList* list,
                                                          resource_state_tracker& states,
                                                          const d3d12_render_target& target,
                                                          const render_pass_descriptor& descriptor,
                                                          bool use_depth,
                                                          bool use_shading_rate_image)
    {
        // Whatever an earlier pass or dispatch of this list left out of rest
        // goes back now, in the barrier that opens this pass's attachments.
        states.rest_all();
        if (target.is_swapchain)
        {
            const uint32_t index = m_swapchain.current_index();
            states.use_texture(swapchain_buffer_key(index),
                               texture_track_desc{1, 1, resource_state::present, resource_state::present},
                               {},
                               resource_state::render_target,
                               discards(descriptor.color[0].load));
            if (use_depth)
            {
                states.use_texture(swapchain_depth_key(),
                                   texture_track_desc{1, 1, resource_state::depth_write, resource_state::depth_write},
                                   {},
                                   resource_state::depth_write,
                                   discards(descriptor.depth.load));
            }
        }
        else
        {
            for (size_t i = 0; i < target.color.size() && i < max_color_attachments; ++i)
            {
                const d3d12_attachment& attachment = target.color[i];
                if (const d3d12_texture* tex = m_textures.lookup(attachment.tex.id))
                {
                    states.use_texture(attachment.tex.id,
                                       tex->track_desc(),
                                       single_subresource(attachment.mip_level, attachment.layer),
                                       resource_state::render_target,
                                       discards(descriptor.color[i].load));
                }
            }
            if (use_depth)
            {
                if (const d3d12_texture* tex = m_textures.lookup(target.depth.tex.id))
                {
                    states.use_texture(target.depth.tex.id,
                                       tex->track_desc(),
                                       single_subresource(target.depth.mip_level, target.depth.layer),
                                       resource_state::depth_write,
                                       discards(descriptor.depth.load));
                }
            }
        }
        if (use_shading_rate_image)
        {
            if (const d3d12_texture* tex = m_textures.lookup(descriptor.shading_rate_image.id))
            {
                states.use_texture(descriptor.shading_rate_image.id,
                                   tex->track_desc(),
                                   single_subresource(0, 0),
                                   resource_state::shading_rate);
            }
        }
        record_transitions(list, states);
    }

    void d3d12_device::use_compute_bindings(resource_state_tracker& states,
                                            const d3d12_pipeline& pipeline,
                                            bind_group group,
                                            uint32_t group_index)
    {
        const d3d12_bind_group* bg = m_bind_groups.lookup(group.id);
        if (bg == nullptr || group_index >= max_bind_groups)
        {
            return;
        }
        for (const binding_value& entry : bg->entries)
        {
            switch (entry.kind)
            {
            case binding_kind::storage_texture:
                if (const d3d12_texture* tex = m_textures.lookup(entry.texture_value.id))
                {
                    // The view names one level, every layer.
                    states.use_texture(entry.texture_value.id,
                                       tex->track_desc(),
                                       subresource_range{entry.storage_level, 1, 0, subresource_range::remaining},
                                       resource_state::storage);
                }
                break;
            case binding_kind::texture:
                if (const d3d12_texture* tex = m_textures.lookup(entry.texture_value.id))
                {
                    states.use_texture(entry.texture_value.id, tex->track_desc(), {}, resource_state::shader_read);
                }
                break;
            case binding_kind::storage_buffer:
                if (m_buffers.lookup(entry.buffer_value.id) != nullptr)
                {
                    const auto& written = pipeline.buffer_written[group_index];
                    const auto found = written.find(entry.binding);
                    const bool writes = found != written.end() && found->second;
                    states.use_buffer(entry.buffer_value.id,
                                      buffer_read_states,
                                      buffer_read_states,
                                      writes ? resource_state::storage : resource_state::shader_read);
                }
                break;
            case binding_kind::uniform_buffer:
                if (m_buffers.lookup(entry.buffer_value.id) != nullptr)
                {
                    states.use_buffer(
                        entry.buffer_value.id, buffer_read_states, buffer_read_states, resource_state::uniform_buffer);
                }
                break;
            case binding_kind::sampler:
            case binding_kind::acceleration_structure:
                break;
            }
        }
    }
} // namespace rendering_engine::gpu::backend::d3d12
