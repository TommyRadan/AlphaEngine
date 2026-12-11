// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "gpu"

#include <rendering_engine/gpu/backend/d3d12/d3d12_command_encoder.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <utility>

#include <core/log.hpp>
#include <rendering_engine/gpu/backend/d3d12/d3d12_copy_footprint.hpp>
#include <rendering_engine/gpu/backend/d3d12/d3d12_device.hpp>
#include <rendering_engine/gpu/backend/d3d12/d3d12_mesh_dispatch.hpp>
#include <rendering_engine/gpu/backend/d3d12/d3d12_translate.hpp>
#include <rendering_engine/gpu/shading_rate.hpp>

namespace rendering_engine::gpu::backend::d3d12
{
    static_assert(footprint_pitch_alignment == D3D12_TEXTURE_DATA_PITCH_ALIGNMENT);
    static_assert(footprint_placement_alignment == D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT);

    namespace
    {
        // Binds what @p bindings hold for @p group through @p root, the
        // way @p graphics names it (graphics or compute root parameters).
        void bind_group_parameters(d3d12_device& device,
                                   ID3D12GraphicsCommandList* list,
                                   const d3d12_pipeline& pipeline,
                                   const d3d12_root_bindings::group_binding& binding,
                                   uint32_t group,
                                   bool graphics)
        {
            d3d12_bind_group* bg = device.lookup_bind_group(binding.group);
            if (bg == nullptr || pipeline.root == nullptr || group >= max_bind_groups)
            {
                return;
            }
            const d3d12_group_parameters& parameters = pipeline.root->groups[group];
            const d3d12_descriptor_range table = device.prepare_bind_group(*bg);
            if (parameters.table >= 0 && table.valid())
            {
                const D3D12_GPU_DESCRIPTOR_HANDLE handle = device.view_heap().gpu(table.index);
                if (graphics)
                {
                    list->SetGraphicsRootDescriptorTable(static_cast<UINT>(parameters.table), handle);
                }
                else
                {
                    list->SetComputeRootDescriptorTable(static_cast<UINT>(parameters.table), handle);
                }
            }
            if (parameters.sampler_table >= 0 && bg->sampler_table.valid())
            {
                const D3D12_GPU_DESCRIPTOR_HANDLE handle = device.sampler_heap().gpu(bg->sampler_table.index);
                if (graphics)
                {
                    list->SetGraphicsRootDescriptorTable(static_cast<UINT>(parameters.sampler_table), handle);
                }
                else
                {
                    list->SetComputeRootDescriptorTable(static_cast<UINT>(parameters.sampler_table), handle);
                }
            }
            for (size_t i = 0; i < parameters.root_cbvs.size(); ++i)
            {
                const D3D12_GPU_VIRTUAL_ADDRESS base =
                    device.bind_group_buffer_address(*bg, parameters.root_cbv_bindings[i]);
                const uint32_t offset = i < binding.offset_count ? binding.offsets[i] : 0u;
                if (base == 0)
                {
                    continue;
                }
                if (graphics)
                {
                    list->SetGraphicsRootConstantBufferView(static_cast<UINT>(parameters.root_cbvs[i]), base + offset);
                }
                else
                {
                    list->SetComputeRootConstantBufferView(static_cast<UINT>(parameters.root_cbvs[i]), base + offset);
                }
            }
            for (const d3d12_group_parameters::root_buffer& root : parameters.root_buffers)
            {
                const D3D12_GPU_VIRTUAL_ADDRESS address = device.bind_group_storage_address(*bg, root.binding);
                if (address == 0)
                {
                    continue;
                }
                const auto index = static_cast<UINT>(root.parameter);
                if (graphics)
                {
                    root.uav ? list->SetGraphicsRootUnorderedAccessView(index, address)
                             : list->SetGraphicsRootShaderResourceView(index, address);
                }
                else
                {
                    root.uav ? list->SetComputeRootUnorderedAccessView(index, address)
                             : list->SetComputeRootShaderResourceView(index, address);
                }
            }
        }

        bool store_group(d3d12_root_bindings& bindings,
                         uint32_t group,
                         bind_group handle,
                         std::span<const uint32_t> offsets,
                         const char* who)
        {
            if (group >= max_bind_groups)
            {
                LOG_ERR("%s: set_bind_group at %u, past the last group", who, group);
                return false;
            }
            if (offsets.size() > bindings.groups[group].offsets.size())
            {
                LOG_ERR("%s: %zu dynamic offsets are more than a group takes", who, offsets.size());
                return false;
            }
            d3d12_root_bindings::group_binding& binding = bindings.groups[group];
            binding.group = handle;
            binding.offset_count = static_cast<uint32_t>(offsets.size());
            std::copy(offsets.begin(), offsets.end(), binding.offsets.begin());
            return true;
        }

        // Discards every plane of the subresource @p mip / @p layer of @p tex,
        // indexed as the state tracker indexes it. A render target or depth
        // buffer placed in memory its heap did not zero must be cleared,
        // copied to or discarded before its first draw, so a pass that does
        // not care what an attachment held opens it with a discard.
        void discard_attachment(ID3D12GraphicsCommandList* list, const d3d12_texture& tex, uint32_t mip, uint32_t layer)
        {
            if (tex.resource == nullptr)
            {
                return;
            }
            for (uint32_t plane = 0; plane < tex.planes; ++plane)
            {
                D3D12_DISCARD_REGION region{};
                region.FirstSubresource = mip + layer * tex.mip_levels + plane * tex.mip_levels * tex.array_layers;
                region.NumSubresources = 1;
                list->DiscardResource(tex.resource, &region);
            }
        }
    } // namespace

    // -- Command encoder ----------------------------------------------------

    d3d12_command_encoder::d3d12_command_encoder(d3d12_device& device) : m_device{device} {}

