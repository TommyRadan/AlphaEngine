// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/content_patches.hpp>

#include <algorithm>
#include <cstddef>
#include <system_error>

#include <nlohmann/json.hpp>

#include <assets/asset_database.hpp>
#include <core/os/os.hpp>
#include <core/vfs/archive.hpp>

namespace assets
{
    namespace
    {
        // The text of the asset manifest of the directory or archive @p root; std::nullopt when it holds none.
        std::optional<std::string> manifest_text(const std::filesystem::path& root)
        {
            std::error_code ec;
            if (std::filesystem::is_regular_file(root, ec))
            {
                const core::archive_mount mount{root};
                std::vector<std::byte> bytes;
                std::string error;
                if (!mount.valid() || !mount.read(std::string{asset_manifest_name}, bytes, error))
                {
                    return std::nullopt;
                }
                return std::string{reinterpret_cast<const char*>(bytes.data()), bytes.size()};
            }
            std::string text;
            if (!core::os::read_text_file(root / std::filesystem::path{asset_manifest_name}, text))
            {
                return std::nullopt;
            }
            return text;
        }

        // The name of @p root without the archive extension, which its patches' names start with.
        std::string stem_of(const std::filesystem::path& root)
        {
            std::string name = core::os::path_to_utf8(root.filename());
            if (name.ends_with(core::archive_extension))
            {
                name.resize(name.size() - core::archive_extension.size());
            }
            return name;
        }
    } // namespace

    std::optional<std::string> manifest_content_version(const std::filesystem::path& root)
    {
        const std::optional<std::string> text = manifest_text(root);
        if (!text.has_value())
        {
            return std::nullopt;
        }
        const nlohmann::json document = nlohmann::json::parse(*text, nullptr, false);
        if (!document.is_object())
        {
            return std::nullopt;
        }
        const auto version = document.find("content_version");
        if (version == document.end() || !version->is_string() || version->get<std::string>().empty())
        {
            return std::nullopt;
        }
        return version->get<std::string>();
    }

    content_patch_chain
    chain_content_patches(const std::filesystem::path& root, std::string_view chunk, std::string version)
    {
        content_patch_chain chain;
        chain.version = std::move(version);
        const std::string lead = stem_of(root) + ".patch.";
        std::vector<std::filesystem::path> files;
        std::error_code ec;
        for (auto it = std::filesystem::directory_iterator{root.parent_path().empty() ? "." : root.parent_path(), ec};
             !ec && it != std::filesystem::directory_iterator{};
             it.increment(ec))
        {
            const std::string name = core::os::path_to_utf8(it->path().filename());
            if (name.starts_with(lead) && name.ends_with(core::archive_extension) && it->is_regular_file(ec))
            {
                files.push_back(it->path());
            }
        }
        std::sort(files.begin(), files.end());

        std::vector<content_patch> candidates;
        for (const std::filesystem::path& file : files)
        {
            const std::optional<std::string> text = manifest_text(file);
            std::optional<content_patch_info> info =
                text.has_value() ? read_content_patch_info(*text) : std::optional<content_patch_info>{};
            if (!info.has_value())
            {
                chain.refused.emplace_back(file, "it is no content patch");
            }
            else if (info->chunk != chunk)
            {
                chain.refused.emplace_back(file, "it patches the chunk '" + info->chunk + "'");
            }
            else
            {
                candidates.push_back(content_patch{file, std::move(*info)});
            }
        }
        // From the root's version, the patch made from it, then the one made from that, ...
        while (!chain.version.empty())
        {
            const auto next =
                std::find_if(candidates.begin(),
                             candidates.end(),
                             [&](const content_patch& patch) { return patch.info.base_version == chain.version; });
            if (next == candidates.end())
            {
                break;
            }
            chain.version = next->info.content_version;
            chain.applied.push_back(std::move(*next));
            candidates.erase(next);
        }
        for (const content_patch& patch : candidates)
        {
            std::string reason = "it applies to ";
            reason += patch.info.base_version;
            reason += ", but the content is at ";
            reason += chain.version.empty() ? std::string{"no version"} : chain.version;
            chain.refused.emplace_back(patch.archive, std::move(reason));
        }
        return chain;
    }
} // namespace assets
