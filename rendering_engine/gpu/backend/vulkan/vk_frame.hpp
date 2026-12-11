// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file vk_frame.hpp
 * @brief The frames in flight: the per-slot command pools and
 *        image-available semaphores, the queue submissions of a frame,
 *        the timeline semaphore that tracks their progress, and the
 *        deferred-destroy queue gated on it.
 *
 * The backend keeps up to k_max_frames_in_flight frames in flight
 * (rendering_engine::graphics_settings::frames_in_flight, 2 by
 * default): each frame records into its own slot — an image-available
 * semaphore and a command pool (the swapchain keeps a depth image per
 * slot too) — and the frame boundary waits only for the frame that last
 * used the slot, so the CPU records frame N+1 while the GPU draws frame
 * N.
 *
 * GPU progress is one timeline semaphore: every frame signals it once,
 * with the next submission serial, from its last queue submission, and
 * a slot remembers the serial of the frame that last used it. A frame
 * may be submitted as several command buffers: each one is held until
 * the next arrives or the frame ends, so the frame's last submission is
 * known when it is made. The first submission whose command buffer
 * renders into the acquired swapchain image waits the slot's
 * image-available semaphore, and the last one signals the image's
 * render-finished semaphore and the timeline.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

#include <vulkan/vulkan.h>

#include <rendering_engine/gpu/backend/vulkan/vk_resources.hpp>

namespace rendering_engine::gpu::backend::vulkan
{
    class vk_logical_device;
    class vk_physical_device;
    class vk_transfer;

    class vk_frame
    {
    public:
        vk_frame(const vk_physical_device& physical_device, vk_logical_device& device, const vk_transfer& transfer);

        // Size the slot ring, once, at init: the command pools, sync
        // objects, swapchain depth images and every dynamic buffer's
        // regions follow it, so it cannot change while the device is
        // up. @p frames_in_flight is clamped to k_max_frames_in_flight.
        void set_frames_in_flight(uint32_t frames_in_flight);
        // The per-slot pools the frame encoders draw on. Throws when a
        // pool cannot be created.
        void create_command_pools();
        // Destroy the slot pools and every lane's pool, which frees
        // their command buffers (quit, under vkDeviceWaitIdle).
        void destroy_command_pools();
        // The per-slot image-available semaphores and the timeline
        // semaphore. Throws when one cannot be created.
        void create_sync_objects();
        void destroy_sync_objects();
        // Forget the ring and the serials (quit, for the next init).
        void reset();

        // The slot ring: the count set_frames_in_flight settled on, and
        // the current frame's slot, which advances at end.
        uint32_t frames_in_flight() const noexcept;
        uint32_t frame_slot() const noexcept;
        // The semaphore the current slot's acquire signals and its
        // submission waits.
        VkSemaphore image_available() const noexcept;

        // Enter the frame and wait for the frame that last recorded into
        // its slot, frames_in_flight frames ago, to complete. Returns
        // false when the wait failed (the device is then lost).
        bool begin();
        // Log the frame's draw counters (for the first few frames),
        // clear them, and advance to the next slot.
        void end();
        // Leave the frame without ending it (quit): whatever it
        // recorded, the held command buffer included, will never be
        // submitted.
        void abandon_frame() noexcept;

        // The swapchain acquired an image for this frame, signalling the
        // slot's image-available semaphore: the first submission that
        // renders into it waits the semaphore.
        void note_image_acquired() noexcept;

