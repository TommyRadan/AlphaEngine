// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/render_texture.hpp>

#include <algorithm>

#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/render_target.hpp>
#include <rendering_engine/resources/texture_asset.hpp>

namespace rendering_engine
{
    render_texture::render_texture(gpu::device& device, uint32_t width, uint32_t height)
        : m_device(&device), m_width(std::max(width, 1u)), m_height(std::max(height, 1u))
    {
        gpu::render_target_descriptor descriptor{};
        descriptor.color = {{format}};
        descriptor.width = m_width;
        descriptor.height = m_height;
        descriptor.with_depth = false;
        m_target = device.create_render_target(descriptor);
        m_texture = device.render_target_color_texture(m_target);

        // The asset names the target's texture without owning it: the
        // target releases it.
        m_asset = std::make_shared<texture_asset>(device);
        m_asset->texture = m_texture;
        m_asset->format = format;
        m_asset->width = m_width;
        m_asset->height = m_height;
        m_asset->owns_texture = false;
    }

    render_texture::~render_texture()
    {
        m_asset.reset();
        if (m_target.valid())
        {
            m_device->destroy(m_target);
        }
    }
} // namespace rendering_engine
