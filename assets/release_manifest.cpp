// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/release_manifest.hpp>

#include <cstddef>
#include <system_error>
#include <vector>

#include <nlohmann/json.hpp>

#include <core/os/os.hpp>
#include <core/sha256.hpp>

namespace assets
{
    namespace
    {
        constexpr std::string_view k_format = "alphaengine.release";
        constexpr int k_version = 1;

        bool is_hex_digest(const std::string& text)
        {
            if (text.size() != 64)
            {
                return false;
            }
            for (const char c : text)
            {
                if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')))
                {
                    return false;
                }
            }
            return true;
        }
    } // namespace

    bool valid_content_version(std::string_view version) noexcept
    {
        if (version.empty() || version.size() > 64)
        {
            return false;
        }
        for (const char c : version)
        {
            const bool allowed = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                                 c == '.' || c == '_' || c == '-';
            if (!allowed)
            {
                return false;
            }
        }
        return true;
    }

    std::string patch_archive_name(std::string_view chunk, std::string_view version)
    {
        std::string name = "content.";
        if (!chunk.empty() && chunk != "base")
        {
            name.append(chunk).append(".");
        }
        name.append("patch.").append(version).append(".apak");
        return name;
    }

    std::optional<content_patch_info> read_content_patch_info(std::string_view asset_manifest_text)
    {
        const nlohmann::json document = nlohmann::json::parse(asset_manifest_text, nullptr, false);
        if (!document.is_object())
        {
            return std::nullopt;
        }
        const auto patch = document.find(content_patch_key);
        if (patch == document.end() || !patch->is_object())
        {
            return std::nullopt;
        }
        content_patch_info info;
        for (const auto& [key, field] : {std::pair{"content_version", &info.content_version},
                                         std::pair{"base_version", &info.base_version},
                                         std::pair{"chunk", &info.chunk}})
        {
            const auto value = patch->find(key);
            if (value == patch->end() || !value->is_string())
            {
                return std::nullopt;
            }
            *field = value->get<std::string>();
        }
        if (!valid_content_version(info.content_version) || !valid_content_version(info.base_version))
        {
            return std::nullopt;
        }
        return info;
    }

    std::optional<std::map<std::string, release_entry>> release_entries_of(const std::filesystem::path& root)
    {
        std::map<std::string, release_entry> entries;
        std::error_code ec;
        if (!std::filesystem::is_directory(root, ec))
        {
            return entries;
        }
        for (auto it = std::filesystem::recursive_directory_iterator{root, ec};
             !ec && it != std::filesystem::recursive_directory_iterator{};
             it.increment(ec))
        {
            if (!it->is_regular_file(ec))
            {
                continue;
            }
            std::vector<std::byte> bytes;
            if (!core::os::read_file(it->path(), bytes))
            {
                return std::nullopt;
            }
            core::sha256 hash;
            hash.update(bytes.data(), bytes.size());
            entries.emplace(core::os::generic_path_to_utf8(it->path().lexically_relative(root)),
                            release_entry{bytes.size(), core::sha256::to_hex(hash.finish())});
        }
        if (ec)
        {
            return std::nullopt;
        }
        return entries;
    }

    std::string to_json_text(const release_manifest& manifest)
    {
        nlohmann::ordered_json document;
        document["format"] = k_format;
        document["version"] = k_version;
        document["content_version"] = manifest.content_version;
        nlohmann::ordered_json chunks = nlohmann::ordered_json::object();
        for (const auto& [chunk, entries] : manifest.chunks)
        {
            nlohmann::ordered_json files = nlohmann::ordered_json::object();
            for (const auto& [path, entry] : entries)
            {
                files[path] = {{"size", entry.size}, {"sha256", entry.sha256}};
            }
            chunks[chunk] = std::move(files);
        }
        document["chunks"] = std::move(chunks);
        return document.dump(4) + "\n";
    }

    std::optional<release_manifest> parse_release_manifest(std::string_view text, std::string& error)
    {
        const nlohmann::json document = nlohmann::json::parse(text, nullptr, false);
        if (!document.is_object() || document.value("format", std::string{}) != k_format)
        {
            error = "not a release manifest";
            return std::nullopt;
        }
        if (!document.contains("version") || !document["version"].is_number_integer() ||
            document["version"].get<int>() != k_version)
        {
            error = "a release manifest of a version this build does not read";
            return std::nullopt;
        }
        release_manifest manifest;
        if (const auto version = document.find("content_version"); version != document.end())
        {
            if (!version->is_string() ||
                (!version->get<std::string>().empty() && !valid_content_version(version->get<std::string>())))
            {
                error = "content_version is not a content version";
                return std::nullopt;
            }
            manifest.content_version = version->get<std::string>();
        }
        const auto chunks = document.find("chunks");
        if (chunks == document.end() || !chunks->is_object())
        {
            error = "chunks is not an object";
            return std::nullopt;
        }
        for (const auto& [chunk, files] : chunks->items())
        {
            if (!files.is_object())
            {
                error = "the chunk '" + chunk + "' is not an object";
                return std::nullopt;
            }
            std::map<std::string, release_entry>& entries = manifest.chunks[chunk];
            for (const auto& [path, file] : files.items())
            {
                if (!file.is_object() || !file.contains("size") || !file["size"].is_number_unsigned() ||
                    !file.contains("sha256") || !file["sha256"].is_string() ||
                    !is_hex_digest(file["sha256"].get<std::string>()))
                {
                    error = "'" + path;
                    error += "' of the chunk '";
                    error += chunk;
                    error += "' needs a size and a sha256";
                    return std::nullopt;
                }
                entries.emplace(path, release_entry{file["size"].get<std::uint64_t>(), file["sha256"]});
            }
        }
        return manifest;
    }
} // namespace assets
