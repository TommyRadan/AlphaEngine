// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file scene_bindings.cpp
 * @brief The @c scenes and @c prefab tables: loading and unloading scene
 *        files and instantiating prefabs from scripts
 *        (runtime/scripting/lua_behavior.hpp lists the API).
 *
 * A scene load replaces or adds whole scenes, which may be in the middle of
 * a walk when a hook asks for it, so it is queued and run by a system after
 * the frame's update (@ref runtime::script_host::state::apply_scene_loads),
 * which then emits @c "scene_loaded". An asynchronous load
 * (@c scenes.load_async) is the scene manager's
 * (@c runtime::scene_manager::load_async), which reads and parses it over
 * frames and instantiates it in its own system; the script polls the
 * @c scene_loading it is handed. A prefab instance is made at once:
 * @c runtime::instantiate_prefab may run inside a walk, linking the new
 * nodes at the scene's next drain.
 */

#define LOG_CATEGORY "script"

#include <runtime/scripting/lua_state.hpp>

#include <filesystem>
#include <optional>
#include <string>
#include <tuple>
#include <utility>

#include <assets/asset_database.hpp>
#include <core/guid.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <core/vfs/vfs.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/lighting_bake.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scene_serializer.hpp>

namespace
{
    using runtime::scripting::make_node_ref;
    using runtime::scripting::node_ref;
    using runtime::scripting::raise;
    using runtime::scripting::scene_ref;

    // The engine's scene manager; an error when the host has none.
    runtime::scene_manager& scenes_of(const runtime::script_host::state& host)
    {
        if (host.services == nullptr || host.services->scenes == nullptr)
        {
            raise("there is no scene manager to load scenes with");
        }
        return *host.services->scenes;
    }

    scene_ref ref_of(runtime::scene& scene)
    {
        return scene_ref{scene.root.handle()};
    }

    // Raises an error unless @p reference names a file a scene or prefab load can read: a GUID the asset database
    // knows, or a path the VFS (or the database, for cooked content) has. @p what names the asset in the message.
    void require_readable(const runtime::script_host::state& host, const std::string& reference, const char* what)
    {
        const assets::asset_database* database = host.services != nullptr ? host.services->asset_database : nullptr;
        if (const std::optional<core::guid> id = core::guid::parse(reference))
        {
            if (database == nullptr || !database->path_of(*id).has_value())
            {
                raise(std::string{"there is no "} + what + " with the GUID " + reference);
            }
            return;
        }
        if (reference.empty())
        {
            raise(std::string{"a "} + what + " is named by its path or GUID, not an empty string");
        }
        if ((database == nullptr || database->find(reference) == nullptr) &&
            !core::default_vfs().exists(core::os::utf8_path(reference)))
        {
            raise(std::string{"there is no "} + what + " file '" + reference + "'");
        }
    }

    // What scenes.load_async hands a script: the load, and the host whose scene manager loads it.
    struct scene_loading_ref
    {
        runtime::scene_load load;
        runtime::script_host::state* owner{nullptr};
    };

    void bind_scene_loading(sol::table& types)
    {
        sol::usertype<scene_loading_ref> type =
            types.new_usertype<scene_loading_ref>("scene_loading", sol::no_constructor);
        type["done"] = sol::readonly_property([](const scene_loading_ref& self) { return self.load.done(); });
        type["failed"] = sol::readonly_property([](const scene_loading_ref& self) { return self.load.failed(); });
        type["error"] = sol::readonly_property(
            [](const scene_loading_ref& self) -> sol::optional<std::string>
            {
                if (!self.load.failed())
                {
                    return sol::nullopt;
                }
                return self.load.error();
            });
        type["progress"] = sol::readonly_property([](const scene_loading_ref& self) { return self.load.progress(); });
        type["files_read"] =
            sol::readonly_property([](const scene_loading_ref& self) { return self.load.files_read(); });
        type["files_total"] =
            sol::readonly_property([](const scene_loading_ref& self) { return self.load.files_total(); });
        type["name"] = sol::readonly_property([](const scene_loading_ref& self)
                                              { return std::string{self.load.scene_name().view()}; });
        type["scene"] = sol::readonly_property(
            [](const scene_loading_ref& self) -> sol::optional<scene_ref>
            {
                if (!self.load.done() || self.load.failed() || self.owner->services == nullptr ||
                    self.owner->services->scenes == nullptr)
                {
                    return sol::nullopt;
                }
                runtime::scene* scene = self.owner->services->scenes->find(self.load.scene_name());
                if (scene == nullptr)
                {
                    return sol::nullopt;
                }
                return ref_of(*scene);
            });
    }

