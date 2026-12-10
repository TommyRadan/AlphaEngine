// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/content_chunks.hpp>

#include <algorithm>
#include <deque>

#include <assets/asset_database.hpp>
#include <core/os/os.hpp>

namespace assets
{
    namespace
    {
        bool valid_chunk_name(std::string_view name)
        {
            return !name.empty() && name != base_chunk &&
                   std::all_of(name.begin(),
                               name.end(),
                               [](char c)
                               { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-'; });
        }

        // The strings of the list @p key of @p entry into @p out; false when it is there and not a list of strings.
        bool read_strings(const nlohmann::json& entry, const char* key, std::vector<std::string>& out)
        {
            const auto found = entry.find(key);
            if (found == entry.end())
            {
                return true;
            }
            if (!found->is_array())
            {
                return false;
            }
            for (const nlohmann::json& item : *found)
            {
                if (!item.is_string())
                {
                    return false;
                }
                out.push_back(item.get<std::string>());
            }
            return true;
        }

        const content_chunk* find_chunk(const std::vector<content_chunk>& chunks, std::string_view name)
        {
            for (const content_chunk& chunk : chunks)
            {
                if (chunk.name == name)
                {
                    return &chunk;
                }
            }
            return nullptr;
        }

        // Whether @p path is under the directory @p directory (a path prefix ending at a separator).
        bool under(std::string_view path, std::string directory)
        {
            if (!directory.empty() && directory.back() != '/')
            {
                directory += '/';
            }
            return path.starts_with(directory);
        }

        // Whether @p path is the engine's or a plugin's asset, which stays in the base.
        bool prefixed(std::string_view path)
        {
            return path.find(":/") != std::string_view::npos;
        }
    } // namespace

    std::optional<std::vector<content_chunk>> parse_content_chunks(const nlohmann::json& list, std::string& error)
    {
        if (!list.is_array())
        {
            error = "\"chunks\" is not a list";
            return std::nullopt;
        }
        std::vector<content_chunk> chunks;
        for (const nlohmann::json& entry : list)
        {
            if (!entry.is_object())
            {
                error = "a chunk is not an object";
                return std::nullopt;
            }
            content_chunk chunk;
            const auto name = entry.find("name");
            if (name == entry.end() || !name->is_string() || !valid_chunk_name(name->get<std::string>()))
            {
                error = "a chunk's \"name\" is missing, \"base\" or not of lowercase letters, digits, _ and -";
                return std::nullopt;
            }
            chunk.name = name->get<std::string>();
            if (find_chunk(chunks, chunk.name) != nullptr)
            {
                error = "the chunk '" + chunk.name + "' is named twice";
                return std::nullopt;
            }
            if (!read_strings(entry, "requires", chunk.required) ||
                !read_strings(entry, "directories", chunk.directories) ||
                !read_strings(entry, "labels", chunk.labels) || !read_strings(entry, "scenes", chunk.scenes))
            {
                error = "the chunk '" + chunk.name +
                        "' has a \"requires\", \"directories\", \"labels\" or \"scenes\" that is not a list of strings";
                return std::nullopt;
            }
            for (const std::string& required : chunk.required)
            {
                if (required != base_chunk && find_chunk(chunks, required) == nullptr)
                {
                    error = "the chunk '" + chunk.name + "' requires '" + required + "', which no earlier chunk is";
                    return std::nullopt;
                }
            }
            if (const auto ships = entry.find("ships"); ships != entry.end())
            {
                if (!ships->is_boolean())
                {
                    error = "the chunk '" + chunk.name + "' has a \"ships\" that is not true or false";
                    return std::nullopt;
                }
                chunk.ships = ships->get<bool>();
            }
            chunks.push_back(std::move(chunk));
        }
        return chunks;
    }

    nlohmann::json to_json(const std::vector<content_chunk>& chunks)
    {
        nlohmann::json list = nlohmann::json::array();
        for (const content_chunk& chunk : chunks)
        {
            list.push_back({{"name", chunk.name},
                            {"requires", chunk.required},
                            {"ships", chunk.ships},
                            {"directories", chunk.directories},
                            {"labels", chunk.labels},
                            {"scenes", chunk.scenes}});
        }
        return list;
    }

    std::set<std::string> chunk_closure(const std::vector<content_chunk>& chunks, std::string_view chunk)
    {
        std::set<std::string> closure{std::string{base_chunk}};
        std::deque<std::string> pending{std::string{chunk}};
        while (!pending.empty())
        {
            const std::string name = std::move(pending.front());
            pending.pop_front();
            if (!closure.insert(name).second && name != base_chunk)
            {
                continue;
            }
            if (const content_chunk* found = find_chunk(chunks, name))
            {
                pending.insert(pending.end(), found->required.begin(), found->required.end());
            }
        }
        return closure;
    }

    std::map<std::string, std::string> assign_chunks(const std::vector<asset_record>& records,
                                                     const std::map<std::string, std::set<std::string>>& references,
                                                     const std::vector<content_chunk>& chunks)
    {
        std::map<std::string, std::string> chunk_of;
        // Directory and label rules first, in the chunks' order.
        for (const asset_record& record : records)
        {
            if (prefixed(record.path))
            {
                continue;
            }
            for (const content_chunk& chunk : chunks)
            {
                const bool by_directory = std::any_of(chunk.directories.begin(),
                                                      chunk.directories.end(),
                                                      [&](const std::string& d) { return under(record.path, d); });
                const bool by_label = std::any_of(
                    chunk.labels.begin(),
                    chunk.labels.end(),
                    [&](const std::string& label)
                    { return std::find(record.labels.begin(), record.labels.end(), label) != record.labels.end(); });
                if (by_directory || by_label)
                {
                    chunk_of.emplace(record.path, chunk.name);
                    break;
                }
            }
        }
        // Then what each chunk's scenes reach that is not placed yet, the chunks in order.
        std::set<std::string> known;
        for (const asset_record& record : records)
        {
            known.insert(record.path);
        }
        for (const content_chunk& chunk : chunks)
        {
            std::deque<std::string> pending(chunk.scenes.begin(), chunk.scenes.end());
            std::set<std::string> visited;
            while (!pending.empty())
            {
                const std::string path = std::move(pending.front());
                pending.pop_front();
                if (!visited.insert(path).second || !known.contains(path) || prefixed(path))
                {
                    continue;
                }
                const auto placed = chunk_of.find(path);
                if (placed != chunk_of.end() && placed->second != chunk.name)
                {
                    continue;
                }
                chunk_of.emplace(path, chunk.name);
                if (const auto refs = references.find(path); refs != references.end())
                {
                    pending.insert(pending.end(), refs->second.begin(), refs->second.end());
                }
            }
        }
        for (const asset_record& record : records)
        {
            chunk_of.emplace(record.path, std::string{base_chunk});
        }
        return chunk_of;
    }

    std::vector<chunk_reference_error>
    check_chunk_references(const std::map<std::string, std::set<std::string>>& references,
                           const std::map<std::string, std::string>& chunk_of,
                           const std::vector<content_chunk>& chunks,
                           const std::set<std::string>& checked_at_run_time)
    {
        std::vector<chunk_reference_error> errors;
        for (const auto& [from, targets] : references)
        {
            const auto from_chunk = chunk_of.find(from);
            if (from_chunk == chunk_of.end() || checked_at_run_time.contains(from))
            {
                continue;
            }
            const std::set<std::string> allowed = chunk_closure(chunks, from_chunk->second);
            for (const std::string& to : targets)
            {
                const auto to_chunk = chunk_of.find(to);
                if (to_chunk != chunk_of.end() && !allowed.contains(to_chunk->second))
                {
                    errors.push_back(chunk_reference_error{from, from_chunk->second, to, to_chunk->second});
                }
            }
        }
        return errors;
    }

    std::filesystem::path chunk_root(const std::filesystem::path& content, std::string_view chunk)
    {
        if (chunk == base_chunk || chunk.empty())
        {
            return content;
        }
        const std::string name = core::os::path_to_utf8(content.filename());
        constexpr std::string_view archive = ".apak";
        if (name.ends_with(archive))
        {
            return content.parent_path() / core::os::utf8_path(name.substr(0, name.size() - archive.size()) + "." +
                                                               std::string{chunk} + std::string{archive});
        }
        return content.parent_path() / core::os::utf8_path(name + "." + std::string{chunk});
    }
} // namespace assets
