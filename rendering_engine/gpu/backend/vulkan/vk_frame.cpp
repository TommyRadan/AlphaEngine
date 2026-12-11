// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file vk_frame.cpp
 * @brief @c vk_frame: the frame slots and their command pools, the
 *        queue submissions of the frame's work, the timeline semaphore
 *        that tracks them and the deferred destroys it gates.
 */

#include <rendering_engine/gpu/backend/vulkan/vk_frame.hpp>

#include <algorithm>
#include <array>
#include <optional>
#include <stdexcept>
#include <utility>

#include <core/log.hpp>
#include <rendering_engine/gpu/backend/vulkan/vk_check.hpp>
#include <rendering_engine/gpu/backend/vulkan/vk_logical_device.hpp>
#include <rendering_engine/gpu/backend/vulkan/vk_physical_device.hpp>
#include <rendering_engine/gpu/backend/vulkan/vk_transfer.hpp>
#include <rendering_engine/gpu/device.hpp>

namespace rendering_engine::gpu::backend::vulkan
{
    vk_frame::vk_frame(const vk_physical_device& physical_device,
                       vk_logical_device& device,
                       const vk_transfer& transfer)
        : m_physical_device{physical_device}, m_device{device}, m_transfer{transfer}
    {
    }

    void vk_frame::set_frames_in_flight(uint32_t frames_in_flight)
    {
        // The slot ring is sized once, at init: the command pools, sync
        // objects, swapchain depth images and every dynamic buffer's
        // regions follow it, so it cannot change while the device is
        // up. The settings layer already clamps the value to the range;
        // the clamp here guards any other caller.
        static_assert(gpu::max_frames_in_flight == k_max_frames_in_flight,
                      "the device interface's bound and the backend ring must agree");
        m_frames_in_flight = std::clamp<uint32_t>(frames_in_flight, 1, k_max_frames_in_flight);
        m_frame_slot = 0;
        m_in_frame = false;
        m_submit_serial = 0;
        m_completed_submit_serial = 0;
        m_slot_serial.fill(0);
    }

    void vk_frame::create_command_pools()
    {
        // A frame pool is reset whole, which is the cheaper operation
        // and needs no per-buffer flag. Transient: every buffer is
        // recorded once and reset.
        VkCommandPoolCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        info.queueFamilyIndex = m_physical_device.graphics_queue_family();
        info.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
        for (uint32_t slot = 0; slot < m_frames_in_flight; ++slot)
        {
            frame_command_slot& frame_slot = m_frame_command_slots[slot];
            if (!vk_check(vkCreateCommandPool(m_device.handle(), &info, nullptr, &frame_slot.pool),
                          "vkCreateCommandPool (frame)"))
            {
                frame_slot.pool = VK_NULL_HANDLE;
                throw std::runtime_error{"vkCreateCommandPool failed"};
            }
        }
        // The async compute queue's family needs pools of its own.
        const std::optional<queue_slot> async = m_physical_device.async_compute_queue();
        if (async.has_value() && async->family != m_physical_device.graphics_queue_family())
        {
            VkCommandPoolCreateInfo compute_info = info;
            compute_info.queueFamilyIndex = async->family;
            for (uint32_t slot = 0; slot < m_frames_in_flight; ++slot)
            {
                frame_command_slot& frame_slot = m_frame_command_slots[slot];
                if (!vk_check(vkCreateCommandPool(m_device.handle(), &compute_info, nullptr, &frame_slot.compute_pool),
                              "vkCreateCommandPool (compute)"))
                {
                    frame_slot.compute_pool = VK_NULL_HANDLE;
                    throw std::runtime_error{"vkCreateCommandPool failed"};
                }
            }
        }
    }

