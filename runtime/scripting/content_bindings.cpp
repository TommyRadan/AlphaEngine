// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file content_bindings.cpp
 * @brief The @c content table: the project's content chunks, which are
 *        installed, owned and mounted, and mounting one
 *        (runtime/scripting/lua_behavior.hpp lists the API).
 */

#define LOG_CATEGORY "script"

#include <runtime/scripting/lua_state.hpp>

#include <string>

#include <runtime/content_chunks.hpp>
#include <runtime/engine_services.hpp>

namespace
{
    using runtime::scripting::raise;

    // The engine's content chunks; an error when the host has none.
    runtime::content_chunks& chunks_of(const runtime::script_host::state& host)
    {
        if (host.services == nullptr || host.services->content == nullptr)
        {
            raise("there are no content chunks to ask about");
        }
        return *host.services->content;
    }
} // namespace

void runtime::scripting::bind_content(script_host::state& host)
{
    const script_host::state* owner = &host;
    sol::table table = host.lua.create_named_table("content");
    // content.chunks(): every chunk the project names, in its order, each {name, requires, ships, installed,
    // owned, mounted}.
    table["chunks"] = [owner](sol::this_state state)
    {
        const runtime::content_chunks& chunks = chunks_of(*owner);
        sol::state_view lua{state};
        sol::table out = lua.create_table(static_cast<int>(chunks.chunks().size()), 0);
        int index = 1;
        for (const runtime::chunk_state& chunk : chunks.chunks())
        {
            sol::table entry = lua.create_table(0, 6);
            entry["name"] = chunk.name;
            sol::table required = lua.create_table(static_cast<int>(chunk.required.size()), 0);
            for (std::size_t i = 0; i < chunk.required.size(); ++i)
            {
                required[i + 1] = chunk.required[i];
            }
            entry["requires"] = required;
            entry["ships"] = chunk.ships;
            entry["installed"] = chunk.installed;
            entry["owned"] = chunks.is_owned(chunk.name);
            entry["mounted"] = chunk.mounted;
            out[index++] = entry;
        }
        return out;
    };
    // content.is_installed(name): whether the chunk's content is beside the game's.
    table["is_installed"] = [owner](const std::string& name) { return chunks_of(*owner).is_installed(name); };
    // content.is_owned(name): whether the player owns the chunk.
    table["is_owned"] = [owner](const std::string& name) { return chunks_of(*owner).is_owned(name); };
    // content.is_mounted(name): whether the chunk's files and assets are readable.
    table["is_mounted"] = [owner](const std::string& name) { return chunks_of(*owner).is_mounted(name); };
    // content.version(): the version the base content is at, patched; nil when it names none.
    table["version"] = [owner](sol::this_state state)
    {
        const std::string& version = chunks_of(*owner).version();
        sol::state_view lua{state};
        return version.empty() ? sol::make_object(lua, sol::lua_nil) : sol::make_object(lua, version);
    };
    // content.mount(name): mounts the chunk, then "chunk_mounted" is emitted; true, or false and the reason.
    table["mount"] = [owner](const std::string& name, sol::this_state state)
    {
        std::string error;
        const bool mounted = chunks_of(*owner).mount(name, &error);
        sol::state_view lua{state};
        return std::make_tuple(mounted, mounted ? sol::make_object(lua, sol::lua_nil) : sol::make_object(lua, error));
    };
}
