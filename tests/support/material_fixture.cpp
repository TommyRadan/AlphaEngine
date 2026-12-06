// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <tests/support/material_fixture.hpp>

#include <stdexcept>
#include <utility>

#include <core/vfs/vfs.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/shader_library.hpp>
#include <rendering_engine/material_library.hpp>
#include <rendering_engine/materials/ui_material.hpp>
#include <rendering_engine/passes/scene_pass.hpp>

namespace tests
{
    material_layouts::material_layouts(rendering_engine::gpu::device& device)
        : m_device(&device),
          m_scene(std::make_unique<rendering_engine::scene_pass>(device, nullptr, nullptr, 0, 1, false)),
          m_ui_frame_layout(device.create_bind_group_layout(rendering_engine::ui_material::frame_layout_descriptor()))
    {
    }

    material_layouts::~material_layouts()
    {
        m_device->destroy(m_ui_frame_layout);
    }

    void material_layouts::init(rendering_engine::material_library& library) const
    {
        library.init(*m_device, m_scene->frame_bind_group_layout(), m_ui_frame_layout);
    }

    rendering_engine::gpu::bind_group_layout material_layouts::scene_frame_layout() const
    {
        return m_scene->frame_bind_group_layout();
    }

    mounted_content::mounted_content(std::vector<std::string> touched) : m_touched(std::move(touched))
    {
        if (core::default_vfs().mount_count() != 0)
        {
            throw std::logic_error{"mounted_content: the VFS has a mount already"};
        }
        core::default_vfs().mount_directory(m_directory.path());
        forget();
    }

    mounted_content::~mounted_content()
    {
        core::default_vfs().unmount_all();
        forget();
    }

    std::filesystem::path mounted_content::write(std::string_view path, std::string_view text) const
    {
        return m_directory.write_file(path, text);
    }

    void mounted_content::forget() const
    {
        namespace shader_library = rendering_engine::gpu::shader_library;
        for (const std::string& path : m_touched)
        {
            shader_library::refresh(path);
        }
        (void)shader_library::changed_asset_paths();
    }
} // namespace tests