    void vk_frame::destroy_command_pools()
    {
        // Under vkDeviceWaitIdle (quit): destroying the pools frees
        // their command buffers.
        for (frame_command_slot& slot : m_frame_command_slots)
        {
            slot.buffers.clear();
            slot.next = 0;
            if (slot.pool != VK_NULL_HANDLE)
            {
                vkDestroyCommandPool(m_device.handle(), slot.pool, nullptr);
                slot.pool = VK_NULL_HANDLE;
            }
            for (frame_command_slot::lane& lane : slot.lanes)
            {
                if (lane.pool != VK_NULL_HANDLE)
                {
                    vkDestroyCommandPool(m_device.handle(), lane.pool, nullptr);
                }
            }
            slot.lanes.clear();
            slot.compute_buffers.clear();
            slot.compute_next = 0;
            if (slot.compute_pool != VK_NULL_HANDLE)
            {
                vkDestroyCommandPool(m_device.handle(), slot.compute_pool, nullptr);
                slot.compute_pool = VK_NULL_HANDLE;
            }
        }
    }

    void vk_frame::create_sync_objects()
    {
        VkSemaphoreCreateInfo si{};
        si.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        // The render-finished semaphores live with the swapchain (one per
        // image); the per-slot image-available semaphores and the
        // timeline are owned here.
        for (uint32_t slot = 0; slot < m_frames_in_flight; ++slot)
        {
            if (!vk_check(vkCreateSemaphore(m_device.handle(), &si, nullptr, &m_image_available[slot]),
                          "vkCreateSemaphore (image-available)") ||
                !vk_check(vkCreateSemaphore(m_device.handle(), &si, nullptr, &m_second_image_available[slot]),
                          "vkCreateSemaphore (second image-available)"))
            {
                throw std::runtime_error{"vk sync objects"};
            }
        }
        VkSemaphoreTypeCreateInfo type{};
        type.sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO;
        type.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
        type.initialValue = 0;
        VkSemaphoreCreateInfo ti{};
        ti.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        ti.pNext = &type;
        if (!vk_check(vkCreateSemaphore(m_device.handle(), &ti, nullptr, &m_timeline), "vkCreateSemaphore (timeline)"))
        {
            m_timeline = VK_NULL_HANDLE;
            throw std::runtime_error{"vk sync objects"};
        }
        if (!vk_check(vkCreateSemaphore(m_device.handle(), &ti, nullptr, &m_async_timeline),
                      "vkCreateSemaphore (async timeline)"))
        {
            m_async_timeline = VK_NULL_HANDLE;
            throw std::runtime_error{"vk sync objects"};
        }
        m_async_value = 0;
        m_async_waited = 0;
        m_slot_serial.fill(0);
        m_submit_serial = 0;
        m_completed_submit_serial = 0;
    }

    void vk_frame::destroy_sync_objects()
    {
        if (m_device.handle() == VK_NULL_HANDLE)
        {
            return;
        }
        for (uint32_t slot = 0; slot < k_max_frames_in_flight; ++slot)
        {
            for (std::array<VkSemaphore, k_max_frames_in_flight>* semaphores :
                 {&m_image_available, &m_second_image_available})
            {
                if ((*semaphores)[slot] != VK_NULL_HANDLE)
                {
                    vkDestroySemaphore(m_device.handle(), (*semaphores)[slot], nullptr);
                    (*semaphores)[slot] = VK_NULL_HANDLE;
                }
            }
        }
        if (m_timeline != VK_NULL_HANDLE)
        {
            vkDestroySemaphore(m_device.handle(), m_timeline, nullptr);
            m_timeline = VK_NULL_HANDLE;
        }
        if (m_async_timeline != VK_NULL_HANDLE)
        {
            vkDestroySemaphore(m_device.handle(), m_async_timeline, nullptr);
            m_async_timeline = VK_NULL_HANDLE;
        }
        m_slot_serial.fill(0);
    }

    void vk_frame::reset()
    {
        m_slot_serial.fill(0);
        m_submit_serial = 0;
        m_completed_submit_serial = 0;
        m_frame_slot = 0;
        m_frames_in_flight = 1;
        m_in_frame = false;
        m_held = VK_NULL_HANDLE;
        m_held_uses_image = false;
        m_image_wait_pending = false;
    }

