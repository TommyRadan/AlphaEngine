// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file vk_pass_encoder.cpp
 * @brief @c vk_render_pass_encoder and @c vk_compute_pass_encoder,
 *        declared in vk_command_encoder.hpp.
 */

#include <rendering_engine/gpu/backend/vulkan/vk_command_encoder.hpp>

#include <algorithm>
#include <array>

#include <core/log.hpp>
#include <rendering_engine/gpu/backend/vulkan/vk_device.hpp>
#include <rendering_engine/gpu/backend/vulkan/vk_translate.hpp>
#include <rendering_engine/gpu/coordinate_convention.hpp>

namespace rendering_engine::gpu::backend::vulkan
{
    // -- vk_render_pass_encoder --------------------------------------

    namespace
    {
        // Every target renders y-up (gpu/coordinate_convention.hpp):
        // Vulkan's framebuffer y points down, so the viewport's height is
        // negative and its origin on the rectangle's bottom edge, which
        // maps NDC +y to the rectangle's top row. @p x / @p y / @p width /
        // @p height are the rectangle in window coordinates, from the
        // target's top-left corner.
        VkViewport make_viewport(int32_t x, int32_t y, int32_t width, int32_t height)
        {
            const gpu::viewport_transform transform = gpu::y_up_viewport(x, y, width, height);
            VkViewport vp{};
            vp.x = transform.x;
            vp.y = transform.y;
            vp.width = transform.width;
            vp.height = transform.height;
            vp.minDepth = 0.0f;
            vp.maxDepth = 1.0f;
            return vp;
        }

        // The scissor is the same window rectangle; a negative extent
        // is clamped away, since VkRect2D's extent is unsigned.
        VkRect2D make_scissor(int32_t x, int32_t y, int32_t width, int32_t height)
        {
            const gpu::window_rect rect = gpu::scissor_rect(x, y, width, height);
            VkRect2D scissor{};
            scissor.offset.x = rect.x;
            scissor.offset.y = rect.y;
            scissor.extent.width = rect.width;
            scissor.extent.height = rect.height;
            return scissor;
        }

        // A bind group that does not resolve — never created, already
        // destroyed, or its descriptor-set allocation failed — is an
        // error: silently keeping the previously bound set would draw
        // with wrong data and nothing in the log. Reported once per
        // handle per pass encoder rather than once per draw.
        void report_missing_bind_group(std::vector<uint64_t>& reported,
                                       const char* encoder,
                                       uint32_t group,
                                       bind_group handle)
        {
            if (std::find(reported.begin(), reported.end(), handle.id) != reported.end())
            {
                return;
            }
            reported.push_back(handle.id);
            LOG_ERR("%s::set_bind_group: bind group %llu at slot %u is not a live descriptor set; "
                    "draws keep the previously bound set",
                    encoder,
                    static_cast<unsigned long long>(handle.id),
                    group);
        }

        // True when @p dynamic_offsets carries exactly one offset per
        // dynamic slot of @p bg: a mismatched count is invalid for
        // vkCmdBindDescriptorSets, so the group is not bound and the
        // call site is reported once per handle per pass encoder.
        bool dynamic_offsets_match(std::vector<uint64_t>& reported,
                                   const char* encoder,
                                   uint32_t group,
                                   bind_group handle,
                                   const vk_bind_group& bg,
                                   std::span<const uint32_t> dynamic_offsets)
        {
            if (dynamic_offsets.size() == bg.dynamic_count)
            {
                return true;
            }
            if (std::find(reported.begin(), reported.end(), handle.id) == reported.end())
            {
                reported.push_back(handle.id);
                LOG_ERR("%s::set_bind_group: bind group %llu at slot %u takes %u dynamic offsets, %zu given; "
                        "it is not bound",
                        encoder,
                        static_cast<unsigned long long>(handle.id),
                        group,
                        bg.dynamic_count,
                        dynamic_offsets.size());
            }
            return false;
        }
    } // namespace

