// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file d3d12_frame.hpp
 * @brief @c d3d12_frame: frames in flight on the direct queue, the
 *        command lists and allocators they record into, and the deferred
 *        release of objects the GPU may still use.
 *
 * Internal to the backend. One fence tracks the queue: every frame ends
 * by signalling it with the next value, which the frame's slot keeps,
 * and @ref d3d12_frame::begin waits until the value the slot kept last
 * time has completed before anything of the new frame is recorded, the
 * same two-frames-in-flight model the Vulkan backend's timeline
 * semaphore gives. Each slot owns the command allocators its frame's
 * lists recorded into and resets them there; the lists themselves are
 * shared, since a closed and executed list may be reset onto another
 * allocator at once. An object released while frames are in flight is
 * held until the GPU can no longer use it, by @ref deferred_releases:
 * until the fence passes the execution of every list that was recording
 * when it was released, or the next signal when none was.
 */

#pragma once

#include <cstdint>
#include <functional>
#include <span>
#include <unordered_map>
#include <vector>

#include <rendering_engine/gpu/backend/d3d12/d3d12_common.hpp>
#include <rendering_engine/gpu/backend/d3d12/d3d12_deferred_releases.hpp>

namespace rendering_engine::gpu::backend::d3d12
{
    class d3d12_frame
    {
    public:
        d3d12_frame() = default;
        d3d12_frame(const d3d12_frame&) = delete;
        d3d12_frame& operator=(const d3d12_frame&) = delete;
        ~d3d12_frame();

        /** @brief Creates the fence and the slots' bookkeeping for @p frames_in_flight frames. */
        bool create(ID3D12Device* device, ID3D12CommandQueue* queue, uint32_t frames_in_flight);

        /** @brief Waits for the queue to drain and releases everything. */
        void destroy();

        uint32_t frames_in_flight() const noexcept
        {
            return static_cast<uint32_t>(m_slots.size());
        }

        uint32_t frame_slot() const noexcept
        {
            return m_slot;
        }

        /**
         * @brief Waits for the frame that last recorded in the current slot,
         *        then resets its allocators and releases what it held.
         * @return false when the wait failed (the device was removed).
         */
        bool begin();

        /** @brief Signals the fence for the frame recorded in the current slot and moves to the next slot. */
        void end();

        /**
         * @brief An open command list on a fresh allocator of the current
         *        slot; hand it back through @ref execute, or @ref discard.
         */
        ID3D12GraphicsCommandList* open_list();

        /** @brief Closes @p list and executes it on the queue. @return false when it could not be closed. */
        bool execute(ID3D12GraphicsCommandList* list);

        /**
         * @brief Closes @p lists and executes them on the queue, in order, in
         *        one submission. @return false when one could not be closed;
         *        none is executed then.
         */
        bool execute(std::span<ID3D12GraphicsCommandList* const> lists);

        /** @brief Closes @p list without executing it and returns it to the pool. */
        void discard(ID3D12GraphicsCommandList* list);

        /** @brief Signals the fence and waits until the queue has done everything submitted so far. */
        bool wait_idle();

        /**
         * @brief Holds @p object until the GPU can no longer be using it: until
         *        every list recording now has been executed and the fence has
         *        passed that execution, or the next signal when none records.
         */
        void defer_release(com_ptr<IUnknown> object);

        /** @brief Runs @p release once the GPU can no longer be using what it frees, as @ref defer_release holds. */
        void defer(std::function<void()> release);

        /**
         * @brief The fence value the next signal carries: work recorded
         *        now has finished once the fence reaches it.
         */
        uint64_t next_fence_value() const noexcept
        {
            return m_next_value;
        }

        /** @brief The last fence value the GPU has reached. */
        uint64_t completed_fence_value() const noexcept;

        /**
         * @brief The fence value of the last execution of the frame that last
         *        recorded into @p slot (0 when none has): once the GPU reaches
         *        it, nothing that frame recorded runs any more.
         */
        uint64_t slot_fence_value(uint32_t slot) const noexcept
        {
            return slot < m_slots.size() ? m_slots[slot].fence_value : 0;
        }

        /** @brief Signals the fence now and returns the value, for work outside a frame. */
        uint64_t signal();

        /**
         * @brief Waits for the frame that last recorded in the current slot,
         *        so the host may write what that frame read; begin waits for
         *        it as well, this is for a write before the frame begins.
         */
        bool wait_current_slot()
        {
            return m_slots.empty() || wait_for(m_slots[m_slot].fence_value);
        }

        /** @brief Waits until the fence reaches @p value. @return false when the device was removed. */
        bool wait(uint64_t value)
        {
            return wait_for(value);
        }

        /** @brief Whether a wait failed because the device was removed. */
        bool failed() const noexcept
        {
            return m_failed;
        }

        /**
         * @brief Lets go of the queue, which a removed device releases before
         *        the frame: nothing is executed, signalled or waited for after
         *        this, and @ref destroy releases what the frame holds without
         *        waiting.
         */
        void abandon_queue() noexcept
        {
            m_queue = nullptr;
            m_failed = true;
        }

    private:
        // Returns @p list to the pool once it closed; one whose Close failed
        // stays recording, cannot be reset, and is released instead.
        void recycle(ID3D12GraphicsCommandList* list, bool closed);

        struct slot
        {
            uint64_t fence_value{0};
            std::vector<com_ptr<ID3D12CommandAllocator>> allocators;
            uint32_t allocators_used{0};
        };

        bool wait_for(uint64_t value);
        void release_completed();

        ID3D12Device* m_device{nullptr};
        ID3D12CommandQueue* m_queue{nullptr};
        com_ptr<ID3D12Fence> m_fence;
        HANDLE m_event{nullptr};
        uint64_t m_next_value{1};
        std::vector<slot> m_slots;
        uint32_t m_slot{0};
        std::vector<com_ptr<ID3D12GraphicsCommandList>> m_lists;
        std::vector<ID3D12GraphicsCommandList*> m_free_lists;
        // The allocator of every list still recording. A list opened
        // between two frames records into the slot about to begin, whose
        // begin must not reset the allocator under it.
        struct recording_list
        {
            ID3D12CommandAllocator* allocator{nullptr};
            // The slot the allocator belongs to.
            uint32_t slot{0};
            // Its serial in m_releases, which holds what is released while
            // it records.
            uint64_t serial{0};
        };
        std::unordered_map<ID3D12GraphicsCommandList*, recording_list> m_recording;
        deferred_releases m_releases;
        bool m_failed{false};
    };
} // namespace rendering_engine::gpu::backend::d3d12
