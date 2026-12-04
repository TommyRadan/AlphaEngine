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
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <alpha/config.hpp>
#include <assets/asset_database.hpp>
#include <assets/color.hpp>

#if ALPHA_WITH_AUDIO
#include <core/audio/audio.hpp>
#endif
#include <core/guid.hpp>
#include <core/os/os.hpp>
#include <core/vfs/vfs.hpp>
#include <platform/window.hpp>
#include <rendering_engine/resources/asset_cache.hpp>
#include <rendering_engine/resources/gltf_model.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/gltf_instantiate.hpp>
#include <runtime/node.hpp>
#include <runtime/scene_assets.hpp>

namespace
{
    using runtime::scripting::asset_handle;
    using runtime::scripting::node_ref;
    using runtime::scripting::raise;

    // The models a script spawned under a node (node:add_model), held by that node so their meshes and materials
    // outlive the nodes spawned from them, which are its descendants and so go first.
    struct held_models
    {
        std::vector<std::shared_ptr<const rendering_engine::gltf_asset>> models;
    };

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
    // assets.set_fallback_fonts(fonts): every font falls back to these fonts (paths, GUIDs or font handles), in
    // order, for a codepoint it has no glyph for; text laid out from then on uses them.
    table["set_fallback_fonts"] = [owner](const sol::table& fonts)
    {
        std::vector<std::filesystem::path> paths;
        for (std::size_t index = 1; index <= fonts.size(); ++index)
        {
            const sol::object entry = fonts[index];
            if (entry.is<asset_handle>())
            {
                const auto& handle = entry.as<const asset_handle&>();
                if (handle.kind != "font")
                {
                    raise("a fallback font is a font, not a " + handle.kind);
                }
                paths.push_back(core::os::utf8_path(handle.reference));
            }
            else if (entry.get_type() == sol::type::string)
            {
                paths.push_back(
                    core::os::utf8_path(resolve_file(owner->services, "font", entry.as<std::string>()).reference));
            }
            else
            {
                raise("a fallback font is a font file's path or GUID, or a font asset");
            }
        }
        if (rendering_engine::asset_cache* cache = renderable_cache(owner->services))
        {
            cache->set_fallback_fonts(paths);
        }
    };
#if ALPHA_WITH_AUDIO
    table["audio"] = [owner](const std::string& reference)
    {
        asset_handle handle = resolve_file(owner->services, "audio", reference);
        core::audio* mixer = owner->services != nullptr ? owner->services->audio : nullptr;
        load_into(handle,
                  mixer,
                  [&] { return std::shared_ptr<const void>{mixer->load_clip(core::os::utf8_path(handle.reference))}; });
        return handle;
    };
#else
    // Without audio the function only raises, so it is a C function of Lua's own rather than a
    // binding sol2 wraps: the code sol2's wrapper runs after a call that never returns cannot be
    // reached, which MSVC reports (C4702) from sol2's headers.
    table["audio"] = static_cast<lua_CFunction>(
        [](lua_State* state) -> int {
            return luaL_error(
                state, "assets.audio('%s'): this build of the engine has no audio", luaL_checkstring(state, 1));
        });
#endif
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
    // A model loads in the background (asset_cache::load_gltf_async); node:add_model spawns it once it is ready.
    table["model"] = [owner](const std::string& reference)
    {
        asset_handle handle = resolve_file(owner->services, "model", reference);
        rendering_engine::asset_cache* cache = renderable_cache(owner->services);
        load_into(
            handle,
            cache,
            [&] { return std::shared_ptr<const void>{cache->load_gltf_async(core::os::utf8_path(handle.reference))}; });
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

    sol::usertype<node_ref> node_type = types["node"];
    node_type["add_model"] = runtime::scripting::function_member(
        node_type.lua_state(),
        [owner](const node_ref& self, const asset_handle& model, sol::optional<sol::function> on_spawned)
        {
            if (owner->running == nullptr)
            {
                raise("node:add_model spawns from a hook (on_start, say), so the spawn has a behaviour to belong to");
            }
            if (model.kind != "model")
            {
                raise("node:add_model takes a model (assets.model), not a " + model.kind);
            }
            std::shared_ptr<const rendering_engine::gltf_asset> asset =
                std::static_pointer_cast<const rendering_engine::gltf_asset>(model.resource);
            if (asset == nullptr)
            {
                raise("model '" + model.reference + "' is not loaded: models need a running renderer");
            }
            runtime::node& target = self.resolve();
            if (held_models* held = target.get_component<held_models>())
            {
                held->models.push_back(asset);
            }
            else
            {
                target.add_component(held_models{{asset}});
            }

            auto spawn = std::make_unique<script_host::state::model_spawn>();
            script_host::state::model_spawn* entry = spawn.get();
            entry->owner = owner->running;
            entry->on_spawned = on_spawned ? sol::object{*on_spawned} : sol::object{};
            const rendering_engine::gltf_asset* loaded = asset.get();
            entry->spawn = runtime::instantiate_gltf_when_ready(
                std::move(asset),
                target,
                [owner, entry, loaded](const std::vector<runtime::node*>&)
                {
                    if (!entry->on_spawned.valid() || entry->owner == nullptr || entry->owner->has_failed())
                    {
                        return;
                    }
                    sol::state_view lua{owner->lua};
                    std::vector<sol::object> args;
                    if (const std::optional<core::math::aabb> bounds = runtime::gltf_model_bounds(loaded->model))
                    {
                        args.push_back(sol::make_object(lua, bounds->min));
                        args.push_back(sol::make_object(lua, bounds->max));
                    }
                    runtime::lua_behavior* previous = owner->running;
                    owner->running = entry->owner;
                    std::string error;
                    const bool succeeded = owner->call_function(entry->on_spawned, args, error);
                    owner->running = previous;
                    if (!succeeded)
                    {
                        script_host::state::fail(*entry->owner, "a model's on_spawned", error);
                    }
                });
            owner->model_spawns.push_back(std::move(spawn));
        });
}
