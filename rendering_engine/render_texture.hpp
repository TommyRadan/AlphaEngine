// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file render_texture.hpp
 * @brief A texture a camera renders into and materials sample.
 */

#pragma once

#include <cstdint>
#include <memory>

#include <core/export.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/gpu/types.hpp>

namespace rendering_engine
{
    namespace gpu
    {
        struct device;
    }

    struct texture_asset;

    /**
     * @brief An application-owned colour texture of a fixed size that a
     *        camera renders into (@ref camera::set_target) and a material
     *        samples (@ref asset), so a mirror, a security monitor or a
     *        minimap works.
     *
     * The renderer renders the view of a camera that targets it before the
     * views on the swapchain (see @ref collect_views), so a material that
     * samples it sees this frame's image; the frame's barriers move the
     * texture from the render target the view leaves it as to the shader
     * read a later draw samples it in. A camera must not see a surface that
     * samples its own target: keep such a surface on a layer the camera's
     * culling mask leaves out. The texture stores sRGB-encoded texels
     * (@ref format), which the sampler decodes to linear like any colour
     * texture. Its size never follows the window. A camera that targets it
     * keeps it alive, but the asset a material samples does not: keep the
     * render texture as long as a material samples it. It is released on
     * the device it was created on once no frame uses it.
     */
    class ALPHA_API render_texture
    {
    public:
        /// The format of every render texture.
        static constexpr gpu::texture_format format = gpu::texture_format::rgba8_srgb;

        /** @brief A @p width x @p height texture on @p device (each at least a pixel). */
        render_texture(gpu::device& device, uint32_t width, uint32_t height);
        ~render_texture();

        render_texture(const render_texture&) = delete;
        render_texture& operator=(const render_texture&) = delete;

        /** @brief The render target a view draws into. */
        gpu::render_target target() const noexcept
        {
            return m_target;
        }

        /** @brief The colour texture behind @ref target. */
        gpu::texture texture() const noexcept
        {
            return m_texture;
        }

        uint32_t width() const noexcept
        {
            return m_width;
        }

        uint32_t height() const noexcept
        {
            return m_height;
        }

        /**
         * @brief The texture as a shared texture asset, for a material's
         *        map, e.g. @c standard_material::set_albedo_map. The asset
         *        neither owns the texture nor keeps this render texture
         *        alive.
         */
        const std::shared_ptr<texture_asset>& asset() const noexcept
        {
            return m_asset;
        }

    private:
        gpu::device* m_device;
        uint32_t m_width{1};
        uint32_t m_height{1};
        gpu::render_target m_target{};
        gpu::texture m_texture{};
        std::shared_ptr<texture_asset> m_asset;
    };
} // namespace rendering_engine