    vk_render_pass_encoder::vk_render_pass_encoder(vk_device& device,
                                                   VkCommandBuffer cmd,
                                                   const render_pass_descriptor& descriptor,
                                                   gpu::resource_state_tracker& states)
        : m_device{device}, m_cmd{cmd}
    {
        auto* target = device.lookup_render_target(descriptor.target);
        if (target == nullptr || cmd == VK_NULL_HANDLE)
        {
            LOG_ERR("vk_render_pass_encoder: missing %s", target == nullptr ? "render target" : "command buffer");
            return;
        }

        if (target->is_swapchain)
        {
            // Acquire before reading anything off the target. The
            // frame's fence wait and deferred-destroy drain already ran
            // in vk_device::begin_frame; this acquires the image lazily,
            // so a frame that never reaches the swapchain does not
            // acquire one — and it may rebuild the swapchain on the
            // way, which replaces the image views and the extent read
            // below. While the swapchain is suspended
            // (minimised) or the acquire failed, the pass records
            // nothing; the device has logged any real failure, and the
            // frame's other swapchain passes get the same answer.
            device.acquire_swapchain_image();
            if (!device.have_current_swapchain_image())
            {
                return;
            }
        }

        // The window backbuffer counts as one colour attachment.
        const uint32_t color_count =
            target->is_swapchain ? 1u
                                 : static_cast<uint32_t>(std::min<size_t>(target->color.size(), max_color_attachments));
        const bool use_depth = descriptor.use_depth && target->has_depth;

        // The views the pass renders into: the acquired image and the
        // frame slot's depth buffer for the swapchain, otherwise a
        // single-level, single-layer view of each attachment's texture.
        std::array<VkImageView, max_color_attachments> color_views{};
        VkImageView depth_view = VK_NULL_HANDLE;
        bool views_ok = true;
        if (target->is_swapchain)
        {
            color_views[0] = device.swapchain_image_view(device.current_swapchain_image_index());
            views_ok = color_views[0] != VK_NULL_HANDLE;
            if (use_depth)
            {
                depth_view = device.swapchain_depth_view();
                views_ok = views_ok && depth_view != VK_NULL_HANDLE;
            }
        }
        else
        {
            const auto view_of = [&device](const vk_attachment& attachment)
            {
                vk_texture* tex = device.lookup_texture(attachment.tex);
                return tex != nullptr ? device.attachment_image_view(*tex, attachment.mip_level, attachment.layer)
                                      : VK_NULL_HANDLE;
            };
            for (uint32_t i = 0; i < color_count; ++i)
            {
                color_views[i] = view_of(target->color[i]);
                views_ok = views_ok && color_views[i] != VK_NULL_HANDLE;
            }
            if (use_depth)
            {
                depth_view = view_of(target->depth);
                views_ok = views_ok && depth_view != VK_NULL_HANDLE;
            }
        }
        if (!views_ok)
        {
            LOG_ERR("vk_render_pass_encoder: an attachment of the target has no image view");
            return;
        }

        // The shading rate image, where the device reads one and it covers
        // the target in tiles of the device's size (gpu/shading_rate.hpp).
        VkImageView shading_rate_view = VK_NULL_HANDLE;
        const uint32_t tile = device.features().shading_rate_tile_size;
        if (descriptor.shading_rate_image.valid() && device.features().shading_rate_image)
        {
            vk_texture* rate = device.lookup_texture(descriptor.shading_rate_image);
            if (rate == nullptr || (rate->usage & texture_usage_shading_rate) == 0u ||
                rate->format != texture_format::r8_uint ||
                rate->width < shading_rate_image_extent(target->width, tile) ||
                rate->height < shading_rate_image_extent(target->height, tile))
            {
                LOG_ERR("vk_render_pass_encoder: the shading rate image is not an r8_uint texture made with "
                        "texture_usage_shading_rate that covers the target in %ux%u tiles; the pass shades at full "
                        "rate",
                        tile,
                        tile);
            }
            else
            {
                shading_rate_view = device.attachment_image_view(*rate, 0, 0);
            }
        }
        m_has_shading_rate_image = shading_rate_view != VK_NULL_HANDLE;

        m_formats = device.rendering_formats(*target, use_depth);
        m_target_width = target->width;
        m_target_height = target->height;
        m_is_swapchain = target->is_swapchain;
        m_secondary_contents = descriptor.parallel;
        device.note_render_pass_opened(target->is_swapchain, use_depth);

        // The pass moves no attachment between layouts: the tracker's
        // barrier puts every attachment in its attachment layout and
        // orders it against its previous use, here, outside the pass,
        // and the next use of each orders itself against the pass's
        // writes the same way.
        device.transition_render_pass_attachments(
            m_cmd, states, *target, descriptor, use_depth, m_has_shading_rate_image);

        std::array<VkRenderingAttachmentInfo, max_color_attachments> color_attachments{};
        for (uint32_t i = 0; i < color_count; ++i)
        {
            VkRenderingAttachmentInfo& attachment = color_attachments[i];
            attachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            attachment.imageView = color_views[i];
            attachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            attachment.loadOp = to_vk_load_op(descriptor.color[i].load);
            attachment.storeOp = to_vk_store_op(descriptor.color[i].store);
            attachment.clearValue.color = {{descriptor.color[i].clear_color[0],
                                            descriptor.color[i].clear_color[1],
                                            descriptor.color[i].clear_color[2],
                                            descriptor.color[i].clear_color[3]}};
        }
        // A stencil plane, when the depth format has one, loads, stores
        // and clears with depth, through the same view.
        VkRenderingAttachmentInfo depth_attachment{};
        depth_attachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        depth_attachment.imageView = depth_view;
        depth_attachment.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        depth_attachment.loadOp = to_vk_load_op(descriptor.depth.load);
        depth_attachment.storeOp = to_vk_store_op(descriptor.depth.store);
        depth_attachment.clearValue.depthStencil = {descriptor.depth.clear_depth, descriptor.depth.clear_stencil};

        VkRenderingInfo rendering{};
        rendering.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
        // A pass that takes its draws from secondaries records nothing
        // but vkCmdExecuteCommands until it ends — not even the dynamic
        // state, which every secondary sets for itself.
        rendering.flags = m_secondary_contents
                              ? static_cast<VkRenderingFlags>(VK_RENDERING_CONTENTS_SECONDARY_COMMAND_BUFFERS_BIT)
                              : VkRenderingFlags{0};
        rendering.renderArea.offset = {0, 0};
        rendering.renderArea.extent = {target->width, target->height};
        rendering.layerCount = 1;
        rendering.colorAttachmentCount = color_count;
        rendering.pColorAttachments = color_attachments.data();
        rendering.pDepthAttachment = use_depth ? &depth_attachment : nullptr;
        rendering.pStencilAttachment = use_depth && target->has_stencil ? &depth_attachment : nullptr;
        VkRenderingFragmentShadingRateAttachmentInfoKHR shading_rate_attachment{};
        shading_rate_attachment.sType = VK_STRUCTURE_TYPE_RENDERING_FRAGMENT_SHADING_RATE_ATTACHMENT_INFO_KHR;
        shading_rate_attachment.imageView = shading_rate_view;
        shading_rate_attachment.imageLayout = VK_IMAGE_LAYOUT_FRAGMENT_SHADING_RATE_ATTACHMENT_OPTIMAL_KHR;
        shading_rate_attachment.shadingRateAttachmentTexelSize = {tile, tile};
        if (m_has_shading_rate_image)
        {
            rendering.pNext = &shading_rate_attachment;
        }
        vkCmdBeginRendering(m_cmd, &rendering);
        m_in_pass = true;
        if (m_secondary_contents)
        {
            return;
        }

        const VkViewport vp =
            make_viewport(0, 0, static_cast<int32_t>(target->width), static_cast<int32_t>(target->height));
        vkCmdSetViewport(m_cmd, 0, 1, &vp);

        const VkRect2D scissor =
            make_scissor(0, 0, static_cast<int32_t>(target->width), static_cast<int32_t>(target->height));
        vkCmdSetScissor(m_cmd, 0, 1, &scissor);
        // Every pipeline takes the fragment shading rate as dynamic state
        // where the device has it: the pass starts at full rate.
        set_shading_rate(shading_rate::r1x1, false);
    }