    d3d12_command_encoder::~d3d12_command_encoder()
    {
        // Submitted or dropped: either way it draws no more.
        if (m_wrote_swapchain)
        {
            m_device.note_swapchain_encoder(-1);
        }
        // Dropped without a submit: the lists go back unexecuted.
        for (ID3D12GraphicsCommandList* ended : m_ended)
        {
            m_device.frame().discard(ended);
        }
        m_ended.clear();
        if (m_list != nullptr)
        {
            m_device.frame().discard(m_list);
            m_list = nullptr;
        }
    }

    ID3D12GraphicsCommandList* d3d12_command_encoder::list()
    {
        if (m_list == nullptr && !m_device.device_removed())
        {
            m_list = m_device.frame().open_list();
            if (m_list != nullptr)
            {
                m_device.bind_descriptor_heaps(m_list);
            }
        }
        return m_list;
    }

    ID3D12GraphicsCommandList* d3d12_command_encoder::splice(ID3D12GraphicsCommandList* inserted)
    {
        if (m_list == nullptr || inserted == nullptr)
        {
            return m_list;
        }
        m_ended.push_back(m_list);
        m_ended.push_back(inserted);
        m_list = nullptr;
        return list();
    }

    std::vector<ID3D12GraphicsCommandList*> d3d12_command_encoder::finish()
    {
        if (m_list != nullptr)
        {
            for (; m_debug_depth > 0; --m_debug_depth)
            {
                m_list->EndEvent();
            }
            m_states.release_holds();
            m_states.rest_all();
            m_device.record_transitions(m_list, m_states);
        }
        std::vector<ID3D12GraphicsCommandList*> out = std::move(m_ended);
        m_ended.clear();
        if (m_list != nullptr)
        {
            out.push_back(m_list);
        }
        m_list = nullptr;
        return out;
    }

    std::unique_ptr<render_pass_encoder>
    d3d12_command_encoder::begin_render_pass(const render_pass_descriptor& descriptor)
    {
        const d3d12_render_target* target = m_device.lookup_render_target(descriptor.target);
        if (target == nullptr)
        {
            LOG_ERR("d3d12: begin_render_pass on an unknown render target");
            return std::make_unique<d3d12_render_pass_encoder>(
                m_device, nullptr, nullptr, d3d12_pass_targets{}, attachment_formats{}, 0, 0, false);
        }
        const bool use_depth = descriptor.use_depth && target->has_depth;
        const attachment_formats formats = m_device.formats_of(*target, use_depth);
        if (target->is_swapchain && m_device.swapchain().suspended())
        {
            return std::make_unique<d3d12_render_pass_encoder>(m_device,
                                                               nullptr,
                                                               nullptr,
                                                               d3d12_pass_targets{},
                                                               formats,
                                                               target->width,
                                                               target->height,
                                                               descriptor.parallel);
        }
        ID3D12GraphicsCommandList* cmd = list();
        if (cmd == nullptr)
        {
            return std::make_unique<d3d12_render_pass_encoder>(m_device,
                                                               nullptr,
                                                               nullptr,
                                                               d3d12_pass_targets{},
                                                               formats,
                                                               target->width,
                                                               target->height,
                                                               descriptor.parallel);
        }
        // The shading rate image, where the device reads one (tier 2) and it
        // covers the target in the device's tiles (gpu/shading_rate.hpp).
        d3d12_pass_targets targets{};
        if (descriptor.shading_rate_image.valid() && m_device.features().shading_rate_image)
        {
            const uint32_t tile = m_device.features().shading_rate_tile_size;
            const d3d12_texture* rate = m_device.lookup_texture(descriptor.shading_rate_image);
            if (rate == nullptr || rate->resource == nullptr || rate->format != texture_format::r8_uint ||
                rate->width < shading_rate_image_extent(target->width, tile) ||
                rate->height < shading_rate_image_extent(target->height, tile))
            {
                LOG_ERR("d3d12: the shading rate image is not an r8_uint texture that covers the target in %ux%u "
                        "tiles; the pass shades at full rate",
                        tile,
                        tile);
            }
            else
            {
                targets.shading_rate_image = rate->resource;
            }
        }
        m_device.transition_render_pass_attachments(
            cmd, m_states, *target, descriptor, use_depth, targets.shading_rate_image != nullptr);

        std::array<D3D12_CPU_DESCRIPTOR_HANDLE, max_color_attachments>& rtvs = targets.rtvs;
        uint32_t& rtv_count = targets.rtv_count;
        D3D12_CPU_DESCRIPTOR_HANDLE& dsv = targets.dsv;
        uint32_t width = target->width;
        uint32_t height = target->height;
        if (target->is_swapchain)
        {
            d3d12_swapchain& swapchain = m_device.swapchain();
            rtvs[0] = swapchain.current_rtv();
            rtv_count = 1;
            dsv = swapchain.dsv();
            width = swapchain.width();
            height = swapchain.height();
            if (!m_wrote_swapchain)
            {
                m_device.note_swapchain_encoder(1);
            }
            m_wrote_swapchain = true;
        }
        else
        {
            for (const d3d12_attachment& attachment : target->color)
            {
                d3d12_texture* tex = m_device.lookup_texture(attachment.tex);
                if (tex == nullptr || rtv_count >= max_color_attachments)
                {
                    continue;
                }
                rtvs[rtv_count++] = m_device.attachment_view(*tex, attachment.mip_level, attachment.layer);
            }
            if (use_depth)
            {
                if (d3d12_texture* tex = m_device.lookup_texture(target->depth.tex))
                {
                    dsv = m_device.attachment_view(*tex, target->depth.mip_level, target->depth.layer);
                }
            }
        }
        for (uint32_t i = 0; i < rtv_count; ++i)
        {
            if (descriptor.color[i].load == load_op::clear)
            {
                cmd->ClearRenderTargetView(rtvs[i], descriptor.color[i].clear_color.data(), 0, nullptr);
            }
        }
        if (use_depth && dsv.ptr != 0 && descriptor.depth.load == load_op::clear)
        {
            D3D12_CLEAR_FLAGS flags = D3D12_CLEAR_FLAG_DEPTH;
            if (!target->is_swapchain)
            {
                if (const d3d12_texture* tex = m_device.lookup_texture(target->depth.tex);
                    tex != nullptr && tex->planes > 1)
                {
                    flags |= D3D12_CLEAR_FLAG_STENCIL;
                }
            }
            cmd->ClearDepthStencilView(dsv,
                                       flags,
                                       descriptor.depth.clear_depth,
                                       static_cast<UINT8>(descriptor.depth.clear_stencil),
                                       0,
                                       nullptr);
        }
        // The swapchain's buffers are DXGI's and its depth buffer a committed
        // resource of a zeroed heap, which need no discard.
        if (!target->is_swapchain)
        {
            for (size_t i = 0; i < target->color.size() && i < max_color_attachments; ++i)
            {
                const d3d12_attachment& attachment = target->color[i];
                if (descriptor.color[i].load != load_op::dont_care)
                {
                    continue;
                }
                if (const d3d12_texture* tex = m_device.lookup_texture(attachment.tex))
                {
                    discard_attachment(cmd, *tex, attachment.mip_level, attachment.layer);
                }
            }
            if (use_depth && descriptor.depth.load == load_op::dont_care)
            {
                if (const d3d12_texture* tex = m_device.lookup_texture(target->depth.tex))
                {
                    discard_attachment(cmd, *tex, target->depth.mip_level, target->depth.layer);
                }
            }
        }
        auto pass = std::make_unique<d3d12_render_pass_encoder>(
            m_device, this, cmd, targets, formats, width, height, descriptor.parallel);
        pass->bind_targets();
        return pass;
    }

