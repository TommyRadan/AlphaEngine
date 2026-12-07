// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/view_resources.hpp>

#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/render_target.hpp>

namespace rendering_engine
{
    view_resources::view_resources(gpu::device& device, const view_key& key) : m_device(&device), m_key(key) {}

    view_resources::~view_resources()
    {
        // What the passes keep for the view first: their bind groups and
        // targets may name the transients and targets below.
        m_pass_states.clear();
        m_resources.clear();
        m_transients.release(*m_device);
        release_retired();
        release_targets();
    }

    bool view_resources::resize(uint32_t render_width,
                                uint32_t render_height,
                                uint32_t output_width,
                                uint32_t output_height,
                                gpu::texture_format ldr_format)
    {
        if (m_scene_color.target.valid() && render_width == m_render_width && render_height == m_render_height &&
            output_width == m_output_width && output_height == m_output_height && ldr_format == m_ldr_format)
        {
            return false;
        }
        auto& gpu = *m_device;
        const gpu::render_target old_scene_color = m_scene_color.target;
        const gpu::render_target old_ldr_color = m_ldr_color.target;

        // The HDR scene-colour target the scene pass renders into: rgba16f
        // rather than straight to the output, so tonemap, bloom and every
        // other post effect sample real HDR luminance. It is rendered at the
        // view's render size; the temporal upscaler resolves it to the
        // output size.
        gpu::render_target_descriptor scene_color_descriptor{};
        scene_color_descriptor.color = {{view_scene_color_format}};
        scene_color_descriptor.width = render_width;
        scene_color_descriptor.height = render_height;
        scene_color_descriptor.with_depth = true;
        scene_color_descriptor.depth.format = view_scene_depth_format;
        m_scene_color.target = gpu.create_render_target(scene_color_descriptor);
        m_scene_color.texture = gpu.render_target_color_texture(m_scene_color.target);
        m_scene_depth = gpu.render_target_depth_texture(m_scene_color.target);

        // The LDR target the tonemap pass resolves into and the final pass
        // samples. The swapchain cannot be bound as a shader input, so the
        // final anti-aliasing pass reads its tonemapped source from this
        // intermediate and writes the view's output. No depth: the post
        // chain runs depth-disabled.
        gpu::render_target_descriptor ldr_color_descriptor{};
        ldr_color_descriptor.color = {{ldr_format}};
        ldr_color_descriptor.width = output_width;
        ldr_color_descriptor.height = output_height;
        ldr_color_descriptor.with_depth = false;
        m_ldr_color.target = gpu.create_render_target(ldr_color_descriptor);
        m_ldr_color.texture = gpu.render_target_color_texture(m_ldr_color.target);

        // The old targets stay until the next frame's release_retired():
        // what was built for this frame before the renderer resized the
        // view (the editor's view of the targets) may still sample them.
        for (const gpu::render_target old : {old_ldr_color, old_scene_color})
        {
            if (old.valid())
            {
                m_retired.push_back(old);
            }
        }
        m_render_width = render_width;
        m_render_height = render_height;
        m_output_width = output_width;
        m_output_height = output_height;
        m_ldr_format = ldr_format;

        // What the last frame published names the released targets.
        m_resources.clear();
        return true;
    }

    void view_resources::release_retired()
    {
        for (const gpu::render_target old : m_retired)
        {
            m_device->destroy(old);
        }
        m_retired.clear();
    }

    void view_resources::release_targets()
    {
        if (m_ldr_color.target.valid())
        {
            m_device->destroy(m_ldr_color.target);
        }
        if (m_scene_color.target.valid())
        {
            m_device->destroy(m_scene_color.target);
        }
        m_scene_color = {};
        m_scene_depth = {};
        m_ldr_color = {};
        m_render_width = 0;
        m_render_height = 0;
        m_output_width = 0;
        m_output_height = 0;
    }
} // namespace rendering_engine
