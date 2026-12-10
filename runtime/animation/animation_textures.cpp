// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "animation"

#include <runtime/animation/animation_textures.hpp>

#include <map>
#include <optional>
#include <utility>
#include <vector>

#include <assets/asset_database.hpp>
#include <assets/gltf_importer.hpp>
#include <core/guid.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <core/vfs/vfs.hpp>

namespace runtime::animation
{
    namespace
    {
        // The textures loaded, by reference, while held.
        std::map<std::string, std::weak_ptr<const assets::animation_texture>, std::less<>>& loaded_textures()
        {
            static std::map<std::string, std::weak_ptr<const assets::animation_texture>, std::less<>> textures;
            return textures;
        }

        // The texture the loose source at @p path describes, baked from the model it names.
        std::optional<assets::animation_texture>
        bake_from_source(const std::string& path, const assets::asset_database* database, std::string& error)
        {
            std::string text;
            if (!core::default_vfs().read_text_file(core::os::utf8_path(path), text, &error))
            {
                error = "cannot read " + path + ": " + error;
                return std::nullopt;
            }
            const std::optional<assets::animation_texture_source> source =
                assets::parse_animation_texture_source(text, path, &error);
            if (!source)
            {
                error = path + " is not an animation texture: " + error;
                return std::nullopt;
            }
            std::string model_path = source->model;
            if (database != nullptr)
            {
                const std::optional<core::guid> id = core::guid::parse(source->model);
                const assets::asset_record* model =
                    id.has_value() ? database->find(*id) : database->find(std::string_view{source->model});
                if (model != nullptr)
                {
                    model_path = model->path;
                }
            }
            const assets::gltf_document document = assets::import_gltf(core::os::utf8_path(model_path));
            std::optional<assets::animation_texture> baked = assets::bake_animation_texture(*source, document, &error);
            if (!baked)
            {
                error = path + " could not be baked: " + error;
                return std::nullopt;
            }
            LOG_DBG("animation texture: baked '%s', %u x %u texels", path.c_str(), baked->width, baked->height);
            return baked;
        }
    } // namespace

    std::shared_ptr<const assets::animation_texture>
    load_animation_texture(const std::string& reference, const assets::asset_database* database, std::string* error)
    {
        const auto fail = [error](std::string message) -> std::shared_ptr<const assets::animation_texture>
        {
            if (error != nullptr)
            {
                *error = std::move(message);
            }
            return nullptr;
        };
        auto& loaded = loaded_textures();
        std::erase_if(loaded, [](const auto& entry) { return entry.second.expired(); });
        if (const auto found = loaded.find(reference); found != loaded.end())
        {
            if (std::shared_ptr<const assets::animation_texture> held = found->second.lock())
            {
                return held;
            }
        }

        std::string path = reference;
        if (const std::optional<core::guid> id = core::guid::parse(reference); id.has_value())
        {
            const assets::asset_record* record = database != nullptr ? database->find(*id) : nullptr;
            if (record == nullptr)
            {
                return fail("no asset has the GUID " + reference);
            }
            path = record->path;
        }

        std::string problem;
        std::optional<assets::animation_texture> texture;
        // In cooked content the source is gone and its baked texture stands in.
        if (const std::optional<std::string> cooked =
                database != nullptr ? database->cooked_path_of(path) : std::nullopt)
        {
            std::vector<std::byte> bytes;
            if (core::default_vfs().read_file(core::os::utf8_path(*cooked), bytes, &problem))
            {
                texture = assets::read_animation_texture(bytes, &problem);
            }
            if (!texture)
            {
                return fail("cannot read " + *cooked + ": " + problem);
            }
        }
        else
        {
            texture = bake_from_source(path, database, problem);
            if (!texture)
            {
                return fail(problem);
            }
        }
        auto made = std::make_shared<const assets::animation_texture>(std::move(*texture));
        loaded[reference] = made;
        return made;
    }
} // namespace runtime::animation