    std::unique_ptr<compute_pass_encoder> d3d12_command_encoder::begin_compute_pass()
    {
        return std::make_unique<d3d12_compute_pass_encoder>(*this);
    }

    void d3d12_command_encoder::copy_buffer_to_buffer(
        buffer src, size_t src_offset, buffer dst, size_t dst_offset, size_t size)
    {
        d3d12_buffer* from = m_device.lookup_buffer(src);
        d3d12_buffer* to = m_device.lookup_buffer(dst);
        ID3D12GraphicsCommandList* cmd = list();
        if (from == nullptr || to == nullptr || cmd == nullptr || size == 0)
        {
            return;
        }
        m_states.rest_all();
        m_states.use_buffer(src.id, buffer_read_states, buffer_read_states, resource_state::copy_src);
        m_states.use_buffer(dst.id, buffer_read_states, buffer_read_states, resource_state::copy_dst);
        m_device.record_transitions(cmd, m_states);
        const uint32_t slot = m_device.frame_slot();
        cmd->CopyBufferRegion(to->resource,
                              to->region_offset(slot) + dst_offset,
                              from->resource,
                              from->region_offset(slot) + src_offset,
                              size);
    }

    void d3d12_command_encoder::clear_buffer(buffer buffer_handle, size_t offset, size_t size, uint32_t value)
    {
        d3d12_buffer* buf = m_device.lookup_buffer(buffer_handle);
        ID3D12GraphicsCommandList* cmd = list();
        if (buf == nullptr || cmd == nullptr || size == 0)
        {
            return;
        }
        // A fill without a shader view: copy a run of the value from
        // staging memory.
        if (!m_device.fill_buffer(cmd, m_states, buffer_handle.id, *buf, offset, size, value))
        {
            LOG_ERR("d3d12: clear_buffer of %zu bytes not recorded", size);
        }
    }

    void d3d12_command_encoder::build_bottom_level(acceleration_structure target,
                                                   acceleration_structure_build_mode mode)
    {
        if (ID3D12GraphicsCommandList* cmd = list())
        {
            m_device.record_bottom_level_build(cmd, m_states, target, mode);
        }
    }

    void d3d12_command_encoder::build_top_level(acceleration_structure target,
                                                std::span<const acceleration_structure_instance> instances,
                                                acceleration_structure_build_mode mode)
    {
        if (ID3D12GraphicsCommandList* cmd = list())
        {
            m_device.record_top_level_build(cmd, target, instances, mode);
        }
    }

    void d3d12_command_encoder::compact_acceleration_structure(acceleration_structure target,
                                                               acceleration_structure source)
    {
        if (ID3D12GraphicsCommandList* cmd = list())
        {
            m_device.record_acceleration_structure_compaction(cmd, target, source);
        }
    }

    void d3d12_command_encoder::enter_states(std::span<const texture_state_use> uses)
    {
        // The holds of the previous call have served their purpose if no
        // barrier took them since: those textures may rest again.
        m_states.release_holds();
        if (list() == nullptr)
        {
            return;
        }
        for (const texture_state_use& use : uses)
        {
            const d3d12_texture* tex = m_device.lookup_texture(use.tex);
            if (tex == nullptr)
            {
                continue;
            }
            const texture_track_desc desc = tex->track_desc();
            if (m_states.use_texture(use.tex.id, desc, {}, use.state))
            {
                m_states.hold_texture(use.tex.id, desc, {});
            }
        }
    }

