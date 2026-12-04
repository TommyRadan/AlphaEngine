// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "physics"

#include <runtime/physics/physics_material.hpp>

#include <string>
#include <unordered_map>

#include <core/log.hpp>
#include <core/vfs/vfs.hpp>

namespace runtime::physics
{
    namespace
    {
        // The materials loaded from files, by canonical key, while held.
        std::unordered_map<std::string, std::weak_ptr<const physics_material>>& loaded_materials()
        {
            static std::unordered_map<std::string, std::weak_ptr<const physics_material>> loaded;
            return loaded;
        }
    } // namespace

    std::shared_ptr<const physics_material> load_material(const std::filesystem::path& path)
    {
        const core::vfs& files = core::default_vfs();
        std::string key = files.canonical_key(path);
        auto& loaded = loaded_materials();
        if (const auto it = loaded.find(key); it != loaded.end())
        {
            if (std::shared_ptr<const physics_material> held = it->second.lock())
            {
                return held;
            }
        }
        const std::string label = path.generic_string();
        std::string text;
        std::string error;
        if (!files.read_text_file(path, text, &error))
        {
            LOG_WRN("Physics: cannot read the physics material %s: %s", label.c_str(), error.c_str());
            return nullptr;
        }
        const std::optional<assets::physics_material> settings = assets::parse_physics_material(text, label, &error);
        if (!settings.has_value())
        {
            LOG_WRN("Physics: %s is not a physics material: %s", label.c_str(), error.c_str());
            return nullptr;
        }
        // Drop the entries whose materials have all gone, so the map
        // holds no more than the files loaded at once.
        std::erase_if(loaded, [](const auto& entry) { return entry.second.expired(); });
        auto made = std::make_shared<const physics_material>(physics_material{key, *settings});
        loaded[std::move(key)] = made;
        return made;
    }
} // namespace runtime::physics
