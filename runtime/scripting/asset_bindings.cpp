// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file asset_bindings.cpp
 * @brief The @c assets table and the asset handle type
 *        (runtime/scripting/lua_behavior.hpp lists the API).
 *
 * A handle names an asset by the reference a component field takes and,
 * when the asset database knows its file, by GUID; it is checked to exist,
 * and to be of the kind asked for, when it is made. It holds a share of the
 * loaded asset, so an asset a script keeps a handle to stays resident. A
 * mesh, texture or font loads only in an engine that renders (the window is
 * open, so the device, the renderer and the asset cache are up); an audio
 * clip loads wherever there is a mixer, since decoding needs no device.
 */

#define LOG_CATEGORY "script"

#include <runtime/scripting/lua_state.hpp>

#include <exception>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#include <assets/asset_database.hpp>
#include <assets/color.hpp>
#include <core/audio/audio.hpp>
#include <core/guid.hpp>
#include <core/os/os.hpp>
#include <core/vfs/vfs.hpp>
#include <platform/window.hpp>
#include <rendering_engine/resources/asset_cache.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/scene_assets.hpp>

namespace
{
    using runtime::scripting::asset_handle;
    using runtime::scripting::raise;

    // The importer the asset database records for a file of @p kind.
    const char* importer_of(const std::string& kind)
    {
        if (kind == "mesh")
        {
            return "model";
        }
        return kind.c_str();
    }

    // The asset cache, when the engine renders and so can load a mesh, texture or font; null otherwise.
    rendering_engine::asset_cache* renderable_cache(const runtime::engine_services* services)
    {
        if (services == nullptr || services->assets == nullptr || services->gpu == nullptr ||
            services->window == nullptr || services->window->sdl_window() == nullptr)
        {
            return nullptr;
        }
        return services->assets;
    }

    // A handle to the file of @p kind @p reference names (a path or a GUID), resolved and checked, not yet loaded.
    asset_handle resolve_file(const runtime::engine_services* services, std::string kind, const std::string& reference)
    {
        const assets::asset_database* database = services != nullptr ? services->asset_database : nullptr;
        asset_handle handle;
        handle.kind = std::move(kind);
        if (const std::optional<core::guid> id = core::guid::parse(reference))
        {
            const std::optional<std::string> path =
                database != nullptr ? database->path_of(*id) : std::optional<std::string>{};
            if (!path.has_value())
            {
                raise("there is no " + handle.kind + " asset with the GUID " + reference);
            }
            handle.reference = *path;
            handle.guid = *id;
        }
        else
        {
            if (reference.empty())
            {
                raise("a " + handle.kind + " asset is named by its path or GUID, not an empty string");
            }
            handle.reference = reference;
        }

        const assets::asset_record* record = database != nullptr ? database->find(handle.reference) : nullptr;
        if (record != nullptr)
        {
            handle.guid = record->guid;
            if (record->importer != importer_of(handle.kind))
            {
                raise("'" + handle.reference + "' is a " + record->importer + " asset, not a " + handle.kind);
            }
        }
        else if (!core::default_vfs().exists(core::os::utf8_path(handle.reference)))
        {
            raise("there is no " + handle.kind + " file '" + handle.reference + "'");
        }
        return handle;
    }

    // Loads @p handle's asset with @p load when @p cache is up; an error, carrying the loader's reason, when it fails.
    template<typename Load>
    void load_into(asset_handle& handle, const void* cache, Load load)
    {
        if (cache == nullptr)
        {
            return;
        }
        try
        {
            handle.resource = load();
        }
        catch (const std::exception& error)
        {
            raise(handle.kind + " '" + handle.reference + "' did not load: " + error.what());
        }
        if (handle.resource == nullptr)
        {
            raise(handle.kind + " '" + handle.reference + "' did not load (the log has the reason)");
        }
    }