    void d3d12_command_encoder::copy_buffer_to_texture(buffer src,
                                                       size_t src_offset,
                                                       texture dst,
                                                       const texture_copy_region& region)
    {
        d3d12_buffer* from = m_device.lookup_buffer(src);
        d3d12_texture* to = m_device.lookup_texture(dst);
        ID3D12GraphicsCommandList* cmd = list();
        if (from == nullptr || to == nullptr || cmd == nullptr)
        {
            return;
        }
        // The buffer side is tightly packed, which a placed footprint takes
        // only when its rows are 256-byte multiples.
        const uint32_t row = region.width * texel_size_bytes(to->format);
        if (row % D3D12_TEXTURE_DATA_PITCH_ALIGNMENT != 0 || src_offset % D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT != 0)
        {
            LOG_ERR("d3d12: copy_buffer_to_texture: rows of %u bytes are not 256-byte aligned", row);
            return;
        }
        m_states.rest_all();
        m_states.use_buffer(src.id, buffer_read_states, buffer_read_states, resource_state::copy_src);
        m_states.use_texture(
            dst.id, to->track_desc(), single_subresource(region.mip_level, region.layer), resource_state::copy_dst);
        m_device.record_transitions(cmd, m_states);
        D3D12_TEXTURE_COPY_LOCATION target{};
        target.pResource = to->resource;
        target.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        target.SubresourceIndex = region.mip_level + region.layer * to->mip_levels;
        D3D12_TEXTURE_COPY_LOCATION source{};
        source.pResource = from->resource;
        source.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        source.PlacedFootprint.Offset = from->region_offset(m_device.frame_slot()) + src_offset;
        source.PlacedFootprint.Footprint.Format = to->dxgi;
        source.PlacedFootprint.Footprint.Width = region.width;
        source.PlacedFootprint.Footprint.Height = region.height;
        source.PlacedFootprint.Footprint.Depth = region.depth;
        source.PlacedFootprint.Footprint.RowPitch = row;
        cmd->CopyTextureRegion(&target, region.x, region.y, region.z, &source, nullptr);
    }

    void d3d12_command_encoder::copy_texture_to_buffer(texture src,
                                                       const texture_copy_region& region,
                                                       buffer dst,
                                                       size_t dst_offset)
    {
        ID3D12GraphicsCommandList* cmd = list();
        const d3d12_texture* from = m_device.lookup_texture(src);
        const d3d12_buffer* to = m_device.lookup_buffer(dst);
        if (from == nullptr || to == nullptr || cmd == nullptr)
        {
            return;
        }
        const copy_rows rows = region_copy_rows(from->format, region);
        const size_t packed_bytes = texture_region_bytes(from->format, region);
        if (dst_offset > to->size || packed_bytes > to->size - dst_offset)
        {
            LOG_ERR("d3d12: copy_texture_to_buffer: %zu bytes at offset %zu exceed the %zu-byte buffer",
                    packed_bytes,
                    dst_offset,
                    to->size);
            return;
        }
        const uint64_t target_offset = to->region_offset(m_device.frame_slot()) + dst_offset;
        // Rows a placed footprint cannot take go through the scratch, laid
        // out as one, and from there into place row by row.
        const bool direct = footprint_is_packed(rows, target_offset);
        const buffer scratch = direct ? buffer{} : m_device.copy_scratch(footprint_size(rows));
        const d3d12_buffer* staging = direct ? to : m_device.lookup_buffer(scratch);
        if (staging == nullptr)
        {
            return;
        }
        m_states.rest_all();
        m_states.use_texture(
            src.id, from->track_desc(), single_subresource(region.mip_level, region.layer), resource_state::copy_src);
        m_states.use_buffer(
            direct ? dst.id : scratch.id, buffer_read_states, buffer_read_states, resource_state::copy_dst);
        m_device.record_transitions(cmd, m_states);
        D3D12_TEXTURE_COPY_LOCATION source{};
        source.pResource = from->resource;
        source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        source.SubresourceIndex = region.mip_level + region.layer * from->mip_levels;
        D3D12_TEXTURE_COPY_LOCATION target{};
        target.pResource = staging->resource;
        target.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        target.PlacedFootprint.Offset = direct ? target_offset : 0;
        target.PlacedFootprint.Footprint.Format = from->is_depth ? dxgi_depth_srv_format(from->format) : from->dxgi;
        target.PlacedFootprint.Footprint.Width = region.width;
        target.PlacedFootprint.Footprint.Height = region.height;
        target.PlacedFootprint.Footprint.Depth = region.depth;
        target.PlacedFootprint.Footprint.RowPitch = static_cast<UINT>(footprint_row_pitch(rows.row_bytes));
        D3D12_BOX box{};
        box.left = region.x;
        box.top = region.y;
        box.front = region.z;
        box.right = region.x + region.width;
        box.bottom = region.y + region.height;
        box.back = region.z + region.depth;
        cmd->CopyTextureRegion(&target, 0, 0, 0, &source, &box);
        if (direct)
        {
            return;
        }
        m_states.use_buffer(scratch.id, buffer_read_states, buffer_read_states, resource_state::copy_src);
        m_states.use_buffer(dst.id, buffer_read_states, buffer_read_states, resource_state::copy_dst);
        m_device.record_transitions(cmd, m_states);
        for (uint32_t i = 0, count = repack_copy_count(rows); i < count; ++i)
        {
            const repack_span span = repack_copy(rows, i);
            cmd->CopyBufferRegion(
                to->resource, target_offset + span.packed_offset, staging->resource, span.footprint_offset, span.size);
        }
        // The scratch rests again before the next copy can replace it with
        // a larger one.
        m_states.rest_all();
        m_device.record_transitions(cmd, m_states);
    }

    void d3d12_command_encoder::push_debug_group(const char* name)
    {
        ID3D12GraphicsCommandList* cmd = list();
        if (cmd == nullptr)
        {
            return;
        }
        // An event PIX and the debug layer show: a UTF-16 string, the
        // metadata PIX gives one (PIX_EVENT_UNICODE_VERSION).
        const std::wstring text = widen(name != nullptr ? name : "");
        cmd->BeginEvent(0, text.c_str(), static_cast<UINT>((text.size() + 1) * sizeof(wchar_t)));
        ++m_debug_depth;
    }