        // Queue @p cmd, a recorded command buffer; @p uses_image when it
        // renders into the acquired swapchain image. Inside a frame the
        // buffer is held and the one held before it is submitted, so the
        // frame's last buffer is submitted by end_frame_submissions.
        // Outside a frame (the IBL prefilter at start-up) it is
        // submitted at once, signalling the timeline with a serial of
        // its own that the current slot's next begin waits for.
        void submit(VkCommandBuffer cmd, bool uses_image);
        // Queue the frame's held command buffer, if any, as not the
        // frame's last. vk_device::submit calls it before it flushes the
        // transfer batch, so the uploads recorded since the held buffer
        // was submitted land after it in queue order, as they would had
        // it been queued at once.
        void submit_held();
        // Submit the frame's held command buffer, signalling the
        // timeline with the frame's serial and, when @p render_finished
        // is not null, that semaphore (the acquired image's). A frame
        // that acquired an image but submitted nothing that waited for
        // it waits it here, so the semaphore is never left signalled.
        // Returns true when @p render_finished was signalled; the image
        // may then be presented.
        bool end_frame_submissions(VkSemaphore render_finished);
        // Submit the frame's held command buffer, if any, as the last to
        // draw the image a present inside the frame shows, signalling
        // @p render_finished (that image's) but not the timeline, which the
        // frame's last submission signals. The frame's next acquire then
        // signals the slot's second image-available semaphore. Once a
        // frame; returns true when @p render_finished was signalled.
        bool intermediate_submissions(VkSemaphore render_finished);
        // Whether a command buffer submitted, or held to be, renders into
        // the image acquired this frame: the first one to waited its
        // semaphore, or the held one renders into it.
        bool image_submitted() const noexcept
        {
            return !m_image_wait_pending || m_held_uses_image;
        }

        // A command buffer for the async compute queue, from the current
        // slot's compute pool when that queue's family is not the
        // graphics family's, otherwise from the frame pool.
        VkCommandBuffer acquire_compute_command_buffer();
        // Submit @p cmd to the async compute queue at once, after the
        // previous frame's submissions (it waits their serial on the
        // timeline, so it never overtakes a frame still using what it
        // writes), signalling the async timeline with the value it
        // returns, or 0 when the submission failed. Inside a frame only.
        uint64_t submit_async(VkCommandBuffer cmd);
        // Make the frame's next graphics submission wait the async
        // timeline for @p value before any of its commands. The frame's
        // last submission waits every async value no submission has
        // waited yet, so a frame's serial covers its async work too.
        void wait_async(uint64_t value) noexcept;

        // Wait for the submission that last used @p slot to complete,
        // and mark it (and every earlier one) retired for the deferred
        // destroys. Returns false when the wait failed (the device is
        // then lost).
        bool wait_slot(uint32_t slot);
        // After vkDeviceWaitIdle: every submission has retired.
        void note_device_idle();
        // After vkDeviceWaitIdle with nothing left to submit (quit, a
        // flush of the deferred destroys): every submission counts as
        // retired, even one stamped but never made — unless a command
        // buffer of the current frame is still held, which may
        // reference what the frame destroyed.
        void note_device_drained();
        // Before the host writes a multi-buffered region outside a
        // frame: the frame that last used the current slot may still
        // read it, so it is waited for.
        void wait_slot_before_host_write();
        // vkResetCommandPool on the current frame's pool, after the
        // slot's wait proved every buffer from it complete, and rewind
        // its hand-out cursor.
        void reset_frame_command_pool();

        // A primary command buffer for a command encoder, from the
        // current frame's pool. Buffers are handed out in order and
        // reclaimed together when begin_frame resets the pool after the
        // slot's wait, so nothing is allocated or freed per frame in the
        // steady state. Returns VK_NULL_HANDLE when the device is lost
        // or the allocation failed (logged).
        VkCommandBuffer acquire_frame_command_buffer();

        // A secondary command buffer for a parallel render pass's chunk,
        // from recording lane @p lane's pool of the current frame slot
        // (the pool and the lane itself are created on first use). Like
        // the primary buffers, lanes hand their buffers out in order and
        // take them all back with the pool reset at the slot's next
        // begin_frame. Main thread only, before the fork: the lane's
        // pool is then the recording thread's alone until the join.
        // Returns VK_NULL_HANDLE when the device is lost or the pool or
        // buffer could not be created (logged).
        VkCommandBuffer acquire_secondary_command_buffer(uint32_t lane);

