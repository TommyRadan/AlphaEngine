// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/gpu/shader_library.hpp>
#include <rendering_engine/gpu/shader_library_generators.hpp>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>

#include <core/log.hpp>
#include <core/vfs/vfs.hpp>

namespace rendering_engine::gpu::shader_library
{
    namespace
    {
        // Generated from the C++ binding table, so it must never come
        // from anywhere but the registry built with the binary.
        bool is_generated(std::string_view path)
        {
            return path == "include/bindings.hlsli";
        }

        struct embedded_entry
        {
            std::string_view path;
            std::string_view source;
        };

        // The registry, sorted by path once so lookups binary-search.
        const std::vector<embedded_entry>& embedded_index()
        {
            static const std::vector<embedded_entry> index = []
            {
                std::size_t count = 0;
                const detail::shader_registry_entry* entries = detail::embedded_shaders(count);
                std::vector<embedded_entry> result;
                result.reserve(count);
                for (std::size_t i = 0; i < count; ++i)
                {
                    result.push_back(
                        {std::string_view{entries[i].path}, std::string_view{entries[i].source, entries[i].size}});
                }
                std::sort(result.begin(),
                          result.end(),
                          [](const embedded_entry& a, const embedded_entry& b) { return a.path < b.path; });
                return result;
            }();
            return index;
        }

        const embedded_entry* find_embedded(std::string_view path)
        {
            const auto& index = embedded_index();
            const auto it =
                std::lower_bound(index.begin(),
                                 index.end(),
                                 path,
                                 [](const embedded_entry& entry, std::string_view key) { return entry.path < key; });
            if (it == index.end() || it->path != path)
            {
                return nullptr;
            }
            return &*it;
        }

        // Text read from the VFS or the override root is kept for the
        // process so the returned views stay valid; refresh moves an
        // entry's map node to retired (a node handle keeps the string where
        // it is), so a view taken before the file was re-read still points
        // at live text.
        using file_map = std::map<std::string, std::string, std::less<>>;

        // What a path's asset shader looked like when last seen: present
        // or not, and its modification time.
        struct asset_stamp
        {
            bool present{false};
            std::optional<std::filesystem::file_time_type> time;

            friend bool operator==(const asset_stamp& a, const asset_stamp& b) = default;
        };

        // A generator register_generator added: the shader ending it serves,
        // the ending of the asset it generates from in its place, and the
        // generator.
        struct generator_entry
        {
            std::string shader_ending;
            std::string source_ending;
            shader_generator generate;
        };

        struct library_state
        {
            std::vector<generator_entry> generators;
            file_map asset_files;
            std::vector<file_map::node_type> retired;
            // Every path looked up for an asset, so changed_asset_paths can
            // tell an edit, a removal or an addition apart from no change.
            std::map<std::string, asset_stamp, std::less<>> asset_stamps;
#if defined(ALPHAENGINE_TOOLS)
            bool override_resolved{false};
            std::filesystem::path override_root;
            bool override_announced{false};
            file_map override_files;
#endif
        };

        library_state& state()
        {
            static library_state instance;
            return instance;
        }

        // Guards the library's state: its lookups fill caches, and compiles call them from several threads at once.
        // Recursive, since a generator a lookup runs may look shaders up itself.
        std::recursive_mutex& state_mutex()
        {
            static std::recursive_mutex mutex;
            return mutex;
        }

        // The generator that serves path, or null.
        const generator_entry* find_generator(std::string_view path)
        {
            for (const generator_entry& entry : state().generators)
            {
                if (path.size() > entry.shader_ending.size() && path.ends_with(entry.shader_ending))
                {
                    return &entry;
                }
            }
            return nullptr;
        }

        // The library path of the asset path's text comes from: its own,
        // or, for a generated shader, its source's.
        std::string asset_file(std::string_view path)
        {
            const generator_entry* generator = find_generator(path);
            if (generator == nullptr)
            {
                return std::string{path};
            }
            std::string source{path.substr(0, path.size() - generator->shader_ending.size())};
            source += generator->source_ending;
            return source;
        }

        std::string asset_path(std::string_view path)
        {
            std::string virtual_path{asset_directory};
            virtual_path += asset_file(path);
            return virtual_path;
        }