    vk_render_pass_encoder::vk_render_pass_encoder(vk_device& device,
                                                   VkCommandBuffer cmd,
                                                   const vk_render_pass_encoder& primary)
        : m_device{device}, m_cmd{cmd}
    {
        m_primary = &primary;
        m_formats = primary.m_formats;
        m_target_width = primary.m_target_width;
        m_target_height = primary.m_target_height;
        m_is_swapchain = primary.m_is_swapchain;
        m_has_shading_rate_image = primary.m_has_shading_rate_image;
        m_secondary = true;
        if (cmd == VK_NULL_HANDLE)
        {
            return;
        }

        // The secondary continues the primary's dynamic-rendering
        // instance: it inherits the instance's attachment formats (so
        // its pipelines match them, like a variant bound on the primary
        // would) and is executed exactly once by the primary.
        VkCommandBufferInheritanceRenderingInfo inheritance_rendering{};
        inheritance_rendering.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_RENDERING_INFO;
        inheritance_rendering.colorAttachmentCount = m_formats.color_count;
        inheritance_rendering.pColorAttachmentFormats = m_formats.color.data();
        inheritance_rendering.depthAttachmentFormat = m_formats.depth;
        inheritance_rendering.stencilAttachmentFormat = m_formats.stencil;
        inheritance_rendering.rasterizationSamples = m_formats.samples;
        VkCommandBufferInheritanceInfo inheritance{};
        inheritance.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO;
        inheritance.pNext = &inheritance_rendering;
        VkCommandBufferBeginInfo begin{};
        begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT | VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT;
        begin.pInheritanceInfo = &inheritance;
        if (!vk_check(vkBeginCommandBuffer(m_cmd, &begin), "vkBeginCommandBuffer (secondary)"))
        {
            m_cmd = VK_NULL_HANDLE;
            return;
        }
        m_in_pass = true;

        // Dynamic state does not carry over from the primary: the
        // viewport and scissor start at the target's extent, as in a
        // freshly begun pass.
        const VkViewport vp =
            make_viewport(0, 0, static_cast<int32_t>(m_target_width), static_cast<int32_t>(m_target_height));
        vkCmdSetViewport(m_cmd, 0, 1, &vp);
        const VkRect2D scissor =
            make_scissor(0, 0, static_cast<int32_t>(m_target_width), static_cast<int32_t>(m_target_height));
        vkCmdSetScissor(m_cmd, 0, 1, &scissor);
        set_shading_rate(shading_rate::r1x1, false);
    }

