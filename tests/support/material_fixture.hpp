// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file material_fixture.hpp
 * @brief What the tests of materials built on a device share: the per-frame layouts the renderer builds its
 *        material library against, and a content root of the test's own that the shader library reads a
 *        material graph from.
 */

#pragma once

#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <rendering_engine/gpu/handle.hpp>
#include <tests/support/test_support.hpp>

namespace rendering_engine
{
    struct scene_pass;
    struct material_library;

    namespace gpu
    {
        struct device;
    }
} // namespace rendering_engine

namespace tests
{
    /**
     * @brief The per-frame layouts of the scene pass and the UI pass on @p device, which the renderer brings
     *        its material library up against (@ref init).
     */
    class material_layouts
    {
    public:
        explicit material_layouts(rendering_engine::gpu::device& device);
        ~material_layouts();

        material_layouts(const material_layouts&) = delete;
        material_layouts& operator=(const material_layouts&) = delete;
        material_layouts(material_layouts&&) = delete;
        material_layouts& operator=(material_layouts&&) = delete;

        /** @brief Brings @p library up on the device against the layouts, as the renderer does. */
        void init(rendering_engine::material_library& library) const;

        rendering_engine::gpu::bind_group_layout scene_frame_layout() const;

        /** @brief The UI pass's per-frame layout, which the ui material template is built against. */
        rendering_engine::gpu::bind_group_layout ui_frame_layout() const noexcept
        {
            return m_ui_frame_layout;
        }

    private:
        rendering_engine::gpu::device* m_device{nullptr};
        std::unique_ptr<rendering_engine::scene_pass> m_scene;
        rendering_engine::gpu::bind_group_layout m_ui_frame_layout{};
    };

    /**
     * @brief A content root of the test's own, mounted on the process-wide VFS for the object's lifetime
     *        (nothing else may be mounted), with the shader library's text of the shaders @p touched dropped on
     *        both ends, so a test's graph is read as it wrote it.
     */
    class mounted_content
    {
    public:
        explicit mounted_content(std::vector<std::string> touched = {});
        ~mounted_content();

        mounted_content(const mounted_content&) = delete;
        mounted_content& operator=(const mounted_content&) = delete;
        mounted_content(mounted_content&&) = delete;
        mounted_content& operator=(mounted_content&&) = delete;

        /** @brief Writes @p text to @p path under the content root and returns its absolute path. */
        std::filesystem::path write(std::string_view path, std::string_view text) const;

        /** @brief The content root's absolute path. */
        const std::filesystem::path& root() const noexcept
        {
            return m_directory.path();
        }

    private:
        void forget() const;

        temporary_directory m_directory;
        std::vector<std::string> m_touched;
    };
} // namespace tests