    bool vk_frame::begin()
    {
        m_in_frame = true;
        m_held = VK_NULL_HANDLE;
        m_held_uses_image = false;
        m_image_wait_pending = false;
        m_second_image = false;
        // Block until the frame that last used this slot —
        // frames_in_flight frames ago — has finished executing. This
        // runs before the renderer records anything for the new frame,
        // so every host write that follows — this slot's regions of the
        // per-frame camera / light / shadow UBOs, instance re-uploads —
        // lands in memory the GPU is no longer reading. Waiting lazily
        // at the first swapchain pass instead, after every off-screen
        // pass had already written its UBOs, would race those host
        // writes against the GPU's reads.
        if (!wait_slot(m_frame_slot))
        {
            return false;
        }
        // Whatever else has completed by now retires with it, so the
        // deferred destroys of the other slot's frame need not wait for
        // that slot's next turn.
        uint64_t value = 0;
        if (m_timeline != VK_NULL_HANDLE &&
            m_device.check_queue_result(vkGetSemaphoreCounterValue(m_device.handle(), m_timeline, &value),
                                        "vkGetSemaphoreCounterValue"))
        {
            m_completed_submit_serial = std::max(m_completed_submit_serial, value);
        }
        return !m_device.device_lost();
    }

    void vk_frame::end()
    {
        if (m_frame_index < k_diagnostic_frames)
        {
            LOG_INF("Vulkan frame %u: passes(off=%u, swap=%u) draws(non_indexed=%u, indexed=%u) verts=%u idxs=%u",
                    m_frame_index,
                    m_frame_stats.passes_offscreen,
                    m_frame_stats.passes_swapchain,
                    m_frame_stats.draws,
                    m_frame_stats.draws_indexed,
                    m_frame_stats.vertices,
                    m_frame_stats.indices);
        }
        m_frame_stats = {};
        ++m_frame_index;
        // The next frame records into the next slot; its begin_frame
        // waits for the frame that last used that slot.
        m_frame_slot = (m_frame_slot + 1) % m_frames_in_flight;
        m_in_frame = false;
    }

    void vk_frame::abandon_frame() noexcept
    {
        m_in_frame = false;
        m_held = VK_NULL_HANDLE;
        m_held_uses_image = false;
        m_held_async_wait = 0;
        m_pending_async_wait = 0;
        m_image_wait_pending = false;
    }

    void vk_frame::note_image_acquired() noexcept
    {
        m_image_wait_pending = true;
    }

    bool vk_frame::queue_submit(
        VkCommandBuffer cmd, bool wait_image, VkSemaphore render_finished, uint64_t serial, uint64_t async_wait)
    {
        // The acquire's semaphore is waited where the image is first
        // written: the colour-attachment stage, which the barrier that
        // moves the image out of the presentation layout starts from.
        // Async compute work is waited before any command: what it wrote
        // may be read at any stage.
        std::array<VkSemaphoreSubmitInfoKHR, 2> waits{};
        uint32_t wait_count = 0;
        if (wait_image)
        {
            VkSemaphoreSubmitInfoKHR& wait = waits[wait_count++];
            wait.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO_KHR;
            wait.semaphore = image_available();
            wait.stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT_KHR;
        }
        if (async_wait != 0 && m_async_timeline != VK_NULL_HANDLE)
        {
            VkSemaphoreSubmitInfoKHR& wait = waits[wait_count++];
            wait.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO_KHR;
            wait.semaphore = m_async_timeline;
            wait.value = async_wait;
            wait.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT_KHR;
        }

        // Both signals cover everything the submission (and, in queue
        // order, every earlier one) executed.
        std::array<VkSemaphoreSubmitInfoKHR, 2> signals{};
        uint32_t signal_count = 0;
        if (render_finished != VK_NULL_HANDLE)
        {
            VkSemaphoreSubmitInfoKHR& signal = signals[signal_count++];
            signal.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO_KHR;
            signal.semaphore = render_finished;
            signal.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT_KHR;
        }
        if (serial != 0)
        {
            VkSemaphoreSubmitInfoKHR& signal = signals[signal_count++];
            signal.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO_KHR;
            signal.semaphore = m_timeline;
            signal.value = serial;
            signal.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT_KHR;
        }

        VkCommandBufferSubmitInfoKHR buffer{};
        buffer.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO_KHR;
        buffer.commandBuffer = cmd;

        VkSubmitInfo2KHR si{};
        si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2_KHR;
        si.waitSemaphoreInfoCount = wait_count;
        si.pWaitSemaphoreInfos = waits.data();
        si.commandBufferInfoCount = cmd != VK_NULL_HANDLE ? 1u : 0u;
        si.pCommandBufferInfos = &buffer;
        si.signalSemaphoreInfoCount = signal_count;
        si.pSignalSemaphoreInfos = signals.data();
        return m_device.check_queue_result(m_device.queue_submit2()(m_device.graphics_queue(), 1, &si, VK_NULL_HANDLE),
                                           "vkQueueSubmit2");
    }

