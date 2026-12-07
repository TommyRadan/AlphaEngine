// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file scene_color_copy.hpp
 * @brief A copy of the opaque scene colour with its mip chain, which the
 *        transmissive surfaces refract, and the depth behind it.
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
     * @brief The number of levels of a full mip chain over a @p width x
     *        @p height image, down to 1x1: 1 plus the base-2 logarithm of
     *        the longer side, rounded down; 0 for an empty image.
     */
    constexpr uint32_t scene_color_copy_levels(uint32_t width, uint32_t height) noexcept
    {
        uint32_t side = width > height ? width : height;
        uint32_t levels = 0;
        while (side > 0)
        {
            ++levels;
            side >>= 1;
        }
        return width == 0 || height == 0 ? 0 : levels;
    }

    /**
     * @brief One view's copy of its opaque scene colour, which the scene
     *        pass records between its opaque queue and the surfaces that
     *        refract it (@ref render_queue::transmissive).
     *
     * An @c rgba16_float texture the size of the view with its full mip
     * chain (@ref scene_color_copy_levels): @ref record copies the scene
     * colour into the first level, a NaN or a negative colour as black,
     * then averages each level into the next (along an odd edge, the extra
     * row or column too), so a surface reads what lies behind it blurred by
     * its roughness at the level the roughness selects. The first level's
     * alpha keeps one minus the scene depth there, which a reader turns
     * into the view depth of what lies behind it: 0 where the opaque queue
     * drew nothing, and, unlike the depth itself, fine enough in 16 bits
     * far from the eye. The further levels' alpha is 1. The texture and
     * the bind groups of its levels are made by @ref resize, and the copy's
     * group again when the scene colour's or depth's texture changes; the
     * levels are written as storage images and read by the materials as
     * one sampled texture, through a clamped trilinear sampler or texel by
     * texel.
     */
    class scene_color_copy
    {
    public:
        explicit scene_color_copy(gpu::device& device);
        ~scene_color_copy();

        scene_color_copy(const scene_color_copy&) = delete;
        scene_color_copy& operator=(const scene_color_copy&) = delete;
        scene_color_copy(scene_color_copy&&) = delete;
        scene_color_copy& operator=(scene_color_copy&&) = delete;

        /** @brief Whether the device runs the copy's kernels (it has compute and they compiled). */
        bool supported() const noexcept;

        /**
         * @brief Makes the texture for a @p width x @p height view, unless
         *        it is that size already; false, holding no texture, when
         *        it could not.
         */
        bool resize(uint32_t width, uint32_t height);

        /**
         * @brief Records the copy of the first @ref width x @ref height
         *        texels of @p scene_color, a sampled colour texture, with
         *        those of @p scene_depth, the depth it was drawn with, and
         *        the chain below it into @p encoder; false, recording
         *        nothing, without a texture or the kernels.
         */
        bool record(gpu::command_encoder& encoder, gpu::texture scene_color, gpu::texture scene_depth);

        /** @brief The copy, or an invalid handle before @ref resize. */
        gpu::texture texture() const noexcept
        {
            return m_texture;
        }

        /** @brief The size of the first level, 0 before @ref resize. */
        uint32_t width() const noexcept
        {
            return m_width;
        }
        uint32_t height() const noexcept
        {
            return m_height;
        }

    private:
        void release_targets();
        void release_copy_group();

        gpu::device* m_device;
        gpu::shader_module m_copy_shader{};
        gpu::shader_module m_downsample_shader{};
        gpu::bind_group_layout m_copy_layout{};
        gpu::bind_group_layout m_downsample_layout{};
        gpu::pipeline m_copy_pipeline{};
        gpu::pipeline m_downsample_pipeline{};

        gpu::texture m_texture{};
        uint32_t m_width{0};
        uint32_t m_height{0};
        uint32_t m_levels{0};
        // The copy into level 0, over the scene colour and depth it was made
        // with, then one average per further level.
        gpu::bind_group m_copy_group{};
        gpu::texture m_source{};
        gpu::texture m_depth_source{};
        std::vector<gpu::bind_group> m_downsample_groups;
    };
} // namespace rendering_engine
