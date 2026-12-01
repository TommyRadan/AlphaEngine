// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <editor/scene_files.hpp>

#include <string_view>
#include <utility>

#include <core/log.hpp>
#include <core/os/os.hpp>
#include <core/string_id.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scene_serializer.hpp>

namespace editor
{
    namespace
    {
        // Unloads every project scene but @p keep.
        void
        unload_others(runtime::scene_manager& scenes, const runtime::scene& keep, const runtime::scene* editor_scene)
        {
            for (runtime::scene* scene : project_scenes(scenes, editor_scene))
            {
                if (scene != &keep)
                {
                    scenes.unload(*scene);
                }
            }
        }
    } // namespace

    std::vector<runtime::scene*> project_scenes(runtime::scene_manager& scenes, const runtime::scene* editor_scene)
    {
        std::vector<runtime::scene*> found;
        const runtime::scene& persistent = scenes.persistent_scene();
        for (std::size_t i = 0; i < scenes.scene_count(); ++i)
        {
            runtime::scene& scene = scenes.scene_at(i);
            if (&scene != &persistent && &scene != editor_scene)
            {
                found.push_back(&scene);
            }
        }
        return found;
    }

    save_report save_project_scenes(runtime::scene_manager& scenes, const runtime::scene* editor_scene)
    {
        save_report report;
        for (runtime::scene* scene : project_scenes(scenes, editor_scene))
        {
            const std::filesystem::path path = runtime::default_scene_path(*scene, scenes.name_of(*scene).view());
            if (save_scene_as(*scene, path))
            {
                report.saved.push_back(path);
            }
            else
            {
                ++report.failed;
            }
        }
        return report;
    }

    bool save_scene_as(runtime::scene& scene, const std::filesystem::path& path)
    {
        if (!runtime::save_scene(scene, path))
        {
            return false;
        }
        scene.set_source_path(path);
        return true;
    }

    runtime::scene*
    open_scene(runtime::scene_manager& scenes, const std::filesystem::path& path, const runtime::scene* editor_scene)
    {
        // Additive: a single load would unload the editor's scene too.
        runtime::scene* opened = runtime::load_scene(scenes, path, true);
        if (opened == nullptr)
        {
            return nullptr;
        }
        unload_others(scenes, *opened, editor_scene);
        scenes.set_active_scene(*opened);
        LOG_INF("editor: opened %s", core::os::path_to_utf8(path).c_str());
        return opened;
    }

    runtime::scene&
    new_scene(runtime::scene_manager& scenes, const std::string& name, const runtime::scene* editor_scene)
    {
        const core::string_id id{name};
        if (runtime::scene* existing = scenes.find(id); existing != nullptr)
        {
            scenes.unload(*existing);
        }
        runtime::scene& created = scenes.load(id, runtime::load_mode::additive);
        unload_others(scenes, created, editor_scene);
        scenes.set_active_scene(created);
        return created;
    }
} // namespace editor