    void d3d12_command_encoder::pop_debug_group()
    {
        if (m_list == nullptr || m_debug_depth == 0)
        {
            return;
        }
        m_list->EndEvent();
        --m_debug_depth;
    }

    void d3d12_command_encoder::reset_queries(query_set /*set*/, uint32_t /*first*/, uint32_t /*count*/)
    {
        // A timestamp query needs no reset before it is written again.
    }

    void d3d12_command_encoder::write_timestamp(query_set set, uint32_t index)
    {
        if (ID3D12GraphicsCommandList* cmd = list())
        {
            m_device.write_timestamp(cmd, m_states, set, index);
        }
    }

    // -- Render pass encoder ------------------------------------------------

    d3d12_render_pass_encoder::d3d12_render_pass_encoder(d3d12_device& device,
                                                         d3d12_command_encoder* owner,
                                                         ID3D12GraphicsCommandList* list,
                                                         const d3d12_pass_targets& targets,
                                                         const attachment_formats& formats,
                                                         uint32_t width,
                                                         uint32_t height,
                                                         bool takes_secondaries)
        : m_device{device}, m_owner{owner}, m_list{list}, m_targets{targets}, m_formats{formats}, m_width{width},
          m_height{height}, m_takes_secondaries{takes_secondaries}
    {
        m_viewport.Width = static_cast<float>(width);
        m_viewport.Height = static_cast<float>(height);
        m_viewport.MaxDepth = 1.0f;
        m_scissor.right = static_cast<LONG>(width);
        m_scissor.bottom = static_cast<LONG>(height);
    }

    d3d12_render_pass_encoder::d3d12_render_pass_encoder(d3d12_render_pass_encoder& primary,
                                                         ID3D12GraphicsCommandList* list)
        : d3d12_render_pass_encoder(primary.m_device,
                                    nullptr,
                                    list,
                                    primary.m_targets,
                                    primary.m_formats,
                                    primary.m_width,
                                    primary.m_height,
                                    false)
    {
        m_primary = &primary;
    }

    d3d12_render_pass_encoder::~d3d12_render_pass_encoder()
    {
        if (m_primary != nullptr && m_list != nullptr)
        {
            // A secondary never executed: its list goes back unexecuted.
            m_device.frame().discard(m_list);
        }
    }

    void d3d12_render_pass_encoder::bind_targets()
    {
        if (m_list == nullptr)
        {
            return;
        }
        m_list->OMSetRenderTargets(m_targets.rtv_count,
                                   m_targets.rtv_count != 0 ? m_targets.rtvs.data() : nullptr,
                                   FALSE,
                                   m_targets.dsv.ptr != 0 ? &m_targets.dsv : nullptr);
        m_list->RSSetViewports(1, &m_viewport);
        m_list->RSSetScissorRects(1, &m_scissor);
        m_list->OMSetStencilRef(m_stencil_reference);
        apply_shading_rate();
    }

    void d3d12_render_pass_encoder::set_shading_rate(shading_rate rate, bool use_image)
    {
        m_shading_rate = rate;
        m_use_shading_rate_image = use_image;
        apply_shading_rate();
    }

    void d3d12_render_pass_encoder::apply_shading_rate()
    {
        const device_features& features = m_device.features();
        if (m_list == nullptr || !features.variable_rate_shading)
        {
            return;
        }
        ID3D12GraphicsCommandList5* list = mesh_list();
        if (list == nullptr)
        {
            return;
        }
        const shading_rate rate = supported_shading_rate(m_shading_rate, features.shading_rate_4x4);
        if (!features.shading_rate_image)
        {
            // Tier 1: the draw's rate alone, its combiners passing it through.
            list->RSSetShadingRate(static_cast<D3D12_SHADING_RATE>(shading_rate_texel(rate)), nullptr);
            return;
        }
        // Tier 2: the per-primitive rate passes the draw's through, and the
        // image's tile, where the draw takes it, overrides the result. Every
        // pass sets its own image, so a later pass never reads this one's.
        const bool image = m_use_shading_rate_image && m_targets.shading_rate_image != nullptr;
        const std::array<D3D12_SHADING_RATE_COMBINER, D3D12_RS_SET_SHADING_RATE_COMBINER_COUNT> combiners{
            D3D12_SHADING_RATE_COMBINER_PASSTHROUGH,
            image ? D3D12_SHADING_RATE_COMBINER_OVERRIDE : D3D12_SHADING_RATE_COMBINER_PASSTHROUGH};
        list->RSSetShadingRate(static_cast<D3D12_SHADING_RATE>(shading_rate_texel(rate)), combiners.data());
        list->RSSetShadingRateImage(m_targets.shading_rate_image);
    }

    void d3d12_render_pass_encoder::set_pipeline(pipeline pipeline_handle)
    {
        if (m_list == nullptr)
        {
            return;
        }
        d3d12_pipeline* record = m_device.lookup_pipeline(pipeline_handle);
        if (record == nullptr || record->compute || record->root == nullptr)
        {
            LOG_ERR("d3d12: set_pipeline: not a graphics pipeline");
            return;
        }
        ID3D12PipelineState* state = m_device.graphics_state(*record, m_formats, true);
        if (state == nullptr)
        {
            m_pipeline = nullptr;
            return;
        }
        m_pipeline = record;
        m_list->SetPipelineState(state);
        m_list->IASetPrimitiveTopology(record->topology);
        m_list->OMSetStencilRef(m_stencil_reference);
        if (record->instance_index)
        {
            const D3D12_VERTEX_BUFFER_VIEW view = m_device.instance_index_view();
            m_list->IASetVertexBuffers(d3d12_device::instance_index_slot, 1, &view);
        }
        if (m_root != record->root->object.Get())
        {
            // A different root signature drops every root binding: what
            // the pass bound is bound again through the new one.
            m_root = record->root->object.Get();
            m_list->SetGraphicsRootSignature(m_root);
            for (uint32_t group = 0; group < max_bind_groups; ++group)
            {
                apply_group(group);
            }
            apply_push_constants();
        }
    }