    vk_render_pass_encoder::~vk_render_pass_encoder()
    {
        if (m_in_pass)
        {
            end();
        }
    }

    bool vk_render_pass_encoder::inline_recording()
    {
        if (!m_in_pass)
        {
            return false;
        }
        if (!m_secondary_contents)
        {
            return true;
        }
        if (!m_inline_reported)
        {
            m_inline_reported = true;
            LOG_ERR("vk_render_pass_encoder: a pass begun with render_pass_descriptor::parallel takes its draws from "
                    "secondary encoders; a draw-level call recorded on the primary is dropped");
        }
        return false;
    }

    void vk_render_pass_encoder::tally_draw(uint32_t vertex_count)
    {
        if (m_secondary)
        {
            ++m_tally.draws;
            m_tally.vertices += vertex_count;
            return;
        }
        m_device.note_draw(vertex_count);
    }

    void vk_render_pass_encoder::tally_draw_indexed(uint32_t index_count)
    {
        if (m_secondary)
        {
            ++m_tally.draws_indexed;
            m_tally.indices += index_count;
            return;
        }
        m_device.note_draw_indexed(index_count);
    }

    std::unique_ptr<render_pass_encoder> vk_render_pass_encoder::begin_secondary(uint32_t lane)
    {
        if (!m_in_pass || m_secondary)
        {
            LOG_ERR("vk_render_pass_encoder::begin_secondary: %s",
                    m_secondary ? "a secondary cannot open secondaries of its own" : "the pass is not open");
            return nullptr;
        }
        if (!m_secondary_contents)
        {
            LOG_ERR("vk_render_pass_encoder::begin_secondary: the pass was not begun with "
                    "render_pass_descriptor::parallel");
            return nullptr;
        }
        // Main thread, before the fork: the lane's pool is handed to the
        // thread that records the secondary from here until the join.
        VkCommandBuffer cmd = m_device.acquire_secondary_command_buffer(lane);
        if (cmd == VK_NULL_HANDLE)
        {
            LOG_ERR("vk_render_pass_encoder::begin_secondary: no secondary command buffer for lane %u", lane);
            return nullptr;
        }
        auto secondary = std::make_unique<vk_render_pass_encoder>(m_device, cmd, *this);
        if (!secondary->m_in_pass)
        {
            // vkBeginCommandBuffer failed and was logged; the buffer goes
            // back with the pool reset.
            return nullptr;
        }
        return secondary;
    }

    void vk_render_pass_encoder::execute_secondary(render_pass_encoder& secondary)
    {
        if (!m_in_pass || m_secondary || !m_secondary_contents)
        {
            LOG_ERR("vk_render_pass_encoder::execute_secondary: not an open pass that takes secondaries");
            return;
        }
        // Only this backend makes secondaries, through begin_secondary
        // on a pass like this one.
        auto& other = static_cast<vk_render_pass_encoder&>(secondary);
        if (!other.m_secondary || other.m_primary != this)
        {
            LOG_ERR("vk_render_pass_encoder::execute_secondary: the encoder is not a secondary of this pass");
            return;
        }
        if (!other.m_ended || other.m_executed)
        {
            LOG_ERR("vk_render_pass_encoder::execute_secondary: the secondary %s",
                    other.m_executed ? "was already executed" : "has not ended");
            return;
        }
        vkCmdExecuteCommands(m_cmd, 1, &other.m_cmd);
        other.m_executed = true;
        // Its draws count toward this frame like inline ones.
        m_device.note_draws(
            other.m_tally.draws, other.m_tally.vertices, other.m_tally.draws_indexed, other.m_tally.indices);
        other.m_tally = {};
    }

