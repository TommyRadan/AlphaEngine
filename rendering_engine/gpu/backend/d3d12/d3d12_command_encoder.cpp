// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "gpu"

#include <rendering_engine/gpu/backend/d3d12/d3d12_command_encoder.hpp>

#include <core/log.hpp>
#include <rendering_engine/gpu/backend/d3d12/d3d12_device.hpp>

namespace rendering_engine::gpu::backend::d3d12
{
    namespace
    {
        D3D12_RESOURCE_BARRIER
        transition(ID3D12Resource* resource, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after)
        {
            D3D12_RESOURCE_BARRIER barrier{};
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barrier.Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
            barrier.Transition.pResource = resource;
            barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            barrier.Transition.StateBefore = before;
            barrier.Transition.StateAfter = after;
            return barrier;
        }
    } // namespace

    // -- Command encoder ----------------------------------------------------

    d3d12_command_encoder::d3d12_command_encoder(d3d12_device& device) : m_device{device} {}

    d3d12_command_encoder::~d3d12_command_encoder()
    {
        if (m_list != nullptr)
        {
            // Dropped without a submit: the list goes back unexecuted.
            m_device.frame().discard(m_list);
            m_list = nullptr;
        }
    }

    ID3D12GraphicsCommandList* d3d12_command_encoder::list()
    {
        if (m_list == nullptr && !m_device.device_removed())
        {
            m_list = m_device.frame().open_list();
        }
        return m_list;
    }

    ID3D12GraphicsCommandList* d3d12_command_encoder::finish()
    {
        if (m_list != nullptr && m_swapchain_buffer != nullptr)
        {
            const D3D12_RESOURCE_BARRIER barrier =
                transition(m_swapchain_buffer, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
            m_list->ResourceBarrier(1, &barrier);
        }
        ID3D12GraphicsCommandList* out = m_list;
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
            return std::make_unique<d3d12_render_pass_encoder>(nullptr, 0, 0);
        }
        if (!target->is_swapchain || m_device.swapchain().suspended())
        {
            return std::make_unique<d3d12_render_pass_encoder>(nullptr, target->width, target->height);
        }
        ID3D12GraphicsCommandList* cmd = list();
        d3d12_swapchain& swapchain = m_device.swapchain();
        ID3D12Resource* buffer = swapchain.current_buffer();
        if (cmd == nullptr || buffer == nullptr)
        {
            return std::make_unique<d3d12_render_pass_encoder>(nullptr, target->width, target->height);
        }
        if (m_swapchain_buffer != buffer)
        {
            const D3D12_RESOURCE_BARRIER barrier =
                transition(buffer, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
            cmd->ResourceBarrier(1, &barrier);
            m_swapchain_buffer = buffer;
        }

        const D3D12_CPU_DESCRIPTOR_HANDLE rtv = swapchain.current_rtv();
        const D3D12_CPU_DESCRIPTOR_HANDLE dsv = swapchain.dsv();
        const bool use_depth = descriptor.use_depth && target->has_depth;
        if (descriptor.color[0].load == load_op::clear)
        {
            const float* color = descriptor.color[0].clear_color.data();
            cmd->ClearRenderTargetView(rtv, color, 0, nullptr);
        }
        if (use_depth && descriptor.depth.load == load_op::clear)
        {
            cmd->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, descriptor.depth.clear_depth, 0, 0, nullptr);
        }
        cmd->OMSetRenderTargets(1, &rtv, FALSE, use_depth ? &dsv : nullptr);

        auto pass = std::make_unique<d3d12_render_pass_encoder>(cmd, swapchain.width(), swapchain.height());
        pass->set_viewport(0, 0, static_cast<int>(swapchain.width()), static_cast<int>(swapchain.height()));
        pass->set_scissor(0, 0, static_cast<int>(swapchain.width()), static_cast<int>(swapchain.height()));
        return pass;
    }

    std::unique_ptr<compute_pass_encoder> d3d12_command_encoder::begin_compute_pass()
    {
        return std::make_unique<d3d12_compute_pass_encoder>();
    }

    void d3d12_command_encoder::copy_buffer_to_buffer(
        buffer /*src*/, size_t /*src_offset*/, buffer /*dst*/, size_t /*dst_offset*/, size_t /*size*/)
    {
    }

    void d3d12_command_encoder::clear_buffer(buffer /*buffer_handle*/,
                                             size_t /*offset*/,
                                             size_t /*size*/,
                                             uint32_t /*value*/)
    {
    }

    void d3d12_command_encoder::enter_states(std::span<const texture_state_use> /*uses*/) {}

    void d3d12_command_encoder::copy_buffer_to_texture(buffer /*src*/,
                                                       size_t /*src_offset*/,
                                                       texture /*dst*/,
                                                       const texture_copy_region& /*region*/)
    {
    }

    void d3d12_command_encoder::copy_texture_to_buffer(texture /*src*/,
                                                       const texture_copy_region& /*region*/,
                                                       buffer /*dst*/,
                                                       size_t /*dst_offset*/)
    {
    }