    void vk_frame::submit(VkCommandBuffer cmd, bool uses_image)
    {
        if (!m_in_frame)
        {
            // Work submitted outside a frame bracket (the IBL prefilter
            // at start-up) runs on a serial of its own, which the
            // current slot's next begin waits for before its pool reset
            // and its deferred-destroy drain, so the command buffer is
            // not reused and nothing it references (the IBL scaffold is
            // destroyed right after its submit) is freed while it
            // executes.
            const uint64_t serial = m_submit_serial + 1;
            if (queue_submit(cmd, false, VK_NULL_HANDLE, serial, 0))
            {
                m_submit_serial = serial;
                m_slot_serial[m_frame_slot] = serial;
            }
            return;
        }
        submit_held();
        m_held = cmd;
        m_held_uses_image = uses_image;
        m_held_async_wait = m_pending_async_wait;
        m_pending_async_wait = 0;
    }

    void vk_frame::submit_held()
    {
        if (!m_in_frame || m_held == VK_NULL_HANDLE)
        {
            return;
        }
        // Not the frame's last command buffer any more: queued with no
        // signal. When it is the frame's first to render into the
        // acquired image, it waits the image's semaphore.
        const bool wait_image = m_held_uses_image && m_image_wait_pending;
        const uint64_t async_wait = m_held_async_wait;
        if (queue_submit(m_held, wait_image, VK_NULL_HANDLE, 0, async_wait))
        {
            m_image_wait_pending = m_image_wait_pending && !wait_image;
            m_async_waited = std::max(m_async_waited, async_wait);
        }
        m_held = VK_NULL_HANDLE;
        m_held_uses_image = false;
        m_held_async_wait = 0;
    }

    bool vk_frame::end_frame_submissions(VkSemaphore render_finished)
    {
        if (!m_in_frame)
        {
            return false;
        }
        // The frame's serial: what its deferred destroys were stamped
        // with (see enqueue_destroy) and what the slot's next begin
        // waits for. A frame that recorded nothing still signals it, so
        // its destroys retire on time; an image it acquired and never
        // drew to is waited for here, leaving the semaphore unsignalled
        // for the next acquire, and not presented.
        const VkCommandBuffer cmd = m_held;
        const bool uses_image = m_held_uses_image;
        // The frame's serial covers its async work: the last submission
        // waits every async value nothing has waited yet.
        const uint64_t async_wait =
            std::max({m_held_async_wait, m_pending_async_wait, m_async_value > m_async_waited ? m_async_value : 0});
        m_held = VK_NULL_HANDLE;
        m_held_uses_image = false;
        m_held_async_wait = 0;
        m_pending_async_wait = 0;
        if (m_device.device_lost())
        {
            return false;
        }
        const bool wait_image = m_image_wait_pending;
        const bool present = render_finished != VK_NULL_HANDLE && (uses_image || !wait_image);
        const uint64_t serial = m_submit_serial + 1;
        if (!queue_submit(cmd, wait_image, present ? render_finished : VK_NULL_HANDLE, serial, async_wait))
        {
            // Nothing signals the render-finished semaphore or the
            // serial now: the slot keeps waiting for nothing newer, and
            // the image is not presented (the present would wait
            // forever).
            return false;
        }
        m_image_wait_pending = false;
        m_async_waited = std::max(m_async_waited, async_wait);
        m_submit_serial = serial;
        m_slot_serial[m_frame_slot] = serial;
        return present;
    }

