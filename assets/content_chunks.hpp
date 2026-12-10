// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file content_chunks.hpp
 * @brief A project's content in parts: the chunks its @c project.json names,
 *        the rules that put each asset in one, and where a cook writes each.
 *
 * A project lists its chunks besides the base one, which holds whatever no
 * chunk claims and ships with the game:
 * @code
 * "chunks": [
 *     {"name": "bonus", "requires": [], "ships": false,
 *      "directories": ["levels/bonus/"], "labels": ["bonus"], "scenes": ["scenes/bonus.scene.json"]}
 * ]
 * @endcode
 * - @c name: a chunk's name, lowercase letters, digits, @c _ and @c -, not
 *   @c "base" and not a name another chunk has.
 * - @c requires: the chunks it needs installed besides the base, which
 *   every chunk requires; each named by an earlier entry, so the list is in
 *   dependency order.
 * - @c ships: whether the game is installed with it (true when left out);
 *   one that does not is a downloadable pack.
 * - @c directories: every asset under one of these paths is the chunk's.
 * - @c labels: every asset whose meta lists one of these labels is the
 *   chunk's (assets/asset_database.hpp).
 * - @c scenes: these scenes, and every asset they reference, directly or
 *   through what they reference, that no directory or label rule placed and
 *   no earlier chunk's scenes reached.
 *
 * Each asset is the first chunk's, in the list's order, whose directory or
 * label rule claims it, then the first whose scenes reach it, else the
 * base's; the engine's and the plugins' assets stay in the base. A chunk's
 * assets may reference only assets of the chunks it requires (the base
 * among them) or its own: @ref check_chunk_references names each other
 * reference, but a script's, which may name any chunk's assets because it
 * asks whether the chunk is mounted before it loads one
 * (runtime/content_chunks.hpp).
 *
 * A cook writes each chunk beside the base content root: @c content.<chunk>
 * (@ref chunk_root), or @c content.<chunk>.apak when it packs its content
 * into archives, each with an asset manifest of its own.
 */

#pragma once

#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include <core/export.hpp>

namespace assets
{
    struct asset_record;

    /** @brief The chunk every asset no rule claims is in, which ships and requires nothing. */
    inline constexpr std::string_view base_chunk = "base";

    /** @brief One chunk a project names (see the file comment). */
    struct content_chunk
    {
        std::string name;
        std::vector<std::string> required;
        bool ships{true};
        std::vector<std::string> directories;
        std::vector<std::string> labels;
        std::vector<std::string> scenes;
    };

    /**
     * @brief The chunks the @c "chunks" value @p list names, or
     *        @c std::nullopt, with @p error set, when it is not a list of
     *        chunks as the file comment states.
     */
    ALPHA_API std::optional<std::vector<content_chunk>> parse_content_chunks(const nlohmann::json& list,
                                                                             std::string& error);

    /** @brief @p chunks as the @c "chunks" value of a project file. */
    ALPHA_API nlohmann::json to_json(const std::vector<content_chunk>& chunks);

    /**
     * @brief Every chunk @p chunk needs installed, itself, the base and what
     *        it requires through other chunks included; just the base for
     *        the base.
     */
    ALPHA_API std::set<std::string> chunk_closure(const std::vector<content_chunk>& chunks, std::string_view chunk);

    /**
     * @brief The chunk of each of @p records, by path (see the file comment
     *        for the rules), given the assets each asset references,
     *        @p references, by path.
     */
    ALPHA_API std::map<std::string, std::string>
    assign_chunks(const std::vector<asset_record>& records,
                  const std::map<std::string, std::set<std::string>>& references,
                  const std::vector<content_chunk>& chunks);

    /** @brief A reference from one asset into a chunk the referencing asset's chunk does not require. */
    struct chunk_reference_error
    {
        std::string from;
        std::string from_chunk;
        std::string to;
        std::string to_chunk;
    };

    /**
     * @brief Every reference of @p references that crosses into a chunk its
     *        asset's chunk does not require, but those of the assets in
     *        @p checked_at_run_time (the scripts, which ask whether a chunk is
     *        mounted before they load from it).
     */
    ALPHA_API std::vector<chunk_reference_error>
    check_chunk_references(const std::map<std::string, std::set<std::string>>& references,
                           const std::map<std::string, std::string>& chunk_of,
                           const std::vector<content_chunk>& chunks,
                           const std::set<std::string>& checked_at_run_time = {});

    /**
     * @brief Where @p chunk of the content root @p content is written: the
     *        root itself for the base, else @c <content>.<chunk> beside it
     *        (@c content.bonus, and @c content.bonus.apak for an archive
     *        @c content.apak).
     */
    ALPHA_API std::filesystem::path chunk_root(const std::filesystem::path& content, std::string_view chunk);
} // namespace assets
