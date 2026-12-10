// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file d3d12_deferred_releases.hpp
 * @brief @c deferred_releases: when the Direct3D 12 backend may free what
 *        the GPU may still use.
 *
 * The backend's queue runs command lists in the order they are executed
 * and signals one fence after each execution. A release made while no
 * list records waits for the next signal, which follows every list
 * executed so far. A release made while lists record may free something
 * any of them uses, and a list opened earlier can be executed after one
 * opened later (the frame's lists after the uploads recorded beside
 * them), so the next signal may come before the list that uses it runs:
 * such a release is held until every list that was recording when it was
 * made has stopped recording, then waits for the signal after the last of
 * those executions (or, for a list dropped unexecuted, the next signal).
 * The bookkeeping runs without a device and is unit-tested on every
 * platform.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <set>

namespace rendering_engine::gpu::backend::d3d12
{
    /** @brief Releases waiting for the queue's fence, and those held by lists still recording. */
    class deferred_releases
    {
    public:
        /** @brief A command list starts recording. @return its serial, for @ref list_left. */
        uint64_t list_opened();

        /**
         * @brief The list of @p serial stops recording: executed, followed by
         *        a signal of @p fence_value, or dropped unexecuted, with
         *        @p fence_value the value the next signal carries. Every
         *        release no list still recording holds then waits for
         *        @p fence_value.
         */
        void list_left(uint64_t serial, uint64_t fence_value);

        /**
         * @brief Runs @p release once the GPU can no longer use what it frees:
         *        once every list recording now has stopped and the fence has
         *        passed the last of their executions, or, with none recording,
         *        once the fence reaches @p next_fence_value, the value the
         *        next signal carries.
         */
        void defer(std::function<void()> release, uint64_t next_fence_value);

        /** @brief Runs, oldest first, every release whose fence value @p completed has reached. */
        void release_completed(uint64_t completed);

        /** @brief Runs every release, held or waiting: the queue has finished everything. */
        void release_all();

        /** @brief The releases waiting for a fence value. */
        std::size_t waiting() const noexcept
        {
            return m_waiting.size();
        }

        /** @brief The releases held by lists still recording. */
        std::size_t held() const noexcept
        {
            return m_held.size();
        }

    private:
        struct waiting_release
        {
            uint64_t fence_value{0};
            std::function<void()> release;
        };

        struct held_release
        {
            // The serial of the last list opened before it: the lists of
            // this serial and below that still record hold it.
            uint64_t opened{0};
            std::function<void()> release;
        };

        // Keeps the waiting releases in the order of their fence values.
        void wait_for(std::function<void()> release, uint64_t fence_value);

        uint64_t m_lists_opened{0};
        std::set<uint64_t> m_recording;
        std::deque<held_release> m_held;
        std::deque<waiting_release> m_waiting;
    };
} // namespace rendering_engine::gpu::backend::d3d12