    void d3d12_command_encoder::push_debug_group(const char* /*name*/) {}

    void d3d12_command_encoder::pop_debug_group() {}

    void d3d12_command_encoder::reset_queries(query_set /*set*/, uint32_t /*first*/, uint32_t /*count*/) {}

    void d3d12_command_encoder::write_timestamp(query_set /*set*/, uint32_t /*index*/) {}

    // -- Render pass encoder ------------------------------------------------

    d3d12_render_pass_encoder::d3d12_render_pass_encoder(ID3D12GraphicsCommandList* list,
                                                         uint32_t width,
                                                         uint32_t height)
        : m_list{list}, m_width{width}, m_height{height}
    {
    }

    void d3d12_render_pass_encoder::set_pipeline(pipeline /*pipeline_handle*/) {}

    void d3d12_render_pass_encoder::set_vertex_buffer(uint32_t /*slot*/,
                                                      buffer /*buffer_handle*/,
                                                      size_t /*offset*/,
                                                      uint32_t /*stride_override*/)
    {
    }

    void d3d12_render_pass_encoder::set_index_buffer(buffer /*buffer_handle*/, index_format /*format*/) {}

    void d3d12_render_pass_encoder::set_bind_group(uint32_t /*group*/,
                                                   bind_group /*bind_group_handle*/,
                                                   std::span<const uint32_t> /*dynamic_offsets*/)
    {
    }

    void d3d12_render_pass_encoder::push_constants(shader_stages /*stages*/,
                                                   uint32_t /*offset*/,
                                                   uint32_t /*size*/,
                                                   const void* /*data*/)
    {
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
        m_list->RSSetViewports(1, &viewport);
    }

    void d3d12_render_pass_encoder::set_scissor(int x, int y, int width, int height)
    {
        if (m_list == nullptr)
        {
            return;
        }
        D3D12_RECT rect{};
        rect.left = x < 0 ? 0 : x;
        rect.top = y < 0 ? 0 : y;
        rect.right = x + width;
        rect.bottom = y + height;
        if (rect.right > static_cast<LONG>(m_width))
        {
            rect.right = static_cast<LONG>(m_width);
        }
        if (rect.bottom > static_cast<LONG>(m_height))
        {
            rect.bottom = static_cast<LONG>(m_height);
        }
        if (rect.right < rect.left)
        {
            rect.right = rect.left;
        }
        if (rect.bottom < rect.top)
        {
            rect.bottom = rect.top;
        }
        m_list->RSSetScissorRects(1, &rect);
    }

    void d3d12_render_pass_encoder::set_stencil_reference(uint32_t reference)
    {
        if (m_list != nullptr)
        {
            m_list->OMSetStencilRef(reference);
        }
    }

    void d3d12_render_pass_encoder::draw(uint32_t /*vertex_count*/,
                                         uint32_t /*instance_count*/,
                                         uint32_t /*first_vertex*/,
                                         uint32_t /*first_instance*/)
    {
    }

    void d3d12_render_pass_encoder::draw_indexed(uint32_t /*index_count*/,
                                                 uint32_t /*instance_count*/,
                                                 uint32_t /*first_index*/,
                                                 int32_t /*base_vertex*/,
                                                 uint32_t /*first_instance*/)
    {
    }

    void d3d12_render_pass_encoder::draw_indexed_indirect(buffer /*indirect_buffer*/, size_t /*offset*/) {}

    void d3d12_render_pass_encoder::multi_draw_indexed_indirect(buffer /*indirect_buffer*/,
                                                                size_t /*offset*/,
                                                                uint32_t /*draw_count*/,
                                                                uint32_t /*stride*/)
    {
    }

    void d3d12_render_pass_encoder::draw_indexed_indirect_count(buffer /*indirect_buffer*/,
                                                                size_t /*offset*/,
                                                                buffer /*count_buffer*/,
                                                                size_t /*count_offset*/,
                                                                uint32_t /*max_draw_count*/,
                                                                uint32_t /*stride*/)
    {
    }

    std::unique_ptr<render_pass_encoder> d3d12_render_pass_encoder::begin_secondary(uint32_t /*lane*/)
    {
        return std::make_unique<d3d12_render_pass_encoder>(nullptr, m_width, m_height);
    }

    void d3d12_render_pass_encoder::execute_secondary(render_pass_encoder& /*secondary*/) {}

    void d3d12_render_pass_encoder::end() {}

    // -- Compute pass encoder -----------------------------------------------

    void d3d12_compute_pass_encoder::set_pipeline(pipeline /*pipeline_handle*/) {}

    void d3d12_compute_pass_encoder::set_bind_group(uint32_t /*group*/,
                                                    bind_group /*bind_group_handle*/,
                                                    std::span<const uint32_t> /*dynamic_offsets*/)
    {
    }

    void d3d12_compute_pass_encoder::dispatch(uint32_t /*group_count_x*/,
                                              uint32_t /*group_count_y*/,
                                              uint32_t /*group_count_z*/)
    {
    }

    void d3d12_compute_pass_encoder::end() {}
} // namespace rendering_engine::gpu::backend::d3d12
