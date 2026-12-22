// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file depth_pyramid.hpp
 * @brief A mip chain of the scene depth in which each texel holds the
 *        farthest depth beneath it, for conservative occlusion tests.
 */

#pragma once

#include <cstdint>
#include <vector>

#include <rendering_engine/gpu/handle.hpp>

namespace rendering_engine
{
    namespace gpu
    {
        struct device;
        struct command_encoder;
    } // namespace gpu

    /**
     * @brief The depth pyramid (Hi-Z) the occlusion culling reads.
     *
     * An @c r32_float texture the size of the scene depth with its full mip
     * chain down to 1x1: @ref build copies the depth into the first level,
     * then reduces each level into the next, every texel the farthest of
     * the texels it covers (along an odd edge, the extra row or column too),
     * so a texel at any level bounds every depth beneath it from behind. A
     * box whose nearest depth lies past that bound is hidden. The depth is
     * a view's, reversed (view_depth.hpp), so the farthest is the lowest.
     * The texture
     * and the bind groups of its levels are rebuilt when the depth's size or
     * texture changes; the levels are written as storage images and read by
     * the culling as one sampled texture.
     */
    class depth_pyramid
    {
    public:
        explicit depth_pyramid(gpu::device& device);
        ~depth_pyramid();

        depth_pyramid(const depth_pyramid&) = delete;
        depth_pyramid& operator=(const depth_pyramid&) = delete;
        depth_pyramid(depth_pyramid&&) = delete;
        depth_pyramid& operator=(depth_pyramid&&) = delete;

        /**
         * @brief Records the pyramid's build from @p depth, a sampled depth
         *        texture of @p width x @p height texels, into @p encoder;
         *        false, recording nothing, when the device cannot.
         */
        bool build(gpu::command_encoder& encoder, gpu::texture depth, uint32_t width, uint32_t height);

        /** @brief The pyramid texture, or an invalid handle before the first build. */
        gpu::texture texture() const noexcept
        {
            return m_texture;
        }

        /** @brief Number of levels, 0 before the first build. */
        uint32_t levels() const noexcept
        {
            return m_levels;
        }

        /** @brief Width of the first level. */
        uint32_t width() const noexcept
        {
            return m_width;
        }

        /** @brief Height of the first level. */
        uint32_t height() const noexcept
        {
            return m_height;
        }

    private:
        // Creates the texture and the per-level groups for the given size
        // and depth texture.
        bool rebuild(gpu::texture depth, uint32_t width, uint32_t height);
        void release_targets();

        gpu::device* m_device;
        gpu::shader_module m_copy_shader{};
        gpu::shader_module m_reduce_shader{};
        gpu::bind_group_layout m_copy_layout{};
        gpu::bind_group_layout m_reduce_layout{};
        gpu::pipeline m_copy_pipeline{};
        gpu::pipeline m_reduce_pipeline{};

        gpu::texture m_texture{};
        gpu::texture m_source{};
        uint32_t m_width{0};
        uint32_t m_height{0};
        uint32_t m_levels{0};
        // The copy into level 0, then one reduction per further level.
        gpu::bind_group m_copy_group{};
        std::vector<gpu::bind_group> m_reduce_groups;
    };
} // namespace rendering_engine