    void d3d12_render_pass_encoder::set_vertex_buffer(uint32_t slot,
                                                      buffer buffer_handle,
                                                      size_t offset,
                                                      uint32_t stride_override)
    {
        if (m_list == nullptr)
        {
            return;
        }
        d3d12_buffer* buf = m_device.lookup_buffer(buffer_handle);
        if (buf == nullptr || buf->resource == nullptr || offset > buf->size)
        {
            return;
        }
        m_device.ensure_buffer_current(*buf);
        uint32_t stride = stride_override;
        if (stride == 0 && m_pipeline != nullptr && slot < m_pipeline->vertex_strides.size())
        {
            stride = m_pipeline->vertex_strides[slot];
        }
        D3D12_VERTEX_BUFFER_VIEW view{};
        view.BufferLocation = buf->address + buf->region_offset(m_device.frame_slot()) + offset;
        view.SizeInBytes = static_cast<UINT>(buf->size - offset);
        view.StrideInBytes = stride;
        m_list->IASetVertexBuffers(slot, 1, &view);
    }

    void d3d12_render_pass_encoder::set_index_buffer(buffer buffer_handle, index_format format)
    {
        if (m_list == nullptr)
        {
            return;
        }
        d3d12_buffer* buf = m_device.lookup_buffer(buffer_handle);
        if (buf == nullptr || buf->resource == nullptr)
        {
            return;
        }
        m_device.ensure_buffer_current(*buf);
        D3D12_INDEX_BUFFER_VIEW view{};
        view.BufferLocation = buf->address + buf->region_offset(m_device.frame_slot());
        view.SizeInBytes = static_cast<UINT>(buf->size);
        view.Format = format == index_format::uint16 ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT;
        m_list->IASetIndexBuffer(&view);
    }

    void d3d12_render_pass_encoder::set_bind_group(uint32_t group,
                                                   bind_group bind_group_handle,
                                                   std::span<const uint32_t> dynamic_offsets)
    {
        if (m_list == nullptr ||
            !store_group(m_bindings, group, bind_group_handle, dynamic_offsets, "d3d12 render pass"))
        {
            return;
        }
        apply_group(group);
    }

    void d3d12_render_pass_encoder::apply_group(uint32_t group)
    {
        if (m_pipeline == nullptr || !m_bindings.groups[group].group.valid())
        {
            return;
        }
        bind_group_parameters(m_device, m_list, *m_pipeline, m_bindings.groups[group], group, true);
    }

    void d3d12_render_pass_encoder::push_constants(shader_stages /*stages*/,
                                                   uint32_t offset,
                                                   uint32_t size,
                                                   const void* data)
    {
        if (m_list == nullptr || data == nullptr || offset % 4 != 0 || size % 4 != 0 ||
            offset + size > m_bindings.push_words.size() * 4)
        {
            return;
        }
        std::memcpy(reinterpret_cast<std::byte*>(m_bindings.push_words.data()) + offset, data, size);
        m_bindings.push_end = std::max(m_bindings.push_end, offset + size);
        if (m_pipeline != nullptr && m_pipeline->root->push_constants >= 0)
        {
            const uint32_t words = std::min(size / 4,
                                            m_pipeline->root->push_constant_words -
                                                std::min(offset / 4, m_pipeline->root->push_constant_words));
            if (words != 0)
            {
                m_list->SetGraphicsRoot32BitConstants(
                    static_cast<UINT>(m_pipeline->root->push_constants), words, data, offset / 4);
            }
        }
    }

    void d3d12_render_pass_encoder::apply_push_constants()
    {
        if (m_pipeline == nullptr || m_pipeline->root->push_constants < 0 || m_bindings.push_end == 0)
        {
            return;
        }
        const uint32_t words = std::min((m_bindings.push_end + 3) / 4, m_pipeline->root->push_constant_words);
        m_list->SetGraphicsRoot32BitConstants(
            static_cast<UINT>(m_pipeline->root->push_constants), words, m_bindings.push_words.data(), 0);
    }

    void d3d12_render_pass_encoder::set_viewport(int x, int y, int width, int height)
    {
        if (m_list == nullptr)
        {
            return;
        }
        D3D12_VIEWPORT viewport{};
        viewport.TopLeftX = static_cast<float>(x);
        viewport.TopLeftY = static_cast<float>(y);
        viewport.Width = static_cast<float>(width);
        viewport.Height = static_cast<float>(height);
        viewport.MinDepth = 0.0f;
        viewport.MaxDepth = 1.0f;
        m_viewport = viewport;
        m_list->RSSetViewports(1, &viewport);
        set_scissor(x, y, width, height);
    }

    void d3d12_render_pass_encoder::set_scissor(int x, int y, int width, int height)
    {
        if (m_list == nullptr)
        {
            return;
        }
        D3D12_RECT rect{};
        rect.left = std::max(x, 0);
        rect.top = std::max(y, 0);
        rect.right = std::min(x + width, static_cast<int>(m_width));
        rect.bottom = std::min(y + height, static_cast<int>(m_height));
        rect.right = std::max(rect.right, rect.left);
        rect.bottom = std::max(rect.bottom, rect.top);
        m_scissor = rect;
        m_list->RSSetScissorRects(1, &rect);
    }