    bool vk_frame::intermediate_submissions(VkSemaphore render_finished)
    {
        if (!m_in_frame || m_second_image || m_device.device_lost())
        {
            return false;
        }
        // As the frame's last submission does, but with no serial: the
        // frame's own last submission signals it, after this one in queue
        // order, so the slot's next wait covers this image too.
        const VkCommandBuffer cmd = m_held;
        const bool uses_image = m_held_uses_image;
        const uint64_t async_wait = m_held_async_wait;
        m_held = VK_NULL_HANDLE;
        m_held_uses_image = false;
        m_held_async_wait = 0;
        const bool wait_image = m_image_wait_pending;
        const bool present = render_finished != VK_NULL_HANDLE && (uses_image || !wait_image);
        const bool submitted = queue_submit(cmd, wait_image, present ? render_finished : VK_NULL_HANDLE, 0, async_wait);
        if (submitted)
        {
            m_async_waited = std::max(m_async_waited, async_wait);
        }
        // The frame's next acquire signals the slot's other semaphore:
        // this one's wait may still be pending on the queue.
        m_image_wait_pending = false;
        m_second_image = true;
        return submitted && present;
    }

    VkCommandBuffer vk_frame::acquire_compute_command_buffer()
    {
        frame_command_slot& slot = m_frame_command_slots[m_frame_slot];
        if (slot.compute_pool == VK_NULL_HANDLE)
        {
            return acquire_frame_command_buffer();
        }
        if (m_device.device_lost())
        {
            return VK_NULL_HANDLE;
        }
        if (slot.compute_next < slot.compute_buffers.size())
        {
            return slot.compute_buffers[slot.compute_next++];
        }
        VkCommandBufferAllocateInfo ai{};
        ai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        ai.commandPool = slot.compute_pool;
        ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ai.commandBufferCount = 1;
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        if (!vk_check(vkAllocateCommandBuffers(m_device.handle(), &ai, &cmd), "vkAllocateCommandBuffers (compute)"))
        {
            return VK_NULL_HANDLE;
        }
        slot.compute_buffers.push_back(cmd);
        ++slot.compute_next;
        return cmd;
    }

    uint64_t vk_frame::submit_async(VkCommandBuffer cmd)
    {
        if (!m_in_frame || cmd == VK_NULL_HANDLE || m_async_timeline == VK_NULL_HANDLE || m_device.device_lost())
        {
            return 0;
        }
        // After every submission of the previous frames: their serial is
        // signalled by their last submission. The current frame's own
        // earlier work is not waited for; a graphics producer of what the
        // async work reads would have to be submitted and signalled first.
        VkSemaphoreSubmitInfoKHR wait{};
        wait.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO_KHR;
        wait.semaphore = m_timeline;
        wait.value = m_submit_serial;
        wait.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT_KHR;

        const uint64_t value = m_async_value + 1;
        VkSemaphoreSubmitInfoKHR signal{};
        signal.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO_KHR;
        signal.semaphore = m_async_timeline;
        signal.value = value;
        signal.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT_KHR;

        VkCommandBufferSubmitInfoKHR buffer{};
        buffer.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO_KHR;
        buffer.commandBuffer = cmd;

        VkSubmitInfo2KHR si{};
        si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2_KHR;
        si.waitSemaphoreInfoCount = m_submit_serial != 0 ? 1u : 0u;
        si.pWaitSemaphoreInfos = &wait;
        si.commandBufferInfoCount = 1;
        si.pCommandBufferInfos = &buffer;
        si.signalSemaphoreInfoCount = 1;
        si.pSignalSemaphoreInfos = &signal;
        if (!m_device.check_queue_result(m_device.queue_submit2()(m_device.compute_queue(), 1, &si, VK_NULL_HANDLE),
                                         "vkQueueSubmit2 (async compute)"))
        {
            return 0;
        }
        m_async_value = value;
        return value;
    }

    void vk_frame::wait_async(uint64_t value) noexcept
    {
        m_pending_async_wait = std::max(m_pending_async_wait, value);
    }