        // Destroy callbacks queued from vk_device's @c destroy()
        // overloads. Freeing a buffer or descriptor set while a command
        // buffer that references it is executing, or still being
        // recorded, is invalid (VUID-vkDestroyBuffer-buffer-00922 /
        // VUID-vkFreeDescriptorSets-pDescriptorSets-00309) — the
        // engine's buffer / bind-group churn would otherwise
        // trigger streams of it — and with several frames in flight
        // the previous frame's command buffer is still running when a
        // resource is destroyed. Each
        // @c destroy() pushes a closure here stamped with the serial of
        // the last queue submission that can reference the resource:
        // inside a frame that is the frame's own, still to come;
        // outside a frame the most recent one, since nothing is being
        // recorded. Every frame signals the timeline semaphore with its
        // serial, and a wait for a serial marks it — and every earlier
        // one, which the queue completed first — retired.
        // @c drain_pending_destroys runs the entries whose serial has
        // retired, and only at points where no open command buffer can
        // reference them: in vk_device::begin_frame, after the slot's
        // wait and before the renderer records anything (so a
        // bind group a material rebuilds mid-frame is never freed while
        // the open command buffer already references it); under
        // vkDeviceWaitIdle in vk_device::quit; and under
        // vk_device::flush_pending_destroys for a caller with the same
        // problem outside this queue (the ImGui Vulkan backend's own
        // descriptor sets — see vk_overlay_renderer.cpp). A transfer
        // batch may reference the resource as well — a copy into a
        // buffer or image destroyed before the batch ran — so each entry
        // also records the newest batch id at enqueue time and runs only
        // once every batch up to that id has retired.
        void enqueue_destroy(std::function<void()> fn);
        void drain_pending_destroys();

        // Per-frame draw counters surfaced as a one-shot log for the
        // first few frames so a missing draw call is visible without
        // attaching RenderDoc. Cleared in end_frame. Main thread only:
        // a secondary encoder tallies its own draws and the primary
        // merges them through note_draws when it executes the secondary.
        void note_render_pass_opened(bool is_swapchain, bool use_depth);
        void note_draw(uint32_t vertex_count);
        void note_draw_indexed(uint32_t index_count);
        void note_draws(uint32_t draws, uint32_t vertices, uint32_t draws_indexed, uint32_t indices);

    private:
        const vk_physical_device& m_physical_device;
        vk_logical_device& m_device;
        const vk_transfer& m_transfer;

        // Frame command buffers. Each slot is a command pool plus the
        // primary buffers allocated from it so far, handed out in order
        // by acquire_frame_command_buffer and reclaimed together by a
        // pool reset at begin_frame once the slot's wait has proved
        // them complete. m_frames_in_flight slots are in use;
        // m_frame_slot is the current frame's and advances at
        // end_frame.
        struct frame_command_slot
        {
            VkCommandPool pool{VK_NULL_HANDLE};
            std::vector<VkCommandBuffer> buffers;
            size_t next{0};

            // The secondary buffers of a parallel render pass, one pool
            // per recording lane (see acquire_secondary_command_buffer)
            // so the thread recording a lane's chunk never shares a pool
            // with another; handed out and reset exactly like the
            // primary buffers above. Lanes are appended on first use and
            // kept until quit.
            struct lane
            {
                VkCommandPool pool{VK_NULL_HANDLE};
                std::vector<VkCommandBuffer> buffers;
                size_t next{0};
            };
            std::vector<lane> lanes;

            // The async compute queue's buffers, when that queue's family
            // differs from the graphics family's; reset with the frame
            // pool.
            VkCommandPool compute_pool{VK_NULL_HANDLE};
            std::vector<VkCommandBuffer> compute_buffers;
            size_t compute_next{0};
        };
        std::array<frame_command_slot, k_max_frames_in_flight> m_frame_command_slots{};