        asset_stamp stamp_asset(const std::string& virtual_path)
        {
            const core::vfs& files = core::default_vfs();
            asset_stamp stamp{};
            stamp.present = files.mounted(virtual_path);
            if (stamp.present)
            {
                stamp.time = files.last_write_time(virtual_path);
            }
            return stamp;
        }

        // The asset shader's text for path, or nullptr when no mount holds
        // shaders/<path> (or, for a generated shader, its source). A file
        // that a mount holds but cannot be read is logged and treated as
        // absent; a source that does not generate throws.
        const std::string* asset_source(std::string_view path)
        {
            if (is_generated(path))
            {
                return nullptr;
            }
            library_state& library = state();
            if (const auto cached = library.asset_files.find(path); cached != library.asset_files.end())
            {
                return &cached->second;
            }

            const std::string virtual_path = asset_path(path);
            const asset_stamp stamp = stamp_asset(virtual_path);
            // The first sighting is the baseline changed_asset_paths
            // compares against; later lookups leave it to that poll.
            library.asset_stamps.try_emplace(std::string{path}, stamp);
            if (!stamp.present)
            {
                return nullptr;
            }

            std::string text;
            std::string error;
            if (!core::default_vfs().read_text_file(virtual_path, text, &error))
            {
                LOG_WRN("Shader library: cannot read the asset shader '%s' (%s)", virtual_path.c_str(), error.c_str());
                return nullptr;
            }
            if (const generator_entry* generator = find_generator(path); generator != nullptr)
            {
                text = generator->generate(asset_file(path), text);
                LOG_DBG("Shader library: '%.*s' is generated from the asset '%s'",
                        static_cast<int>(path.size()),
                        path.data(),
                        virtual_path.c_str());
            }
            else
            {
                LOG_DBG("Shader library: '%.*s' is the asset shader '%s'",
                        static_cast<int>(path.size()),
                        path.data(),
                        virtual_path.c_str());
            }
            return &library.asset_files.emplace(std::string{path}, std::move(text)).first->second;
        }

#if defined(ALPHAENGINE_TOOLS)
        bool disables_override(const char* value)
        {
            return value[0] == '\0' || std::strcmp(value, "0") == 0 || std::strcmp(value, "off") == 0 ||
                   std::strcmp(value, "false") == 0;
        }

        // The root is resolved lazily on the first lookup (environment
        // variable, else the build-time source directory);
        // set_override_root replaces it.
        void resolve_override_root()
        {
            library_state& library = state();
            if (library.override_resolved)
            {
                return;
            }
            library.override_resolved = true;

            if (const char* value = std::getenv("ALPHAENGINE_SHADER_DIR"); value != nullptr)
            {
                if (!disables_override(value))
                {
                    library.override_root = std::filesystem::path{value};
                }
                return;
            }
#if defined(ALPHAENGINE_SHADER_SOURCE_DIR)
            library.override_root = std::filesystem::path{ALPHAENGINE_SHADER_SOURCE_DIR};
#endif
        }

        // The on-disk text for path, or nullptr when the override root is
        // off or has no such file. A file that exists but cannot be read
        // is logged and treated as absent.
        const std::string* override_source(std::string_view path)
        {
            if (is_generated(path))
            {
                return nullptr;
            }
            resolve_override_root();
            library_state& library = state();
            if (library.override_root.empty())
            {
                return nullptr;
            }

            if (const auto cached = library.override_files.find(path); cached != library.override_files.end())
            {
                return &cached->second;
            }

            const std::filesystem::path file = library.override_root / std::filesystem::path{std::string{path}};
            std::error_code error;
            if (!std::filesystem::is_regular_file(file, error))
            {
                return nullptr;
            }

            std::ifstream in{file, std::ios::binary};
            if (!in)
            {
                LOG_WRN("Shader library: cannot read override '%s'; using the embedded copy", file.string().c_str());
                return nullptr;
            }
            std::string text{std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
            // The embedded copy's line endings, which a checkout with CRLF ones was read with as text: the shader
            // caches hash the text, so the two must agree for one to find what the other compiled.
            std::erase(text, '\r');

            if (!library.override_announced)
            {
                library.override_announced = true;
                LOG_INF("Shader library: reading shader overrides from %s", library.override_root.string().c_str());
            }
            return &library.override_files.emplace(std::string{path}, std::move(text)).first->second;
        }
#endif

        struct resolved_shader
        {
            std::string_view text;
            shader_origin from{shader_origin::none};
        };

        // The text and origin of path, by the order in the header comment.
        resolved_shader resolve(std::string_view path)
        {
            if (const std::string* text = asset_source(path); text != nullptr)
            {
                return {*text, shader_origin::asset};
            }
#if defined(ALPHAENGINE_TOOLS)
            if (const std::string* text = override_source(path); text != nullptr)
            {
                return {*text, shader_origin::override_file};
            }
#endif
            if (const embedded_entry* entry = find_embedded(path); entry != nullptr)
            {
                return {entry->source, shader_origin::embedded};
            }
            return {};
        }
    } // namespace