    void vk_render_pass_encoder::set_pipeline(pipeline pipeline_handle)
    {
        if (!inline_recording())
        {
            return;
        }
        auto* pipe = m_device.lookup_pipeline(pipeline_handle);
        if (pipe == nullptr || pipe->is_compute || pipe->layout == VK_NULL_HANDLE)
        {
            LOG_ERR("vk_render_pass_encoder::set_pipeline: bad pipeline (record=%p compute=%i layout=%p)",
                    static_cast<const void*>(pipe),
                    pipe != nullptr ? static_cast<int>(pipe->is_compute) : -1,
                    pipe != nullptr ? static_cast<const void*>(pipe->layout) : nullptr);
            return;
        }
        // Look up — or lazily build — the VkPipeline compiled for the
        // open pass's attachment formats. The same pipeline_descriptor
        // maps to one VkPipeline per set of formats; the cache is owned
        // by the vk_pipeline record.
        VkPipeline obj = m_device.graphics_pipeline_for(pipeline_handle, m_formats);
        if (obj == VK_NULL_HANDLE)
        {
            LOG_ERR("vk_render_pass_encoder::set_pipeline: graphics_pipeline_for returned null");
            return;
        }
        m_pipeline_handle = pipeline_handle;
        m_current_pipeline_layout = pipe->layout;
        vkCmdBindPipeline(m_cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, obj);
        // Every graphics pipeline declares the stencil reference
        // dynamic, so it is supplied after each bind.
        vkCmdSetStencilReference(m_cmd, VK_STENCIL_FACE_FRONT_AND_BACK, m_stencil_reference);
    }

    void vk_render_pass_encoder::set_vertex_buffer(uint32_t slot,
                                                   buffer buffer_handle,
                                                   size_t offset,
                                                   uint32_t stride_override)
    {
        if (!inline_recording())
        {
            return;
        }
        auto* buf = m_device.lookup_buffer(buffer_handle);
        if (buf == nullptr || buf->object == VK_NULL_HANDLE)
        {
            return;
        }
        // A multi-buffered buffer (an instance stream, the sprite
        // batch's quads) is read through this frame slot's copy, brought
        // up to date first.
        m_device.ensure_host_region_current(*buf);
        VkBuffer obj = buf->object;
        VkDeviceSize off = m_device.host_region_offset(*buf) + offset;
        // Every graphics pipeline declares
        // VK_DYNAMIC_STATE_VERTEX_INPUT_BINDING_STRIDE, so the spec
        // requires the stride to be supplied via vkCmdBindVertexBuffers2
        // before any draw — the non-2 variant leaves it undefined. If
        // the caller passed a stride_override (renderables that author
        // pipelines with stride==0 do this), use it; otherwise fall back
        // to the stride of the pipeline_descriptor it was built from
        // (tonemap_pass et al.).
        VkDeviceSize stride = stride_override;
        if (stride == 0)
        {
            if (auto* pipe = m_device.lookup_pipeline(m_pipeline_handle))
            {
                if (slot < pipe->descriptor.vertex_buffers.size())
                {
                    stride = pipe->descriptor.vertex_buffers[slot].stride;
                }
            }
        }
        m_device.cmd_bind_vertex_buffers2()(m_cmd, slot, 1, &obj, &off, nullptr, &stride);
    }

    void vk_render_pass_encoder::set_index_buffer(buffer buffer_handle, index_format format)
    {
        if (!inline_recording())
        {
            return;
        }
        auto* buf = m_device.lookup_buffer(buffer_handle);
        if (buf == nullptr || buf->object == VK_NULL_HANDLE)
        {
            return;
        }
        m_device.ensure_host_region_current(*buf);
        vkCmdBindIndexBuffer(m_cmd, buf->object, m_device.host_region_offset(*buf), to_vk_index_type(format));
    }

    void vk_render_pass_encoder::set_bind_group(uint32_t group,
                                                bind_group bind_group_handle,
                                                std::span<const uint32_t> dynamic_offsets)
    {
        if (!inline_recording() || m_current_pipeline_layout == VK_NULL_HANDLE)
        {
            return;
        }
        auto* bg = m_device.lookup_bind_group(bind_group_handle);
        if (bg == nullptr || bg->set_count == 0)
        {
            report_missing_bind_group(m_reported_bind_groups, "vk_render_pass_encoder", group, bind_group_handle);
            return;
        }
        if (!dynamic_offsets_match(
                m_reported_bind_groups, "vk_render_pass_encoder", group, bind_group_handle, *bg, dynamic_offsets))
        {
            return;
        }
        // This frame slot's set: it reads the slot's copy of every
        // multi-buffered buffer, each brought up to date first.
        m_device.prepare_bind_group(*bg);
        const VkDescriptorSet set = bg->descriptor_set(m_device.frame_slot());
        vkCmdBindDescriptorSets(m_cmd,
                                VK_PIPELINE_BIND_POINT_GRAPHICS,
                                m_current_pipeline_layout,
                                group,
                                1,
                                &set,
                                static_cast<uint32_t>(dynamic_offsets.size()),
                                dynamic_offsets.data());
    }

