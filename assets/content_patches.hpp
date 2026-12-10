// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file content_patches.hpp
 * @brief Which content patches (assets/release_manifest.hpp) apply to a
 *        cooked content root, and in what order.
 *
 * The patches of a content root @c <dir>/<name> (@c content.apak, or a
 * chunk's @c content.bonus.apak; @c content and @c content.bonus loose) lie
 * beside it as @c <dir>/<stem>.patch.<version>.apak, @c <stem> its name
 * without @c .apak, which is how @ref patch_archive_name names them. Each
 * says in its asset manifest which version it makes from which; starting at
 * the root's own version, @ref chain_content_patches takes the patch made
 * from it, then the one made from that, and so on, which is version order
 * whatever the versions are called. A patch no step reaches is refused with
 * its reason: one for another version than the content is at, another
 * chunk's, or no patch at all.
 */

#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <assets/release_manifest.hpp>
#include <core/export.hpp>

namespace assets
{
    /** @brief A content patch beside a content root, and what it says of itself. */
    struct content_patch
    {
        std::filesystem::path archive;
        content_patch_info info;
    };

    /** @brief The patches that apply to a content root, in order, and those refused. */
    struct content_patch_chain
    {
        /** @brief The version the content is at once every applied patch is mounted. */
        std::string version;
        /** @brief The patches to mount above the root, the first first. */
        std::vector<content_patch> applied;
        /** @brief Each patch beside the root that does not apply, with the reason. */
        std::vector<std::pair<std::filesystem::path, std::string>> refused;
    };

    /**
     * @brief The @c content_version a cooked content root's asset manifest
     *        names, read from the directory or the archive @p root;
     *        std::nullopt when it holds no manifest or the manifest names
     *        none.
     */
    ALPHA_API std::optional<std::string> manifest_content_version(const std::filesystem::path& root);

    /**
     * @brief The patches beside @p root, the content root of @p chunk
     *        (@c "base" for the base content), that apply to it at
     *        @p version, in the order they apply.
     */
    ALPHA_API content_patch_chain chain_content_patches(const std::filesystem::path& root,
                                                        std::string_view chunk,
                                                        std::string version);
} // namespace assets