    bool vk_frame::wait_slot(uint32_t slot)
    {
        if (slot >= k_max_frames_in_flight)
        {
            return true;
        }
        const uint64_t serial = m_slot_serial[slot];
        if (serial == 0 || serial <= m_completed_submit_serial || m_timeline == VK_NULL_HANDLE)
        {
            return true;
        }
        VkSemaphoreWaitInfo wi{};
        wi.sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO;
        wi.semaphoreCount = 1;
        wi.pSemaphores = &m_timeline;
        wi.pValues = &serial;
        if (!m_device.check_queue_result(vkWaitSemaphores(m_device.handle(), &wi, UINT64_MAX), "vkWaitSemaphores"))
        {
            return false;
        }
        // The queue completes submissions in order, so this one
        // retiring proves every earlier one retired too.
        m_completed_submit_serial = std::max(m_completed_submit_serial, serial);
        return true;
    }

    void vk_frame::note_device_idle()
    {
        m_completed_submit_serial = std::max(m_completed_submit_serial, m_submit_serial);
    }

    void vk_frame::note_device_drained()
    {
        note_device_idle();
        if (m_held == VK_NULL_HANDLE)
        {
            m_completed_submit_serial = UINT64_MAX;
        }
    }

    void vk_frame::wait_slot_before_host_write()
    {
        if (!m_in_frame)
        {
            // Between frames the current slot's region still belongs to
            // the frame that last recorded into the slot until it
            // completes — the wait begin_frame would do next, brought
            // forward.
            wait_slot(m_frame_slot);
        }
    }

    void vk_frame::reset_frame_command_pool()
    {
        frame_command_slot& slot = m_frame_command_slots[m_frame_slot];
        if (slot.pool != VK_NULL_HANDLE)
        {
            vk_check(vkResetCommandPool(m_device.handle(), slot.pool, 0), "vkResetCommandPool (frame)");
        }
        slot.next = 0;
        // The frame's async work was waited by its last submission, so
        // the same wait proved the compute buffers complete too.
        if (slot.compute_pool != VK_NULL_HANDLE)
        {
            vk_check(vkResetCommandPool(m_device.handle(), slot.compute_pool, 0), "vkResetCommandPool (compute)");
        }
        slot.compute_next = 0;
        // The secondaries of this slot's frame were executed by its
        // primary, so the same wait proved them complete.
        for (frame_command_slot::lane& lane : slot.lanes)
        {
            if (lane.pool != VK_NULL_HANDLE)
            {
                vk_check(vkResetCommandPool(m_device.handle(), lane.pool, 0), "vkResetCommandPool (lane)");
            }
            lane.next = 0;
        }
    }

    VkCommandBuffer vk_frame::acquire_secondary_command_buffer(uint32_t lane_index)
    {
        if (m_device.device_lost() || m_device.handle() == VK_NULL_HANDLE)
        {
            return VK_NULL_HANDLE;
        }
        frame_command_slot& slot = m_frame_command_slots[m_frame_slot];
        // Lanes are appended as a wider fork asks for them; a pool that
        // failed to create leaves its lane empty and every later request
        // for it retries.
        if (lane_index >= slot.lanes.size())
        {
            slot.lanes.resize(static_cast<size_t>(lane_index) + 1);
        }
        frame_command_slot::lane& lane = slot.lanes[lane_index];
        if (lane.pool == VK_NULL_HANDLE)
        {
            // Transient and reset whole, like the frame's primary pool.
            VkCommandPoolCreateInfo info{};
            info.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
            info.queueFamilyIndex = m_physical_device.graphics_queue_family();
            info.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
            if (!vk_check(vkCreateCommandPool(m_device.handle(), &info, nullptr, &lane.pool),
                          "vkCreateCommandPool (lane)"))
            {
                lane.pool = VK_NULL_HANDLE;
                return VK_NULL_HANDLE;
            }
        }
        if (lane.next < lane.buffers.size())
        {
            return lane.buffers[lane.next++];
        }
        VkCommandBufferAllocateInfo ai{};
        ai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        ai.commandPool = lane.pool;
        ai.level = VK_COMMAND_BUFFER_LEVEL_SECONDARY;
        ai.commandBufferCount = 1;
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        if (!vk_check(vkAllocateCommandBuffers(m_device.handle(), &ai, &cmd), "vkAllocateCommandBuffers (lane)"))
        {
            return VK_NULL_HANDLE;
        }
        lane.buffers.push_back(cmd);
        ++lane.next;
        return cmd;
    }