    void vk_render_pass_encoder::push_constants(shader_stages stages, uint32_t offset, uint32_t size, const void* data)
    {
        if (!inline_recording() || m_current_pipeline_layout == VK_NULL_HANDLE || data == nullptr)
        {
            return;
        }
        // The pushed bytes must sit inside a range the pipeline layout
        // declares for exactly these stages, and every declared range
        // they overlap must name the same stages (VUID-vkCmdPushConstants
        // -offset-01795 / -01796).
        const auto* pipe = m_device.lookup_pipeline(m_pipeline_handle);
        const uint64_t end = static_cast<uint64_t>(offset) + size;
        bool covered = false;
        bool conflicting = false;
        if (pipe != nullptr)
        {
            for (const auto& range : pipe->descriptor.push_constant_ranges)
            {
                const uint64_t range_end = static_cast<uint64_t>(range.offset) + range.size;
                if (offset >= range_end || end <= range.offset)
                {
                    continue;
                }
                if (range.stages != stages)
                {
                    conflicting = true;
                }
                else if (offset >= range.offset && end <= range_end)
                {
                    covered = true;
                }
            }
        }
        if (size == 0 || offset % 4u != 0u || size % 4u != 0u || stages == 0u || !covered || conflicting)
        {
            if (!m_push_constants_reported)
            {
                m_push_constants_reported = true;
                LOG_ERR("vk_render_pass_encoder::push_constants: %u bytes at offset %u for stages 0x%x do not match a "
                        "push-constant range of pipeline %llu; the push is dropped",
                        size,
                        offset,
                        stages,
                        static_cast<unsigned long long>(m_pipeline_handle.id));
            }
            return;
        }
        vkCmdPushConstants(m_cmd, m_current_pipeline_layout, to_vk_stage_flags(stages), offset, size, data);
    }

    void vk_render_pass_encoder::set_viewport(int x, int y, int width, int height)
    {
        if (!inline_recording())
        {
            return;
        }
        const VkViewport vp = make_viewport(x, y, width, height);
        vkCmdSetViewport(m_cmd, 0, 1, &vp);
        const VkRect2D scissor = make_scissor(x, y, width, height);
        vkCmdSetScissor(m_cmd, 0, 1, &scissor);
    }

    void vk_render_pass_encoder::set_scissor(int x, int y, int width, int height)
    {
        if (!inline_recording())
        {
            return;
        }
        const VkRect2D scissor = make_scissor(x, y, width, height);
        vkCmdSetScissor(m_cmd, 0, 1, &scissor);
    }

    void vk_render_pass_encoder::set_stencil_reference(uint32_t reference)
    {
        m_stencil_reference = reference;
        if (inline_recording())
        {
            vkCmdSetStencilReference(m_cmd, VK_STENCIL_FACE_FRONT_AND_BACK, reference);
        }
    }

    void vk_render_pass_encoder::set_shading_rate(shading_rate rate, bool use_image)
    {
        const PFN_vkCmdSetFragmentShadingRateKHR set_rate = m_device.cmd_set_fragment_shading_rate();
        if (set_rate == nullptr || !inline_recording())
        {
            return;
        }
        const shading_rate held = supported_shading_rate(rate, m_device.features().shading_rate_4x4);
        const VkExtent2D fragment{shading_rate_width(held), shading_rate_height(held)};
        // The pipeline's rate stands (no per-primitive rate is written);
        // the image's, where the draw takes it, replaces it.
        const std::array<VkFragmentShadingRateCombinerOpKHR, 2> combiners{
            VK_FRAGMENT_SHADING_RATE_COMBINER_OP_KEEP_KHR,
            use_image && m_has_shading_rate_image ? VK_FRAGMENT_SHADING_RATE_COMBINER_OP_REPLACE_KHR
                                                  : VK_FRAGMENT_SHADING_RATE_COMBINER_OP_KEEP_KHR};
        set_rate(m_cmd, &fragment, combiners.data());
    }

    void vk_render_pass_encoder::draw(uint32_t vertex_count,
                                      uint32_t instance_count,
                                      uint32_t first_vertex,
                                      uint32_t first_instance)
    {
        if (inline_recording())
        {
            vkCmdDraw(m_cmd, vertex_count, instance_count, first_vertex, first_instance);
            tally_draw(vertex_count);
        }
    }

    void vk_render_pass_encoder::draw_indexed(uint32_t index_count,
                                              uint32_t instance_count,
                                              uint32_t first_index,
                                              int32_t base_vertex,
                                              uint32_t first_instance)
    {
        if (inline_recording())
        {
            vkCmdDrawIndexed(m_cmd, index_count, instance_count, first_index, base_vertex, first_instance);
            tally_draw_indexed(index_count);
        }
    }

    void vk_render_pass_encoder::draw_indexed_indirect(buffer indirect_buffer, size_t offset)
    {
        if (!inline_recording())
        {
            return;
        }
        auto* buf = m_device.lookup_buffer(indirect_buffer);
        if (buf == nullptr || buf->object == VK_NULL_HANDLE)
        {
            return;
        }
        m_device.ensure_host_region_current(*buf);
        vkCmdDrawIndexedIndirect(m_cmd, buf->object, m_device.host_region_offset(*buf) + offset, 1, 0);
    }

