// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file view_bind_group.hpp
 * @brief What a pass keeps for one view that only wraps the view's
 *        textures: a bind group over the textures it was built against, and
 *        a target over one of the view's transients.
 */

#pragma once

#include <array>
#include <cstddef>

#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/passes/pass_view_state.hpp>
#include <rendering_engine/passes/transient_pool.hpp>

namespace rendering_engine
{
    /**
     * @brief A bind group over @p Count textures of one view, rebuilt when
     *        one of them changes (a resize recreated a target, an effect
     *        was switched) and released with the view.
     *
     * A pass compares the textures it looks up in the view's store against
     * the ones the group was built with (@ref matches) and builds a new one
     * on a miss (@ref reset); the old group goes through the device's
     * deferred destruction, so replacing it mid-frame is safe.
     */
    template<size_t Count>
    struct view_bind_group final : pass_view_state
    {
        explicit view_bind_group(gpu::device& device) : device(&device) {}

        ~view_bind_group() override
        {
            release();
        }

        view_bind_group(const view_bind_group&) = delete;
        view_bind_group& operator=(const view_bind_group&) = delete;

        /** @brief Whether the group exists and was built against @p textures. */
        bool matches(const std::array<gpu::texture, Count>& textures) const noexcept
        {
            return group.valid() && bound == textures;
        }

        /** @brief Replaces the group with @p replacement, built against @p textures. */
        void reset(gpu::bind_group replacement, const std::array<gpu::texture, Count>& textures)
        {
            release();
            group = replacement;
            bound = textures;
        }

        /** @brief Releases the group. */
        void release()
        {
            if (group.valid())
            {
                device->destroy(group);
                group = {};
            }
            bound = {};
        }

        gpu::device* device;
        gpu::bind_group group{};
        std::array<gpu::texture, Count> bound{};
    };

    /**
     * @brief A target over one of the view's transients (see
     *        @ref transient_target), released with the view.
     */
    struct view_transient final : pass_view_state
    {
        explicit view_transient(gpu::device& device) : device(&device) {}

        ~view_transient() override
        {
            target.release(*device);
        }

        view_transient(const view_transient&) = delete;
        view_transient& operator=(const view_transient&) = delete;

        gpu::device* device;
        transient_target target{};
    };
} // namespace rendering_engine