    VkCommandBuffer vk_frame::acquire_frame_command_buffer()
    {
        if (m_device.device_lost())
        {
            return VK_NULL_HANDLE;
        }
        frame_command_slot& slot = m_frame_command_slots[m_frame_slot];
        if (slot.pool == VK_NULL_HANDLE)
        {
            return VK_NULL_HANDLE;
        }
        if (slot.next < slot.buffers.size())
        {
            return slot.buffers[slot.next++];
        }
        // The slot has handed out every buffer it owns since the last
        // reset (one per frame in the steady state, more only when
        // several encoders are recorded between two frames); grow it.
        VkCommandBufferAllocateInfo ai{};
        ai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        ai.commandPool = slot.pool;
        ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ai.commandBufferCount = 1;
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        if (!vk_check(vkAllocateCommandBuffers(m_device.handle(), &ai, &cmd), "vkAllocateCommandBuffers (frame)"))
        {
            return VK_NULL_HANDLE;
        }
        slot.buffers.push_back(cmd);
        ++slot.next;
        return cmd;
    }

    void vk_frame::enqueue_destroy(std::function<void()> fn)
    {
        if (fn)
        {
            // Inside a frame the frame's own submission, still to come,
            // may reference the resource; between frames only the
            // submissions already queued can. The newest batch — open,
            // or submitted and maybe still executing — is the last one
            // that can hold a copy into the resource; a batch begun
            // later never sees its handle.
            const uint64_t submit_serial = m_in_frame ? m_submit_serial + 1 : m_submit_serial;
            m_pending_destroys.push_back({submit_serial, m_transfer.newest_transfer_batch_id(), std::move(fn)});
        }
    }

    void vk_frame::drain_pending_destroys()
    {
        // Move out first so a destroy callback that itself enqueues
        // is captured into the next drain rather than running here.
        // An entry whose submission or transfer batch has not retired
        // yet goes back in the queue for a later drain.
        std::vector<pending_destroy> drain;
        drain.swap(m_pending_destroys);
        for (pending_destroy& entry : drain)
        {
            if (entry.submit_serial > m_completed_submit_serial ||
                m_transfer.transfer_batch_live_up_to(entry.transfer_batch_id))
            {
                m_pending_destroys.push_back(std::move(entry));
                continue;
            }
            entry.fn();
        }
    }

    void vk_frame::note_render_pass_opened(bool is_swapchain, bool use_depth)
    {
        if (is_swapchain)
        {
            ++m_frame_stats.passes_swapchain;
        }
        else
        {
            ++m_frame_stats.passes_offscreen;
        }
        (void)use_depth;
    }

    void vk_frame::note_draw(uint32_t vertex_count)
    {
        ++m_frame_stats.draws;
        m_frame_stats.vertices += vertex_count;
    }

    void vk_frame::note_draw_indexed(uint32_t index_count)
    {
        ++m_frame_stats.draws_indexed;
        m_frame_stats.indices += index_count;
    }

    void vk_frame::note_draws(uint32_t draws, uint32_t vertices, uint32_t draws_indexed, uint32_t indices)
    {
        m_frame_stats.draws += draws;
        m_frame_stats.vertices += vertices;
        m_frame_stats.draws_indexed += draws_indexed;
        m_frame_stats.indices += indices;
    }

    uint32_t vk_frame::frames_in_flight() const noexcept
    {
        return m_frames_in_flight;
    }
    uint32_t vk_frame::frame_slot() const noexcept
    {
        return m_frame_slot;
    }
    VkSemaphore vk_frame::image_available() const noexcept
    {
        return m_second_image ? m_second_image_available[m_frame_slot] : m_image_available[m_frame_slot];
    }
} // namespace rendering_engine::gpu::backend::vulkan