    void vk_render_pass_encoder::multi_draw_indexed_indirect(buffer indirect_buffer,
                                                             size_t offset,
                                                             uint32_t draw_count,
                                                             uint32_t stride)
    {
        if (!inline_recording())
        {
            return;
        }
        auto* buf = m_device.lookup_buffer(indirect_buffer);
        if (buf == nullptr || buf->object == VK_NULL_HANDLE)
        {
            return;
        }
        m_device.ensure_host_region_current(*buf);
        const VkDeviceSize base = m_device.host_region_offset(*buf) + offset;
        if (draw_count > 1 && !m_device.features().multi_draw_indirect)
        {
            // Without multiDrawIndirect a drawCount above one is
            // illegal; the records are issued one at a time, stepping
            // by the caller's stride.
            for (uint32_t i = 0; i < draw_count; ++i)
            {
                vkCmdDrawIndexedIndirect(m_cmd, buf->object, base + static_cast<VkDeviceSize>(i) * stride, 1, stride);
            }
            return;
        }
        vkCmdDrawIndexedIndirect(m_cmd, buf->object, base, draw_count, stride);
    }

    void vk_render_pass_encoder::draw_indexed_indirect_count(buffer indirect_buffer,
                                                             size_t offset,
                                                             buffer count_buffer,
                                                             size_t count_offset,
                                                             uint32_t max_draw_count,
                                                             uint32_t stride)
    {
        if (!inline_recording() || max_draw_count == 0)
        {
            return;
        }
        if (!m_device.features().draw_indirect_count)
        {
            // Every record up to the maximum; the writer zeroes the
            // instance count of the ones past the count.
            multi_draw_indexed_indirect(indirect_buffer, offset, max_draw_count, stride);
            return;
        }
        auto* buf = m_device.lookup_buffer(indirect_buffer);
        auto* count = m_device.lookup_buffer(count_buffer);
        if (buf == nullptr || buf->object == VK_NULL_HANDLE || count == nullptr || count->object == VK_NULL_HANDLE)
        {
            return;
        }
        m_device.ensure_host_region_current(*buf);
        m_device.ensure_host_region_current(*count);
        vkCmdDrawIndexedIndirectCount(m_cmd,
                                      buf->object,
                                      m_device.host_region_offset(*buf) + offset,
                                      count->object,
                                      m_device.host_region_offset(*count) + count_offset,
                                      max_draw_count,
                                      stride);
    }

    void vk_render_pass_encoder::draw_mesh_tasks(uint32_t x, uint32_t y, uint32_t z)
    {
        if (!inline_recording() || x == 0 || y == 0 || z == 0)
        {
            return;
        }
        const PFN_vkCmdDrawMeshTasksEXT draw_tasks = m_device.cmd_draw_mesh_tasks();
        if (draw_tasks == nullptr)
        {
            LOG_ERR("draw_mesh_tasks: this device has no mesh shaders");
            return;
        }
        draw_tasks(m_cmd, x, y, z);
    }

    void vk_render_pass_encoder::draw_mesh_tasks_indirect(buffer indirect_buffer,
                                                          size_t offset,
                                                          uint32_t draw_count,
                                                          uint32_t stride)
    {
        if (!inline_recording() || draw_count == 0)
        {
            return;
        }
        const PFN_vkCmdDrawMeshTasksIndirectEXT draw_tasks = m_device.cmd_draw_mesh_tasks_indirect();
        auto* buf = m_device.lookup_buffer(indirect_buffer);
        if (draw_tasks == nullptr)
        {
            LOG_ERR("draw_mesh_tasks_indirect: this device has no mesh shaders");
            return;
        }
        if (buf == nullptr || buf->object == VK_NULL_HANDLE)
        {
            return;
        }
        m_device.ensure_host_region_current(*buf);
        const VkDeviceSize base = m_device.host_region_offset(*buf) + offset;
        if (draw_count > 1 && !m_device.features().multi_draw_indirect)
        {
            // As for indexed draws, a drawCount above one needs
            // multiDrawIndirect; the records are issued one at a time.
            for (uint32_t i = 0; i < draw_count; ++i)
            {
                draw_tasks(m_cmd, buf->object, base + static_cast<VkDeviceSize>(i) * stride, 1, stride);
            }
            return;
        }
        draw_tasks(m_cmd, buf->object, base, draw_count, stride);
    }