    void bind_handle(sol::table& types)
    {
        sol::usertype<asset_handle> type = types.new_usertype<asset_handle>("asset", sol::no_constructor);
        type["kind"] = sol::readonly_property([](const asset_handle& self) { return self.kind; });
        type["path"] = sol::readonly_property([](const asset_handle& self) { return self.reference; });
        type["guid"] = sol::readonly_property(
            [](const asset_handle& self) -> sol::optional<std::string>
            {
                if (!self.guid.has_value())
                {
                    return sol::nullopt;
                }
                return self.guid->to_string();
            });
        type["loaded"] = sol::readonly_property([](const asset_handle& self) { return self.resource != nullptr; });
        type[sol::meta_function::equal_to] = [](const asset_handle& a, const asset_handle& b)
        { return a.kind == b.kind && a.reference == b.reference; };
        type[sol::meta_function::to_string] = [](const asset_handle& self)
        { return self.kind + " asset '" + self.reference + "'"; };
    }
} // namespace

void runtime::scripting::bind_assets(script_host::state& host)
{
    script_host::state* owner = &host;
    sol::state& lua = host.lua;

    sol::table types = lua.registry()["alphaengine.script_types"];
    bind_handle(types);

    sol::table table = lua.create_named_table("assets");
    table["texture"] = [owner](const std::string& reference, sol::optional<sol::table> options)
    {
        asset_handle handle = resolve_file(owner->services, "texture", reference);
        const bool linear = options ? options->get_or("linear", false) : false;
        rendering_engine::asset_cache* cache = renderable_cache(owner->services);
        load_into(handle,
                  cache,
                  [&]
                  {
                      return std::shared_ptr<const void>{
                          cache->load_texture(core::os::utf8_path(handle.reference),
                                              linear ? assets::color_space::linear : assets::color_space::srgb)};
                  });
        return handle;
    };
    table["font"] = [owner](const std::string& reference)
    {
        asset_handle handle = resolve_file(owner->services, "font", reference);
        rendering_engine::asset_cache* cache = renderable_cache(owner->services);
        load_into(handle,
                  cache,
                  [&] { return std::shared_ptr<const void>{cache->load_font(core::os::utf8_path(handle.reference))}; });
        return handle;
    };
    table["audio"] = [owner](const std::string& reference)
    {
        asset_handle handle = resolve_file(owner->services, "audio", reference);
        core::audio* mixer = owner->services != nullptr ? owner->services->audio : nullptr;
        load_into(handle,
                  mixer,
                  [&] { return std::shared_ptr<const void>{mixer->load_clip(core::os::utf8_path(handle.reference))}; });
        return handle;
    };
    // A mesh is named by its reference, as a scene file names it: a procedural shape's key, or
    // "gltf:<model file>#mesh<i>/prim<j>" for a mesh of a model, whose file must exist.
    table["mesh"] = [owner](const std::string& reference)
    {
        if (reference.empty())
        {
            raise("a mesh is named by its reference, not an empty string");
        }
        asset_handle handle;
        handle.kind = "mesh";
        handle.reference = reference;
        const std::string_view file = runtime::referenced_file(reference);
        if (file.size() != reference.size())
        {
            const asset_handle model = resolve_file(owner->services, "mesh", std::string{file});
            handle.guid = model.guid;
        }
        rendering_engine::asset_cache* cache = renderable_cache(owner->services);
        load_into(handle,
                  cache,
                  [&] { return std::shared_ptr<const void>{runtime::resolve_mesh_reference(*cache, reference)}; });
        return handle;
    };
    table["guid_of"] = [owner](const std::string& path) -> sol::optional<std::string>
    {
        const assets::asset_database* database = owner->services != nullptr ? owner->services->asset_database : nullptr;
        const std::optional<core::guid> id = database != nullptr ? database->guid_of(path) : std::nullopt;
        if (!id.has_value())
        {
            return sol::nullopt;
        }
        return id->to_string();
    };
    table["path_of"] = [owner](const std::string& guid) -> sol::optional<std::string>
    {
        const assets::asset_database* database = owner->services != nullptr ? owner->services->asset_database : nullptr;
        const std::optional<core::guid> id = core::guid::parse(guid);
        const std::optional<std::string> path =
            database != nullptr && id.has_value() ? database->path_of(*id) : std::nullopt;
        if (!path.has_value())
        {
            return sol::nullopt;
        }
        return *path;
    };
}