    void d3d12_render_pass_encoder::set_stencil_reference(uint32_t reference)
    {
        m_stencil_reference = reference;
        if (m_list != nullptr)
        {
            m_list->OMSetStencilRef(reference);
        }
    }

    void d3d12_render_pass_encoder::draw(uint32_t vertex_count,
                                         uint32_t instance_count,
                                         uint32_t first_vertex,
                                         uint32_t first_instance)
    {
        if (m_list == nullptr || m_pipeline == nullptr)
        {
            return;
        }
        m_list->DrawInstanced(vertex_count, instance_count, first_vertex, first_instance);
    }

    void d3d12_render_pass_encoder::draw_indexed(uint32_t index_count,
                                                 uint32_t instance_count,
                                                 uint32_t first_index,
                                                 int32_t base_vertex,
                                                 uint32_t first_instance)
    {
        if (m_list == nullptr || m_pipeline == nullptr)
        {
            return;
        }
        m_list->DrawIndexedInstanced(index_count, instance_count, first_index, base_vertex, first_instance);
    }

    void d3d12_render_pass_encoder::draw_indexed_indirect(buffer indirect_buffer, size_t offset)
    {
        multi_draw_indexed_indirect(indirect_buffer, offset, 1, sizeof(D3D12_DRAW_INDEXED_ARGUMENTS));
    }

    void d3d12_render_pass_encoder::multi_draw_indexed_indirect(buffer indirect_buffer,
                                                                size_t offset,
                                                                uint32_t draw_count,
                                                                uint32_t stride)
    {
        if (m_list == nullptr || m_pipeline == nullptr || draw_count == 0)
        {
            return;
        }
        d3d12_buffer* buf = m_device.lookup_buffer(indirect_buffer);
        ID3D12CommandSignature* signature = m_device.draw_indexed_signature(stride);
        if (buf == nullptr || signature == nullptr)
        {
            return;
        }
        m_list->ExecuteIndirect(
            signature, draw_count, buf->resource, buf->region_offset(m_device.frame_slot()) + offset, nullptr, 0);
    }

    void d3d12_render_pass_encoder::draw_indexed_indirect_count(buffer indirect_buffer,
                                                                size_t offset,
                                                                buffer count_buffer,
                                                                size_t count_offset,
                                                                uint32_t max_draw_count,
                                                                uint32_t stride)
    {
        if (m_list == nullptr || m_pipeline == nullptr || max_draw_count == 0)
        {
            return;
        }
        d3d12_buffer* buf = m_device.lookup_buffer(indirect_buffer);
        d3d12_buffer* count = m_device.lookup_buffer(count_buffer);
        ID3D12CommandSignature* signature = m_device.draw_indexed_signature(stride);
        if (buf == nullptr || count == nullptr || signature == nullptr)
        {
            return;
        }
        const uint32_t slot = m_device.frame_slot();
        m_list->ExecuteIndirect(signature,
                                max_draw_count,
                                buf->resource,
                                buf->region_offset(slot) + offset,
                                count->resource,
                                count->region_offset(slot) + count_offset);
    }

    bool d3d12_render_pass_encoder::mesh_pipeline_bound(const char* what) const
    {
        if (m_pipeline == nullptr)
        {
            return false;
        }
        if (!m_pipeline->mesh)
        {
            LOG_ERR("d3d12: %s: the bound pipeline is not a mesh pipeline", what);
            return false;
        }
        return true;
    }

    ID3D12GraphicsCommandList6* d3d12_render_pass_encoder::mesh_list()
    {
        if (m_mesh_list_of != m_list)
        {
            m_mesh_list.Reset();
            m_mesh_list_of = m_list;
            if (m_list != nullptr && FAILED(m_list->QueryInterface(IID_PPV_ARGS(&m_mesh_list))))
            {
                m_mesh_list.Reset();
            }
        }
        return m_mesh_list.Get();
    }

    void d3d12_render_pass_encoder::draw_mesh_tasks(uint32_t x, uint32_t y, uint32_t z)
    {
        if (m_list == nullptr || x == 0 || y == 0 || z == 0 || !mesh_pipeline_bound("draw_mesh_tasks"))
        {
            return;
        }
        if (!mesh_dispatch_fits(x, y, z))
        {
            // Past the limits DispatchMesh would remove the device.
            LOG_ERR("d3d12: draw_mesh_tasks: %ux%ux%u workgroups is more than one launch takes", x, y, z);
            return;
        }
        ID3D12GraphicsCommandList6* list = mesh_list();
        if (list == nullptr)
        {
            LOG_ERR("d3d12: draw_mesh_tasks: the command list cannot launch mesh tasks");
            return;
        }
        list->DispatchMesh(x, y, z);
    }

    void d3d12_render_pass_encoder::draw_mesh_tasks_indirect(buffer indirect_buffer,
                                                             size_t offset,
                                                             uint32_t draw_count,
                                                             uint32_t stride)
    {
        if (m_list == nullptr || draw_count == 0 || !mesh_pipeline_bound("draw_mesh_tasks_indirect"))
        {
            return;
        }
        d3d12_buffer* buf = m_device.lookup_buffer(indirect_buffer);
        ID3D12CommandSignature* signature = m_device.dispatch_mesh_signature(stride);
        if (buf == nullptr || buf->resource == nullptr || signature == nullptr)
        {
            return;
        }
        m_list->ExecuteIndirect(
            signature, draw_count, buf->resource, buf->region_offset(m_device.frame_slot()) + offset, nullptr, 0);
    }