    // The scene a script's call is about: @p which, a scene or the name of a loaded one.
    runtime::scene* scene_named(runtime::scene_manager& scenes, const sol::object& which)
    {
        if (which.is<scene_ref>())
        {
            return &which.as<scene_ref>().resolve();
        }
        if (which.get_type() == sol::type::string)
        {
            return scenes.find(core::string_id{which.as<std::string>()});
        }
        raise("a scene is named by a scene or by the name it was loaded under");
    }
} // namespace

void runtime::script_host::state::apply_scene_loads()
{
    if (scene_loads.empty() || services == nullptr || services->scenes == nullptr)
    {
        scene_loads.clear();
        return;
    }
    // Swapped out first: a scene_loaded listener may ask for another load, which waits for the next frame.
    std::vector<scene_load> pending;
    pending.swap(scene_loads);
    scene_manager& scenes = *services->scenes;
    for (const scene_load& request : pending)
    {
        runtime::scene* loaded = load_scene_reference(scenes, request.reference, request.additive);
        if (loaded == nullptr)
        {
            LOG_ERR("scenes.load('%s') failed; the error above has the reason", request.reference.c_str());
            continue;
        }
        sol::table payload = lua.create_table();
        payload["name"] = std::string{scenes.name_of(*loaded).view()};
        payload["reference"] = request.reference;
        payload["additive"] = request.additive;
        payload["scene"] = ref_of(*loaded);
        emit("scene_loaded", payload);
    }
}