        uint32_t m_frames_in_flight{1};
        uint32_t m_frame_slot{0};
        // Between begin_frame and end_frame. Decides which submission a
        // deferred destroy waits for and whether a host write to a
        // multi-buffered region must wait for the slot itself.
        bool m_in_frame{false};

        // One queue submission: @p cmd (none for a submission that only
        // waits and signals), waiting the slot's image-available
        // semaphore when @p wait_image, signalling @p render_finished
        // when not null and the timeline with @p serial when not 0.
        bool queue_submit(
            VkCommandBuffer cmd, bool wait_image, VkSemaphore render_finished, uint64_t serial, uint64_t async_wait);

        // Per frame slot: the semaphore its acquire signals and the
        // frame's first submission into the image waits, and the serial
        // of the last submission that used the slot (0 for none), which
        // begin_frame waits for on the timeline before the frame records
        // anything. A serial is recorded only for a submission that
        // succeeded, so a failed vkQueueSubmit2 (nothing will ever
        // signal its value) does not leave a begin_frame waiting
        // forever.
        std::array<VkSemaphore, k_max_frames_in_flight> m_image_available{};
        // The semaphore of the frame's second acquire, after a present
        // inside the frame (intermediate_submissions).
        std::array<VkSemaphore, k_max_frames_in_flight> m_second_image_available{};
        std::array<uint64_t, k_max_frames_in_flight> m_slot_serial{};
        // Signalled by every frame, and every submission outside one,
        // with the next submission serial; the semaphore every wait for
        // GPU progress waits on.
        VkSemaphore m_timeline{VK_NULL_HANDLE};
        // The highest serial signalled so far, and the highest a wait
        // (or an idle wait) has proved complete; see enqueue_destroy.
        uint64_t m_submit_serial{0};
        uint64_t m_completed_submit_serial{0};

        // The frame's latest command buffer, held until the next one
        // arrives or the frame ends (see submit), and whether it renders
        // into the acquired image.
        VkCommandBuffer m_held{VK_NULL_HANDLE};
        bool m_held_uses_image{false};
        // The async value the held buffer waits (0 for none), the value
        // the next graphics submission waits, and the newest async value
        // signalled so far and the newest one a graphics submission has
        // waited.
        uint64_t m_held_async_wait{0};
        uint64_t m_pending_async_wait{0};
        uint64_t m_async_value{0};
        uint64_t m_async_waited{0};
        // Signalled by every async compute submission (submit_async).
        VkSemaphore m_async_timeline{VK_NULL_HANDLE};
        // An image was acquired this frame and no submission has waited
        // its image-available semaphore yet.
        bool m_image_wait_pending{false};
        // The frame is past a present inside it: its acquire signals the
        // slot's second image-available semaphore.
        bool m_second_image{false};

        // See enqueue_destroy: the closure, the frame submission it
        // waits for, and the newest transfer batch id at the time it
        // was queued (0 when none had begun).
        struct pending_destroy
        {
            uint64_t submit_serial{0};
            uint64_t transfer_batch_id{0};
            std::function<void()> fn;
        };
        std::vector<pending_destroy> m_pending_destroys;

        // Frame-level diagnostic counters. Logged at end_frame() for
        // @c k_diagnostic_frames frames after init so the user can
        // see whether scene_pass actually issued the cube draw.
        struct frame_stats
        {
            uint32_t passes_offscreen{0};
            uint32_t passes_swapchain{0};
            uint32_t draws{0};
            uint32_t draws_indexed{0};
            uint32_t vertices{0};
            uint32_t indices{0};
        };
        frame_stats m_frame_stats{};
        uint32_t m_frame_index{0};
        static constexpr uint32_t k_diagnostic_frames = 3;
    };
} // namespace rendering_engine::gpu::backend::vulkan