    std::string_view source(std::string_view path)
    {
        const std::lock_guard lock{state_mutex()};
        const resolved_shader found = resolve(path);
        if (found.from != shader_origin::none)
        {
            return found.text;
        }
        throw std::runtime_error{"shader_library: no shader named '" + std::string{path} + "'"};
    }

    bool contains(std::string_view path)
    {
        return origin(path) != shader_origin::none;
    }

    shader_origin origin(std::string_view path)
    {
        const std::lock_guard lock{state_mutex()};
        // A generated shader's source is looked for, not generated.
        if (!is_generated(path) && find_generator(path) != nullptr && stamp_asset(asset_path(path)).present)
        {
            return shader_origin::asset;
        }
        return resolve(path).from;
    }

    void register_generator(std::string_view shader_ending, std::string_view source_ending, shader_generator generate)
    {
        const std::lock_guard lock{state_mutex()};
        library_state& library = state();
        auto& generators = library.generators;
        generators.erase(std::remove_if(generators.begin(),
                                        generators.end(),
                                        [shader_ending](const generator_entry& entry)
                                        { return entry.shader_ending == shader_ending; }),
                         generators.end());
        if (generate)
        {
            generators.push_back({std::string{shader_ending}, std::string{source_ending}, std::move(generate)});
        }
        // The text read for such a path came from another generator, or
        // from a file of the shader's own name.
        for (auto file = library.asset_files.begin(); file != library.asset_files.end();)
        {
            const std::string& path = file->first;
            const auto next = std::next(file);
            if (path.size() > shader_ending.size() && std::string_view{path}.ends_with(shader_ending))
            {
                library.retired.push_back(library.asset_files.extract(file));
            }
            file = next;
        }
    }

    std::string asset_source_file(std::string_view path)
    {
        const std::lock_guard lock{state_mutex()};
        return asset_file(path);
    }

    std::vector<std::string_view> embedded_paths()
    {
        std::vector<std::string_view> paths;
        const auto& index = embedded_index();
        paths.reserve(index.size());
        for (const embedded_entry& entry : index)
        {
            paths.push_back(entry.path);
        }
        return paths;
    }

    void set_override_root(const std::filesystem::path& root)
    {
#if defined(ALPHAENGINE_TOOLS)
        const std::lock_guard lock{state_mutex()};
        library_state& library = state();
        library.override_resolved = true;
        library.override_root = root;
        library.override_announced = false;
        library.override_files.clear();
        library.asset_files.clear();
        library.asset_stamps.clear();
        library.retired.clear();
#else
        (void)root;
#endif
    }

    void refresh(std::string_view path)
    {
        const std::lock_guard lock{state_mutex()};
        library_state& library = state();
        if (const auto cached = library.asset_files.find(path); cached != library.asset_files.end())
        {
            library.retired.push_back(library.asset_files.extract(cached));
        }
#if defined(ALPHAENGINE_TOOLS)
        if (const auto cached = library.override_files.find(path); cached != library.override_files.end())
        {
            library.retired.push_back(library.override_files.extract(cached));
        }
#endif
    }

    std::vector<std::string> changed_asset_paths()
    {
        const std::lock_guard lock{state_mutex()};
        std::vector<std::string> changed;
        for (auto& [path, stamp] : state().asset_stamps)
        {
            const asset_stamp now = stamp_asset(asset_path(path));
            if (now != stamp)
            {
                stamp = now;
                changed.push_back(path);
            }
        }
        return changed;
    }

    const std::filesystem::path& override_root()
    {
#if defined(ALPHAENGINE_TOOLS)
        const std::lock_guard lock{state_mutex()};
        resolve_override_root();
        return state().override_root;
#else
        static const std::filesystem::path none;
        return none;
#endif
    }
} // namespace rendering_engine::gpu::shader_library