    void vk_render_pass_encoder::draw_mesh_tasks_indirect_count(buffer indirect_buffer,
                                                                size_t offset,
                                                                buffer count_buffer,
                                                                size_t count_offset,
                                                                uint32_t max_draw_count,
                                                                uint32_t stride)
    {
        if (!inline_recording() || max_draw_count == 0)
        {
            return;
        }
        const PFN_vkCmdDrawMeshTasksIndirectCountEXT draw_tasks = m_device.cmd_draw_mesh_tasks_indirect_count();
        if (!m_device.features().draw_indirect_count || draw_tasks == nullptr)
        {
            // Every record up to the maximum; the writer zeroes the
            // workgroup counts of the ones past the count.
            draw_mesh_tasks_indirect(indirect_buffer, offset, max_draw_count, stride);
            return;
        }
        auto* buf = m_device.lookup_buffer(indirect_buffer);
        auto* count = m_device.lookup_buffer(count_buffer);
        if (buf == nullptr || buf->object == VK_NULL_HANDLE || count == nullptr || count->object == VK_NULL_HANDLE)
        {
            return;
        }
        m_device.ensure_host_region_current(*buf);
        m_device.ensure_host_region_current(*count);
        draw_tasks(m_cmd,
                   buf->object,
                   m_device.host_region_offset(*buf) + offset,
                   count->object,
                   m_device.host_region_offset(*count) + count_offset,
                   max_draw_count,
                   stride);
    }

    void vk_render_pass_encoder::end()
    {
        if (!m_in_pass)
        {
            return;
        }
        m_in_pass = false;
        if (m_secondary)
        {
            // On the thread that recorded it; the primary executes it
            // afterwards. A buffer that failed to end is never executed.
            if (vk_check(vkEndCommandBuffer(m_cmd), "vkEndCommandBuffer (secondary)"))
            {
                m_ended = true;
            }
            return;
        }
        vkCmdEndRendering(m_cmd);
    }

    // -- vk_compute_pass_encoder -------------------------------------

    vk_compute_pass_encoder::vk_compute_pass_encoder(vk_device& device,
                                                     VkCommandBuffer cmd,
                                                     gpu::resource_state_tracker& states)
        : m_device{device}, m_cmd{cmd}, m_states{states}, m_active{cmd != VK_NULL_HANDLE}
    {
    }

    vk_compute_pass_encoder::~vk_compute_pass_encoder()
    {
        if (m_active)
        {
            end();
        }
    }

    void vk_compute_pass_encoder::set_pipeline(pipeline pipeline_handle)
    {
        if (!m_active)
        {
            return;
        }
        auto* pipe = m_device.lookup_pipeline(pipeline_handle);
        if (pipe == nullptr || !pipe->is_compute || pipe->compute_object == VK_NULL_HANDLE)
        {
            return;
        }
        m_current_pipeline_layout = pipe->layout;
        vkCmdBindPipeline(m_cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe->compute_object);
    }

    void vk_compute_pass_encoder::set_bind_group(uint32_t group,
                                                 bind_group bind_group_handle,
                                                 std::span<const uint32_t> dynamic_offsets)
    {
        if (!m_active || m_current_pipeline_layout == VK_NULL_HANDLE)
        {
            return;
        }
        auto* bg = m_device.lookup_bind_group(bind_group_handle);
        if (bg == nullptr || bg->set_count == 0)
        {
            report_missing_bind_group(m_reported_bind_groups, "vk_compute_pass_encoder", group, bind_group_handle);
            return;
        }
        if (!dynamic_offsets_match(
                m_reported_bind_groups, "vk_compute_pass_encoder", group, bind_group_handle, *bg, dynamic_offsets))
        {
            return;
        }
        // The descriptors declare storage images in the general layout
        // and sampled ones in the shader-read layout; the tracker moves
        // what the group binds there, ordered against its earlier uses
        // (a level an earlier dispatch wrote and this one samples), before
        // the dispatches that read the set.
        m_device.transition_compute_bindings(m_cmd, m_states, *bg);
        // This frame slot's set; see vk_render_pass_encoder::set_bind_group.
        m_device.prepare_bind_group(*bg);
        const VkDescriptorSet set = bg->descriptor_set(m_device.frame_slot());
        vkCmdBindDescriptorSets(m_cmd,
                                VK_PIPELINE_BIND_POINT_COMPUTE,
                                m_current_pipeline_layout,
                                group,
                                1,
                                &set,
                                static_cast<uint32_t>(dynamic_offsets.size()),
                                dynamic_offsets.data());
    }

    void vk_compute_pass_encoder::dispatch(uint32_t x, uint32_t y, uint32_t z)
    {
        if (m_active)
        {
            vkCmdDispatch(m_cmd, x, y, z);
        }
    }

    void vk_compute_pass_encoder::end()
    {
        // The storage images written here stay in the storage state
        // until their next use asks for another — a render pass that
        // samples them returns them to rest as it opens, and the end of
        // the command buffer at the latest.
        m_active = false;
    }
} // namespace rendering_engine::gpu::backend::vulkan