    void d3d12_render_pass_encoder::draw_mesh_tasks_indirect_count(buffer indirect_buffer,
                                                                   size_t offset,
                                                                   buffer count_buffer,
                                                                   size_t count_offset,
                                                                   uint32_t max_draw_count,
                                                                   uint32_t stride)
    {
        if (m_list == nullptr || max_draw_count == 0 || !mesh_pipeline_bound("draw_mesh_tasks_indirect_count"))
        {
            return;
        }
        d3d12_buffer* buf = m_device.lookup_buffer(indirect_buffer);
        d3d12_buffer* count = m_device.lookup_buffer(count_buffer);
        ID3D12CommandSignature* signature = m_device.dispatch_mesh_signature(stride);
        if (buf == nullptr || buf->resource == nullptr || count == nullptr || count->resource == nullptr ||
            signature == nullptr)
        {
            return;
        }
        const uint32_t slot = m_device.frame_slot();
        m_list->ExecuteIndirect(signature,
                                max_draw_count,
                                buf->resource,
                                buf->region_offset(slot) + offset,
                                count->resource,
                                count->region_offset(slot) + count_offset);
    }

    std::unique_ptr<render_pass_encoder> d3d12_render_pass_encoder::begin_secondary(uint32_t /*lane*/)
    {
        if (!m_takes_secondaries || m_primary != nullptr)
        {
            LOG_ERR("d3d12: begin_secondary: the pass was not begun for secondaries");
            return nullptr;
        }
        if (m_list == nullptr)
        {
            // The pass records nothing (no swapchain buffer): neither do
            // its secondaries.
            return std::unique_ptr<render_pass_encoder>(new d3d12_render_pass_encoder(*this, nullptr));
        }
        ID3D12GraphicsCommandList* list = m_device.frame().open_list();
        if (list == nullptr)
        {
            LOG_ERR("d3d12: begin_secondary: no command list could be opened");
            return nullptr;
        }
        m_device.bind_descriptor_heaps(list);
        auto secondary = std::unique_ptr<d3d12_render_pass_encoder>(new d3d12_render_pass_encoder(*this, list));
        // A secondary starts over the whole target, like a fresh pass.
        secondary->bind_targets();
        return secondary;
    }

    void d3d12_render_pass_encoder::execute_secondary(render_pass_encoder& secondary)
    {
        auto& other = static_cast<d3d12_render_pass_encoder&>(secondary);
        if (other.m_primary != this)
        {
            LOG_ERR("d3d12: execute_secondary: the encoder is not a secondary of this pass");
            return;
        }
        if (!other.m_ended)
        {
            LOG_ERR("d3d12: execute_secondary: the secondary was not ended");
            return;
        }
        if (other.m_list == nullptr || m_list == nullptr || m_owner == nullptr)
        {
            return;
        }
        ID3D12GraphicsCommandList* inserted = other.m_list;
        other.m_list = nullptr;
        m_list = m_owner->splice(inserted);
        if (m_list == nullptr)
        {
            return;
        }
        // The pass goes on in a new list: its targets and dynamic state
        // are bound again, and its pipeline, groups and push constants
        // with its next pipeline.
        bind_targets();
        m_pipeline = nullptr;
        m_root = nullptr;
    }

    void d3d12_render_pass_encoder::end()
    {
        m_ended = true;
    }

    // -- Compute pass encoder -----------------------------------------------

    d3d12_compute_pass_encoder::d3d12_compute_pass_encoder(d3d12_command_encoder& encoder) : m_encoder{encoder} {}

    void d3d12_compute_pass_encoder::set_pipeline(pipeline pipeline_handle)
    {
        ID3D12GraphicsCommandList* list = m_encoder.list();
        d3d12_pipeline* record = m_encoder.device().lookup_pipeline(pipeline_handle);
        if (list == nullptr || record == nullptr || !record->compute || !record->compute_state)
        {
            if (record != nullptr && !record->compute)
            {
                LOG_ERR("d3d12: compute set_pipeline: not a compute pipeline");
            }
            m_pipeline = nullptr;
            return;
        }
        m_pipeline = record;
        list->SetPipelineState(record->compute_state.Get());
        if (m_root != record->root->object.Get())
        {
            m_root = record->root->object.Get();
            list->SetComputeRootSignature(m_root);
            for (uint32_t group = 0; group < max_bind_groups; ++group)
            {
                apply_group(group);
            }
        }
    }

    void d3d12_compute_pass_encoder::set_bind_group(uint32_t group,
                                                    bind_group bind_group_handle,
                                                    std::span<const uint32_t> dynamic_offsets)
    {
        if (m_encoder.list() == nullptr ||
            !store_group(m_bindings, group, bind_group_handle, dynamic_offsets, "d3d12 compute pass"))
        {
            return;
        }
        apply_group(group);
    }

    void d3d12_compute_pass_encoder::apply_group(uint32_t group)
    {
        if (m_pipeline == nullptr || !m_bindings.groups[group].group.valid())
        {
            return;
        }
        bind_group_parameters(
            m_encoder.device(), m_encoder.list(), *m_pipeline, m_bindings.groups[group], group, false);
    }

    void d3d12_compute_pass_encoder::dispatch(uint32_t group_count_x, uint32_t group_count_y, uint32_t group_count_z)
    {
        ID3D12GraphicsCommandList* list = m_encoder.list();
        if (list == nullptr || m_pipeline == nullptr)
        {
            return;
        }
        // Every resource the bound groups name enters the state the
        // pipeline's shader uses it in, in one barrier ahead of the
        // dispatch.
        resource_state_tracker& states = m_encoder.states();
        states.rest_all();
        for (uint32_t group = 0; group < max_bind_groups; ++group)
        {
            if (m_bindings.groups[group].group.valid())
            {
                m_encoder.device().use_compute_bindings(states, *m_pipeline, m_bindings.groups[group].group, group);
            }
        }
        m_encoder.device().record_transitions(list, states);
        list->Dispatch(group_count_x, group_count_y, group_count_z);
    }

    void d3d12_compute_pass_encoder::end() {}
} // namespace rendering_engine::gpu::backend::d3d12