void runtime::scripting::bind_scenes(script_host::state& host)
{
    script_host::state* owner = &host;
    sol::state& lua = host.lua;

    sol::table types = lua.registry()["alphaengine.script_types"];
    sol::usertype<scene_ref> scene_type = types["scene"];
    scene_type["name"] = sol::readonly_property(
        [owner](const scene_ref& self)
        {
            runtime::scene& scene = self.resolve();
            return std::string{scenes_of(*owner).name_of(scene).view()};
        });
    // The file the scene was loaded from, as a VFS path, or nil for a scene built in code.
    scene_type["source"] = sol::readonly_property(
        [](const scene_ref& self) -> sol::optional<std::string>
        {
            const std::filesystem::path& path = self.resolve().source_path();
            if (path.empty())
            {
                return sol::nullopt;
            }
            return core::os::path_to_utf8(path);
        });
    scene_type["enabled"] = sol::property(
        [owner](const scene_ref& self) { return scenes_of(*owner).is_enabled(self.resolve()); },
        [owner](const scene_ref& self, bool enabled) { scenes_of(*owner).set_enabled(self.resolve(), enabled); });

    // Bakes the scene's lightmaps now, on the GPU (runtime/lighting_bake.hpp),
    // with the options a table names; returns the lightmaps written, then the
    // irradiance volumes, or nil and the reason.
    scene_type["bake_lighting"] = runtime::scripting::function_member(
        lua,
        [](const scene_ref& self,
           sol::optional<sol::table> settings,
           sol::this_state state) -> std::tuple<sol::object, sol::optional<std::string>>
        {
            runtime::lighting_bake_options options;
            sol::state_view view{state};
            if (settings)
            {
                // Each count read as an integer within its bounds, so a
                // negative or huge one is an error rather than a wrapped value.
                std::string bad;
                // A string key, so every lookup is one instantiation (a
                // literal's array type makes one per length, which GCC's
                // optimiser misreads as out of bounds).
                const auto count = [&](const std::string& key, uint32_t fallback, int64_t low, int64_t high)
                {
                    const sol::object value = (*settings)[key];
                    if (value.get_type() == sol::type::lua_nil)
                    {
                        return fallback;
                    }
                    if (!value.is<int64_t>())
                    {
                        bad = key + " must be an integer";
                        return fallback;
                    }
                    const auto number = value.as<int64_t>();
                    if (number < low || number > high)
                    {
                        bad = key + " must be from " + std::to_string(low) + " to " + std::to_string(high);
                        return fallback;
                    }
                    return static_cast<uint32_t>(number);
                };
                const auto text = [&](const std::string& key, const std::string& fallback)
                {
                    const sol::object value = (*settings)[key];
                    if (value.get_type() == sol::type::lua_nil)
                    {
                        return fallback;
                    }
                    if (!value.is<std::string>())
                    {
                        bad = key + " must be a string";
                        return fallback;
                    }
                    return value.as<std::string>();
                };
                options.directory = text("directory", options.directory);
                options.name = text("name", options.name);
                options.resolution = count("resolution", options.resolution, 1, 4096);
                if (const sol::object density = (*settings)[std::string{"texels_per_unit"}];
                    density.get_type() != sol::type::lua_nil)
                {
                    if (density.is<float>())
                    {
                        options.texels_per_unit = density.as<float>();
                    }
                    else
                    {
                        bad = "texels_per_unit must be a number";
                    }
                }
                options.trace.samples = count("samples", options.trace.samples, 1, 65536);
                options.trace.samples_per_pass = count("samples_per_pass", options.trace.samples_per_pass, 1, 64);
                options.trace.bounces = count("bounces", options.trace.bounces, 0, 16);
                options.trace.seed = count("seed", options.trace.seed, 0, 0xFFFFFFFFll);
                if (!(options.texels_per_unit > 0.0f && options.texels_per_unit <= 1024.0f))
                {
                    bad = "texels_per_unit must be above 0 and at most 1024";
                }
                if (!bad.empty())
                {
                    return {sol::make_object(view, sol::lua_nil), bad};
                }
            }
            std::string error;
            const std::optional<runtime::lighting_bake_result> baked =
                runtime::bake_lighting(self.resolve(), options, error);
            if (!baked.has_value())
            {
                return {sol::make_object(view, sol::lua_nil), error};
            }
            sol::table written = view.create_table();
            for (const std::string& path : baked->lightmaps)
            {
                written.add(path);
            }
            for (const std::string& path : baked->volumes)
            {
                written.add(path);
            }
            return {sol::make_object(view, written), sol::nullopt};
        });

    sol::table scenes = lua.create_named_table("scenes");
    scenes["load"] = [owner](const std::string& reference, sol::optional<sol::table> options)
    {
        scenes_of(*owner);
        require_readable(*owner, reference, "scene");
        const bool additive = options ? options->get_or("additive", false) : false;
        owner->scene_loads.push_back(script_host::state::scene_load{reference, additive});
    };
    bind_scene_loading(types);
    scenes["load_async"] = [owner](const std::string& reference, sol::optional<sol::table> options)
    {
        runtime::scene_manager& manager = scenes_of(*owner);
        require_readable(*owner, reference, "scene");
        const bool additive = options ? options->get_or("additive", false) : false;
        return scene_loading_ref{manager.load_async(reference, additive ? load_mode::additive : load_mode::single),
                                 owner};
    };
    scenes["unload"] = [owner](const sol::object& which)
    {
        runtime::scene_manager& manager = scenes_of(*owner);
        runtime::scene* scene = scene_named(manager, which);
        return scene != nullptr && manager.unload(*scene);
    };
    scenes["active"] = [owner] { return ref_of(scenes_of(*owner).active_scene()); };
    scenes["set_active"] = [owner](const scene_ref& scene) { scenes_of(*owner).set_active_scene(scene.resolve()); };
    scenes["persistent"] = [owner] { return ref_of(scenes_of(*owner).persistent_scene()); };
    scenes["find"] = [owner](const std::string& name) -> sol::optional<scene_ref>
    {
        runtime::scene* scene = scenes_of(*owner).find(core::string_id{name});
        if (scene == nullptr)
        {
            return sol::nullopt;
        }
        return ref_of(*scene);
    };
    scenes["loaded"] = [owner](sol::this_state state)
    {
        runtime::scene_manager& manager = scenes_of(*owner);
        sol::table list = sol::state_view{state}.create_table();
        for (std::size_t index = 0; index < manager.scene_count(); ++index)
        {
            list.add(ref_of(manager.scene_at(index)));
        }
        return list;
    };

    sol::table prefab = lua.create_named_table("prefab");
    prefab["instantiate"] = [owner](const std::string& reference, sol::optional<node_ref> parent)
    {
        require_readable(*owner, reference, "prefab");
        runtime::node* under = parent ? &parent->resolve() : nullptr;
        if (under == nullptr && owner->running != nullptr)
        {
            // The calling script's scene, so a spawner in a level spawns into that level.
            if (runtime::scene* own = owner->running->owner().scene())
            {
                under = &own->root;
            }
        }
        if (under == nullptr)
        {
            under = &scenes_of(*owner).active_scene().root;
        }
        if (under->scene() == nullptr)
        {
            raise("a prefab is instantiated under a node of a scene");
        }
        runtime::node* instance = runtime::instantiate_prefab(reference, *under);
        if (instance == nullptr)
        {
            raise("prefab '" + reference + "' could not be instantiated (the log has the reason)");
        }
        return make_node_ref(*instance);
    };
}
