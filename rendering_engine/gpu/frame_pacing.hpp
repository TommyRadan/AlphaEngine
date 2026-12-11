// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file frame_pacing.hpp
 * @brief When a frame that presents twice (@ref device::present_intermediate)
 *        presents its second image: half a frame after its first.
 *
 * A frame that shows a generated image before its rendered one should show
 * them evenly spaced: the rendered image half a presenting period after the
 * generated one. The pacer keeps that period as a smoothed interval between
 * the frames' intermediate presents and, at the frame's final present,
 * answers how long to wait before it.
 *
 * The wait comes out of the time the frame's thread would otherwise spend
 * blocked on the GPU: it is held to a smoothed measure of how long
 * @ref device::begin_frame waited for the frame in flight before it. A
 * frame limited by the CPU, which never waits there, is never delayed, so
 * pacing never lowers the rendered frame rate.
 *
 * A frame whose interval is more than twice the smoothed one (a hitch, a
 * load) presents at once and moves the smoothed interval only a little; a
 * resize forgets everything, and the frames after it present at once until
 * an interval is measured.
 *
 * It owns nothing and runs without a device; it is unit-tested. Times are
 * seconds on any steady clock.
 */

#pragma once

#include <core/export.hpp>

namespace rendering_engine::gpu
{
    class ALPHA_API frame_pacer
    {
    public:
        /** @brief How much of each new measure the smoothed ones take. */
        static constexpr double smoothing = 0.1;

        /** @brief How far past the smoothed interval a frame's is a hitch. */
        static constexpr double hitch_ratio = 2.0;

        /** @brief Forgets the intervals and waits measured (a resize, a swapchain rebuilt). */
        void reset() noexcept;

        /** @brief @ref device::begin_frame waited @p seconds for the frame in flight before it. */
        void note_slot_wait(double seconds) noexcept;

        /** @brief The frame presented its intermediate image at @p time. */
        void note_intermediate_present(double time) noexcept;

        /**
         * @brief How long, in seconds, to wait at @p now before the final
         *        present of a frame whose intermediate present was the
         *        last one noted: until half the smoothed interval after
         *        it, held to the smoothed slot wait; 0 without an interval
         *        yet, after a hitch, or past the target already.
         */
        double final_present_delay(double now) const noexcept;

        /** @brief The smoothed interval between intermediate presents; 0 before two are noted. */
        double interval() const noexcept
        {
            return m_interval;
        }

        /** @brief The smoothed wait of @ref device::begin_frame. */
        double slot_wait() const noexcept
        {
            return m_slot_wait;
        }

    private:
        double m_interval{0.0};
        double m_slot_wait{0.0};
        double m_last_intermediate{0.0};
        bool m_have_intermediate{false};
        bool m_have_slot_wait{false};
        bool m_hitch{false};
    };
} // namespace rendering_engine::gpu
